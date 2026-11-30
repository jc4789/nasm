/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/*
 * outnos.c：Nocturne の 64 bit .NOS オブジェクト（NOS_KIND_OBJECT、NOS_MACHINE_X86_64）を書く出力形式 -f nos。
 * 形式の定義は nos.h（Nocturne の common/nos.h の同一コピー）、書き方の仕様は ports/nasm/README.md にある。
 *
 * NASM は参照先を「セグメント番号とオフセット」で渡すため、定義済みチャンク内の参照では、
 * ちょうどその位置に NOS_SCOPE_IMAGE（global）のシンボルがあればそれを指し（REPEATABLE 重複排除が
 * 正しく追従するように）、そうでなければそのチャンクの先頭を指す無名のローカルシンボル（アンカー）を
 * 参照先にする。データの自己相対式（dd x - $・dq x - $）はオフセットに $ の引き算が既に含まれており
 * 参照先のチャンク内位置が確定しないため、常にチャンクアンカー（または未定義の extern シンボル）を指す。
 */

#include "compiler.h"

#include "nasm.h"
#include "nasmlib.h"
#include "error.h"
#include "insns.h"
#include "saa.h"
#include "raa.h"
#include "rbtree.h"
#include "hashtbl.h"
#include "stdscan.h"
#include "eval.h"
#include "outform.h"
#include "outlib.h"
#include "nos.h"

#ifdef OF_NOS

struct nos_sym;

struct nos_chunk_sec {
    struct nos_chunk_sec *next; /* chunks[] の順 */
    char *sec_name;             /* NASM の section 名（再宣言の検索用。.NOBJ には出さない） */
    char *attached_name;        /* NOS_CHUNK_ATTACHED の添付名。ほかは NULL */
    uint64_t index;             /* chunks[] の添字 */
    int32_t segment;            /* NASM のセグメント番号 */
    uint64_t kind;              /* enum nos_chunk_kind */
    uint64_t flags;             /* NOS_CHUNK_* */
    uint64_t align;             /* 2 のべき乗（1 以上） */
    struct SAA *data;           /* 中身。ZERO / THREAD_ZERO は NULL */
    uint64_t bytes;             /* 論理サイズ */
    struct SAA *relocs;         /* struct nos_reloc_rec */
    uint64_t reloc_count;
    struct rbtree *globals;     /* このチャンクに定義された NOS_SCOPE_IMAGE シンボル（キーは offset） */
    bool anchor_used;           /* 無名ローカルチャンクアンカーを参照するリロケーションがあるか */
    uint64_t anchor_index;      /* symbols[] 内のアンカー添字 */
    int32_t line;               /* 宣言箇所 */
    const char *file;

    /* 書き出し時に決まる */
    uint64_t data_offset;
    uint64_t reloc_first;
    uint64_t name_off;
    uint64_t name_bytes;
};

struct nos_sym {
    struct rbtree node;         /* チャンクの globals 木の節（先頭配置でキャスト復帰） */
    struct nos_sym *next;       /* symbols[] の順 */
    const char *name;           /* NASM ラベル管理が所有する文字列 */
    struct nos_chunk_sec *chunk;/* NULL なら未定義（extern） */
    uint64_t offset;            /* チャンク内オフセット（未定義は 0） */
    uint64_t size;              /* 大きさ（0 可） */
    uint64_t scope;             /* NOS_SCOPE_LOCAL / NOS_SCOPE_IMAGE */
    uint64_t flags;             /* NOS_SYM_* */
    char *import_lib;           /* NOS_SYM_IMPORT のライブラリー名 */
    uint64_t import_flags;      /* NOS_IMPORT_OPTIONAL */
    char *size_text;            /* 大きさの式（書き出し前に評価） */
    int32_t line;
    const char *file;

    /* 書き出し時に決まる */
    uint64_t index;             /* symbols[] の添字 */
    uint64_t import_index;      /* imports[] の添字または NOS_NO_INDEX */
};

struct nos_reloc_rec {
    uint64_t offset;
    int64_t addend;
    uint64_t kind;              /* enum nos_reloc_kind */
    struct nos_chunk_sec *chunk;/* チャンクアンカー参照 */
    struct nos_sym *symbol;     /* シンボル参照 */
    bool no_symbol;             /* true なら NOS_NO_INDEX（THREAD_INDEX_RELATIVE32） */
};

struct nos_target {
    struct nos_chunk_sec *chunk;
    struct nos_sym *symbol;
    int64_t delta;
};

/* section 指令の属性 */
struct nos_attrs {
    bool kind_given;
    uint64_t kind;              /* enum nos_chunk_kind */
    char *attached_name;        /* attached=<名>（一時所有） */
    uint64_t align;             /* 0 なら未指定 */
    uint64_t flags;             /* NOS_CHUNK_* */
};

/* global・extern・static の「:」の後ろの属性 */
struct nos_special {
    bool type_given;
    bool is_function;
    bool is_thread;
    bool is_export;
    bool is_repeatable;
    bool is_optional;
    char *import_lib;           /* import=<ライブラリー名>（一時所有） */
    const char *size;           /* 大きさの式の先頭。NULL なら未指定 */
};

struct nos_strpool {
    struct SAA *buf;
    struct hash_table index;
};

struct nos_import_entry {
    char *library;
    uint64_t flags;
    uint64_t lib_off;
    uint64_t lib_bytes;
};

static struct nos_chunk_sec *nos_chunks;
static struct nos_chunk_sec **nos_chunks_tail;
static uint64_t nos_chunk_count;
static struct hash_table nos_chunk_names;
static struct RAA *nos_chunk_segments;   /* segment / 2 -> struct nos_chunk_sec */
static int32_t nos_default_segment;      /* .text（初回使用時に生成） */

static struct nos_sym *nos_symbols;
static struct nos_sym **nos_symbols_tail;
static struct RAA *nos_undefined_segments; /* segment / 2 -> 未定義 struct nos_sym */

/* バックエンド予約の特殊セグメント（奇数：wrt の右辺に使える） */
static int32_t nos_image_seg;            /* ..image */
static int32_t nos_thread_seg;           /* ..thread */
static int32_t nos_import_seg;           /* ..import */
static int32_t nos_thread_index_seg;     /* ..thread_index */
static int32_t nos_thread_direct_seg;    /* ..thread_direct */

/* ---- チャンク種類と名前 ---- */

static const struct {
    const char *keyword;
    uint64_t kind;
} nos_kind_keywords[] = {
    {"code",         NOS_CHUNK_CODE},
    {"constant",     NOS_CHUNK_CONSTANT},
    {"data",         NOS_CHUNK_DATA},
    {"zero",         NOS_CHUNK_ZERO},
    {"thread_data",  NOS_CHUNK_THREAD_DATA},
    {"thread_zero",  NOS_CHUNK_THREAD_ZERO},
    {"constructors", NOS_CHUNK_CONSTRUCTORS},
    {"unwind",       NOS_CHUNK_UNWIND},
};

/* 種類を省略したときの既定セクション名対応（ports/nasm/README.md） */
static const struct {
    const char *prefix;
    uint64_t kind;
} nos_default_names[] = {
    {".text",   NOS_CHUNK_CODE},
    {".rodata", NOS_CHUNK_CONSTANT},
    {".data",   NOS_CHUNK_DATA},
    {".bss",    NOS_CHUNK_ZERO},
    {".tdata",  NOS_CHUNK_THREAD_DATA},
    {".tbss",   NOS_CHUNK_THREAD_ZERO},
    {".unwind", NOS_CHUNK_UNWIND},
};

static const char *nos_kind_name(uint64_t kind)
{
    switch (kind) {
    case NOS_CHUNK_CODE:         return "code";
    case NOS_CHUNK_CONSTANT:     return "constant";
    case NOS_CHUNK_DATA:         return "data";
    case NOS_CHUNK_ZERO:         return "zero";
    case NOS_CHUNK_THREAD_DATA:  return "thread_data";
    case NOS_CHUNK_THREAD_ZERO:  return "thread_zero";
    case NOS_CHUNK_CONSTRUCTORS: return "constructors";
    case NOS_CHUNK_UNWIND:       return "unwind";
    case NOS_CHUNK_ATTACHED:     return "attached";
    }
    panic();
}

static bool nos_chunk_is_zero(uint64_t kind)
{
    return kind == NOS_CHUNK_ZERO || kind == NOS_CHUNK_THREAD_ZERO;
}

static bool nos_chunk_is_thread(uint64_t kind)
{
    return kind == NOS_CHUNK_THREAD_DATA || kind == NOS_CHUNK_THREAD_ZERO;
}

static uint64_t nos_kind_default_align(uint64_t kind)
{
    switch (kind) {
    case NOS_CHUNK_CODE:
        return 16;
    case NOS_CHUNK_CONSTANT:
    case NOS_CHUNK_DATA:
    case NOS_CHUNK_ZERO:
    case NOS_CHUNK_THREAD_DATA:
    case NOS_CHUNK_THREAD_ZERO:
    case NOS_CHUNK_CONSTRUCTORS:
    case NOS_CHUNK_UNWIND:
        return 8;
    case NOS_CHUNK_ATTACHED:
        return 1;
    }
    panic();
}

/* name が prefix そのものか「prefix.」で始まれば true */
static bool nos_name_matches_prefix(const char *name, const char *prefix)
{
    size_t n = strlen(prefix);
    return !strncmp(name, prefix, n) && (name[n] == '\0' || name[n] == '.');
}

static bool nos_forbidden_section_name(const char *name)
{
    return nos_name_matches_prefix(name, ".init_array") ||
           nos_name_matches_prefix(name, ".fini_array") ||
           nos_name_matches_prefix(name, ".eh_frame") ||
           !strncmp(name, ".debug_", 7) ||
           !strcmp(name, ".debug") ||
           !strncmp(name, "nos.", 4);
}

/* 外側の二重引用符 "..." があれば外したコピーを返す。空なら NULL。 */
static char *nos_unquote_name(const char *value)
{
    size_t n;

    if (!value || !*value)
        return NULL;
    n = strlen(value);
    if (n >= 2 && value[0] == '"' && value[n - 1] == '"') {
        value++;
        n -= 2;
    }
    if (!n)
        return NULL;
    return nasm_strndup(value, n);
}

static bool nos_parse_align(const char *text, uint64_t *out)
{
    bool error = false;
    int64_t v;
    uint64_t u;

    if (!text || !*text || text[0] == '-')
        return false;
    v = readnum(text, &error);
    if (error)
        return false;
    u = (uint64_t)v;
    if (!is_power2(u))
        return false;
    *out = u;
    return true;
}

static bool nos_str_equal(const char *a, const char *b)
{
    return (!a && !b) || (a && b && !strcmp(a, b));
}

/* ---- セクション（チャンク）管理 ---- */

static struct nos_chunk_sec *nos_sect_by_name(const char *name)
{
    void **p = hash_find(&nos_chunk_names, name, NULL);
    return p ? *p : NULL;
}

static struct nos_chunk_sec *nos_sect_new(const char *name, int32_t segment, const struct nos_attrs *a)
{
    struct hash_insert hi;
    struct nos_chunk_sec *s;

    nasm_new(s);
    s->sec_name = nasm_strdup(name);
    s->attached_name = a->attached_name ? nasm_strdup(a->attached_name) : NULL;
    s->index = nos_chunk_count++;
    s->segment = segment;
    s->kind = a->kind;
    s->flags = a->flags;
    s->align = a->align ? a->align : nos_kind_default_align(a->kind);
    if (!nos_chunk_is_zero(a->kind))
        s->data = saa_init(1);
    s->relocs = saa_init(sizeof(struct nos_reloc_rec));
    s->anchor_index = NOS_NO_INDEX;
    src_get(&s->line, &s->file);

    *nos_chunks_tail = s;
    nos_chunks_tail = &s->next;
    hash_find(&nos_chunk_names, s->sec_name, &hi);
    hash_add(&hi, s->sec_name, s);
    nos_chunk_segments = raa_write_ptr(nos_chunk_segments, segment >> 1, s);
    return s;
}

static struct nos_chunk_sec *nos_sect_at(int32_t segment)
{
    struct nos_chunk_sec *s;

    if (segment == NO_SEG || (segment & 1))
        return NULL;
    s = raa_read_ptr(nos_chunk_segments, segment >> 1);
    if (!s && segment == nos_default_segment) {
        struct nos_attrs a;
        nasm_zero(a);
        a.kind_given = true;
        a.kind = NOS_CHUNK_CODE;
        s = nos_sect_new(".text", segment, &a);
    }
    return s;
}

static bool nos_parse_section_attr(const char *key, const char *value, struct nos_attrs *a)
{
    uint64_t kind = 0;

    for (size_t i = 0; i < ARRAY_SIZE(nos_kind_keywords); i++) {
        if (!nasm_stricmp(key, nos_kind_keywords[i].keyword)) {
            kind = nos_kind_keywords[i].kind;
            break;
        }
    }
    if (!nasm_stricmp(key, "attached")) {
        char *att = nos_unquote_name(value);
        if (!att) {
            nasm_nonfatal("attached= には空でない添付名が要る");
            return false;
        }
        if (a->kind_given) {
            nasm_free(att);
            nasm_nonfatal("セクションの種類が二つ書かれている");
            return false;
        }
        a->kind_given = true;
        a->kind = NOS_CHUNK_ATTACHED;
        a->attached_name = att;
        return true;
    }
    if (kind) {
        if (value) {
            nasm_nonfatal("セクションの種類 `%s' は値を取らない", key);
            return false;
        }
        if (a->kind_given) {
            nasm_nonfatal("セクションの種類が二つ書かれている");
            return false;
        }
        a->kind_given = true;
        a->kind = kind;
        return true;
    }

    if (!nasm_stricmp(key, "align")) {
        uint64_t n;
        if (!nos_parse_align(value, &n)) {
            nasm_nonfatal("align= には 1 以上の 2 のべき乗を書く");
            return false;
        }
        a->align = n;
        return true;
    }
    if (!nasm_stricmp(key, "keep")) {
        if (value) {
            nasm_nonfatal("セクションの属性 `keep' は値を取らない");
            return false;
        }
        a->flags |= NOS_CHUNK_KEEP;
        return true;
    }
    if (!nasm_stricmp(key, "driver")) {
        if (value) {
            nasm_nonfatal("セクションの属性 `driver' は値を取らない");
            return false;
        }
        a->flags |= NOS_CHUNK_DRIVER;
        return true;
    }
    if (!nasm_stricmp(key, "driver_rules")) {
        if (value) {
            nasm_nonfatal("セクションの属性 `driver_rules' は値を取らない");
            return false;
        }
        a->flags |= NOS_CHUNK_DRIVER_RULES;
        return true;
    }
    if (!nasm_stricmp(key, "kernel")) {
        if (value) {
            nasm_nonfatal("セクションの属性 `kernel' は値を取らない");
            return false;
        }
        a->flags |= NOS_CHUNK_KERNEL;
        return true;
    }
    if (!nasm_stricmp(key, "forwards")) {
        if (value) {
            nasm_nonfatal("セクションの属性 `forwards' は値を取らない");
            return false;
        }
        a->flags |= NOS_CHUNK_FORWARDS;
        return true;
    }

    nasm_nonfatal("セクションの属性 `%s' は -f nos に存在しない", key);
    return false;
}

static bool nos_attrs_parse(char *p, struct nos_attrs *a)
{
    nasm_zero(*a);
    while (*(p = nasm_skip_spaces(p))) {
        char *end = nasm_skip_word(p);
        char *value;

        if (*end)
            *end++ = '\0';
        value = strchr(p, '=');
        if (value)
            *value++ = '\0';
        if (!nos_parse_section_attr(p, value, a)) {
            nasm_free(a->attached_name);
            a->attached_name = NULL;
            return false;
        }
        p = end;
    }
    return true;
}

static bool nos_attrs_complete(const char *name, struct nos_attrs *a)
{
    if (nos_forbidden_section_name(name)) {
        nasm_nonfatal("セクション名 `%s' は -f nos で禁止されている", name);
        return false;
    }
    if (!a->kind_given) {
        for (size_t i = 0; i < ARRAY_SIZE(nos_default_names); i++) {
            if (nos_name_matches_prefix(name, nos_default_names[i].prefix)) {
                a->kind = nos_default_names[i].kind;
                a->kind_given = true;
                break;
            }
        }
        if (!a->kind_given) {
            nasm_nonfatal("セクション `%s' の種類が名前から決まらないので、種類を属性で書く", name);
            return false;
        }
    }
    return true;
}

/* 再宣言：書いた属性は元の宣言と一致していること。align は大きい方へ広げる。 */
static bool nos_sect_redeclare(struct nos_chunk_sec *s, const struct nos_attrs *a)
{
    bool ok = true;

    if (a->kind_given) {
        ok &= (a->kind == s->kind) && nos_str_equal(a->attached_name, s->attached_name);
    }
    if (a->flags & ~s->flags)
        ok = false;
    if (!ok) {
        nasm_nonfatal("セクション `%s' の属性が前の宣言と違う", s->sec_name);
        return false;
    }
    if (a->align > s->align)
        s->align = a->align;
    return true;
}

static int32_t nos_section(char *name, int *bits)
{
    struct nos_attrs a;
    struct nos_chunk_sec *s;
    char *attrs;
    int32_t seg;

    if (!name) {
        *bits = 64;
        return nos_default_segment;
    }

    attrs = nasm_skip_word(name);
    if (*attrs)
        *attrs++ = '\0';
    if (!nos_attrs_parse(attrs, &a))
        return NO_SEG;

    s = nos_sect_by_name(name);
    if (s) {
        bool ok = nos_sect_redeclare(s, &a);
        nasm_free(a.attached_name);
        return ok ? s->segment : NO_SEG;
    }
    if (!nos_attrs_complete(name, &a)) {
        nasm_free(a.attached_name);
        return NO_SEG;
    }
    seg = !strcmp(name, ".text") ? nos_default_segment : seg_alloc();
    s = nos_sect_new(name, seg, &a);
    nasm_free(a.attached_name);
    return s->segment;
}

static void nos_sectalign(int32_t segment, unsigned int value)
{
    struct nos_chunk_sec *s = nos_sect_at(segment);

    if (s && value && is_power2(value) && (uint64_t)value > s->align)
        s->align = value;
}

/* ---- シンボル ---- */

static bool nos_tok_eq(const char *p, size_t n, const char *word)
{
    return n == strlen(word) && !nasm_strnicmp(p, word, n);
}

static bool nos_tok_prefix(const char *p, size_t n, const char *prefix)
{
    size_t m = strlen(prefix);
    return n >= m && !nasm_strnicmp(p, prefix, m);
}

/* 禁止されたシンボル属性語（ELF/UNIX 系の visibility や weak 等を明示エラーにする） */
static bool nos_forbidden_sym_attr(const char *p, size_t n)
{
    static const char *const banned[] = {
        "weak", "common", "hidden", "protected", "internal",
        "default", "exportable", "image", "tls", "object", "notype",
    };

    for (size_t i = 0; i < ARRAY_SIZE(banned); i++) {
        if (nos_tok_eq(p, n, banned[i]))
            return true;
    }
    return false;
}

/* global/extern/static の「:」の後ろを読む。空白または「:」で区切り、属性の後ろは大きさの式。 */
static bool nos_special_parse(const char *name, const char *special, struct nos_special *sp)
{
    const char *p = special ? special : "";

    nasm_zero(*sp);
    for (;;) {
        const char *end;
        size_t n;

        while (*p && (nasm_isspace(*p) || *p == ':'))
            p++;
        if (!*p)
            break;

        end = p;
        while (*end && !nasm_isspace(*end) && *end != ':')
            end++;
        n = (size_t)(end - p);

        if (nos_tok_eq(p, n, "function")) {
            if (sp->type_given) {
                nasm_nonfatal("シンボル `%s' の種別（function/data/thread）が重複している", name);
                goto fail;
            }
            sp->type_given = true;
            sp->is_function = true;
        } else if (nos_tok_eq(p, n, "data")) {
            if (sp->type_given) {
                nasm_nonfatal("シンボル `%s' の種別（function/data/thread）が重複している", name);
                goto fail;
            }
            sp->type_given = true;
        } else if (nos_tok_eq(p, n, "thread")) {
            if (sp->type_given) {
                nasm_nonfatal("シンボル `%s' の種別（function/data/thread）が重複している", name);
                goto fail;
            }
            sp->type_given = true;
            sp->is_thread = true;
        } else if (nos_tok_eq(p, n, "export")) {
            if (sp->is_export) {
                nasm_nonfatal("シンボル `%s' に export が重複している", name);
                goto fail;
            }
            sp->is_export = true;
        } else if (nos_tok_eq(p, n, "repeatable")) {
            if (sp->is_repeatable) {
                nasm_nonfatal("シンボル `%s' に repeatable が重複している", name);
                goto fail;
            }
            sp->is_repeatable = true;
        } else if (nos_tok_eq(p, n, "optional")) {
            if (sp->is_optional) {
                nasm_nonfatal("シンボル `%s' に optional が重複している", name);
                goto fail;
            }
            sp->is_optional = true;
        } else if (nos_tok_eq(p, n, "import")) {
            nasm_nonfatal("シンボル `%s' の import には =ライブラリー名 が要る", name);
            goto fail;
        } else if (nos_tok_prefix(p, n, "import=")) {
            char *raw = nasm_strndup(p + 7, n - 7);
            char *lib = nos_unquote_name(raw);
            nasm_free(raw);
            if (!lib) {
                nasm_nonfatal("シンボル `%s' の import= には空でないライブラリー名が要る", name);
                goto fail;
            }
            if (sp->import_lib) {
                nasm_free(lib);
                nasm_nonfatal("シンボル `%s' に import= が重複している", name);
                goto fail;
            }
            sp->import_lib = lib;
        } else if (nos_forbidden_sym_attr(p, n)) {
            nasm_nonfatal("シンボル `%s' の属性 `%.*s' は -f nos に存在しない", name, (int)n, p);
            goto fail;
        } else {
            /* 残りは大きさの式（式そのものは ':' を含まない） */
            sp->size = p;
            break;
        }

        p = end;
    }
    return true;

fail:
    nasm_free(sp->import_lib);
    sp->import_lib = NULL;
    return false;
}

static bool nos_is_backend_special_name(const char *name)
{
    return !strcmp(name, "..image") ||
           !strcmp(name, "..thread") ||
           !strcmp(name, "..import") ||
           !strcmp(name, "..thread_index") ||
           !strcmp(name, "..thread_direct");
}

static void nos_symdef(char *name, int32_t segment, int64_t offset, int is_global, char *special)
{
    struct nos_special sp;
    struct nos_chunk_sec *s;
    struct nos_sym *y;
    bool undefined;
    bool is_thread_chunk;
    uint64_t flags = 0;

    if (name[0] == '.' && name[1] == '.') {
        if (name[2] != '@' && !nos_is_backend_special_name(name))
            nasm_nonfatal("知らない特別なシンボル `%s'", name);
        return;
    }
    if (is_global == 3)
        return; /* 大きさの式は書き出し前の nos_symbols_finish() で評価する */
    if (is_global == 2) {
        nasm_nonfatal("common のシンボル `%s' は .NOS に無い", name);
        return;
    }
    if (segment != NO_SEG && (segment & 1)) {
        nasm_nonfatal("シンボル `%s' の値はセグメントで、.NOS に無い", name);
        return;
    }

    s = nos_sect_at(segment);
    undefined = !s && segment != NO_SEG;

    if (undefined && raa_read_ptr(nos_undefined_segments, segment >> 1)) {
        if (is_global)
            nasm_nonfatal("`%s' は未定義シンボルの別名で、.NOS のシンボル表に書けない", name);
        return;
    }
    if (segment == NO_SEG) {
        if (is_global)
            nasm_nonfatal("絶対シンボル `%s' は .NOS のシンボル表に置けない", name);
        return; /* ローカルの equ 定数はシンボル表に入れない */
    }

    if (!nos_special_parse(name, special, &sp))
        return;

    /* 属性の整合検査 */
    if (sp.is_export && (!is_global || undefined)) {
        nasm_nonfatal("export は定義済みの global シンボル `%s' にだけ付けられる", name);
        goto fail;
    }
    if (sp.is_repeatable && (!is_global || undefined)) {
        nasm_nonfatal("repeatable は定義済みの global シンボル `%s' にだけ付けられる", name);
        goto fail;
    }
    if (sp.import_lib && (!is_global || !undefined)) {
        nasm_nonfatal("import= は extern シンボル `%s' にだけ付けられる", name);
        goto fail;
    }
    if (sp.is_optional && !sp.import_lib) {
        nasm_nonfatal("optional は extern シンボル `%s' の import= と併用する", name);
        goto fail;
    }
    if (sp.size && undefined) {
        nasm_nonfatal("未定義のシンボル `%s' に大きさは書けない", name);
        goto fail;
    }

    is_thread_chunk = s && nos_chunk_is_thread(s->kind);
    if (is_thread_chunk) {
        if (sp.type_given && !sp.is_thread) {
            nasm_nonfatal("スレッドチャンクのシンボル `%s' は thread でなければならない", name);
            goto fail;
        }
        flags |= NOS_SYM_THREAD;
    } else if (!undefined && sp.is_thread) {
        nasm_nonfatal("シンボル `%s' はスレッドチャンクの外にあるため thread にできない", name);
        goto fail;
    } else {
        if (sp.is_function)
            flags |= NOS_SYM_FUNCTION;
        if (sp.is_thread)
            flags |= NOS_SYM_THREAD;
    }

    if (!undefined) {
        if (offset < 0) {
            nasm_nonfatal("シンボル `%s' のオフセットが負", name);
            goto fail;
        }
        flags |= NOS_SYM_DEFINED;
    }
    if (sp.is_export)
        flags |= NOS_SYM_EXPORT;
    if (sp.is_repeatable)
        flags |= NOS_SYM_REPEATABLE;
    if (sp.import_lib)
        flags |= NOS_SYM_IMPORT;

    nasm_new(y);
    y->name = name;
    y->chunk = s;
    y->offset = undefined ? 0 : (uint64_t)offset;
    y->scope = is_global ? NOS_SCOPE_IMAGE : NOS_SCOPE_LOCAL;
    y->flags = flags;
    y->import_lib = sp.import_lib;
    y->import_flags = sp.is_optional ? NOS_IMPORT_OPTIONAL : 0;
    y->size_text = sp.size ? nasm_strdup(sp.size) : NULL;
    y->import_index = NOS_NO_INDEX;
    src_get(&y->line, &y->file);

    if (s && y->scope == NOS_SCOPE_IMAGE) {
        y->node.key = y->offset;
        s->globals = rb_insert(s->globals, &y->node);
    }
    if (undefined)
        nos_undefined_segments = raa_write_ptr(nos_undefined_segments, segment >> 1, y);

    *nos_symbols_tail = y;
    nos_symbols_tail = &y->next;
    return;

fail:
    nasm_free(sp.import_lib);
}

/* ---- 出力・リロケーション ---- */

static bool nos_all_zero(const uint8_t *p, uint64_t n)
{
    while (n--) {
        if (*p++)
            return false;
    }
    return true;
}

static void nos_put(struct nos_chunk_sec *s, const void *data, uint64_t size)
{
    if (!nos_chunk_is_zero(s->kind))
        saa_wbytes(s->data, data, size);
    else if (data && !nos_all_zero(data, size))
        nasm_nonfatal("%s のチャンク `%s' に 0 でない中身は置けない", nos_kind_name(s->kind), s->sec_name);
    s->bytes += size;
}

static void nos_reloc_add(struct nos_chunk_sec *s, const struct nos_reloc_rec *r)
{
    struct nos_reloc_rec *e = saa_wstruct(s->relocs);

    *e = *r;
    s->reloc_count++;
    if (r->chunk)
        r->chunk->anchor_used = true;
}

/* 命令テンプレートがメモリーオペランドを持つか（call/jmp/jcc の直接分岐を除外するため） */
static bool nos_has_mem_operand(const struct itemplate *itemp)
{
    if (!itemp)
        return false;
    for (int i = 0; i < itemp->operands; i++) {
        if (is_class(REGMEM, itemp->opd[i]) && !is_class(REGISTER, itemp->opd[i]))
            return true;
    }
    return false;
}

static bool nos_is_special_seg(int32_t seg)
{
    return seg == nos_image_seg ||
           seg == nos_thread_seg ||
           seg == nos_import_seg ||
           seg == nos_thread_index_seg ||
           seg == nos_thread_direct_seg;
}

static bool nos_resolve_target(int32_t segment, int64_t offset, bool located, struct nos_target *t)
{
    struct nos_chunk_sec *s;
    struct rbtree *global;

    nasm_zero(*t);
    if (segment == NO_SEG) {
        nasm_nonfatal("絶対アドレスを指すリロケーションは .NOS に無い");
        return false;
    }
    if (nos_is_special_seg(segment) || (segment & 1)) {
        nasm_nonfatal("特別なシンボルまたはセグメントを直接参照対象にはできない");
        return false;
    }

    s = nos_sect_at(segment);
    if (!s) {
        t->symbol = raa_read_ptr(nos_undefined_segments, segment >> 1);
        if (!t->symbol) {
            nasm_nonfatal("未解決の参照先セグメント");
            return false;
        }
        t->delta = offset;
        return true;
    }

    global = (located && offset >= 0) ? rb_search_exact(s->globals, (uint64_t)offset) : NULL;
    if (global) {
        t->symbol = (struct nos_sym *)global;
        t->delta = 0;
        return true;
    }

    t->chunk = s;
    t->delta = offset;
    return true;
}

static void nos_reference(struct nos_chunk_sec *s, const struct out_data *d)
{
    struct nos_target t;
    struct nos_reloc_rec r;
    const struct nos_chunk_sec *target_chunk;
    bool is_thread_target;
    bool is_import_target;
    bool located;

    nos_put(s, NULL, d->size);

    if (nos_chunk_is_zero(s->kind) || s->kind == NOS_CHUNK_ATTACHED) {
        nasm_nonfatal("%s のチャンク `%s' はリロケーションを持てない", nos_kind_name(s->kind), s->sec_name);
        return;
    }

    /* 1. ..thread_index（[rel ..thread_index] または [rel 0 wrt ..thread_index]） */
    if (d->tsegment == nos_thread_index_seg || d->twrt == nos_thread_index_seg) {
        if (d->twrt != NO_SEG && d->twrt != nos_thread_index_seg) {
            nasm_nonfatal("..thread_index とほかの wrt は併用できない");
            return;
        }
        if (d->type != OUT_RELADDR || d->size != 4 || !nos_has_mem_operand(d->itemp)) {
            nasm_nonfatal("..thread_index は 4 byte の RIP 相対メモリー参照（[rel ..thread_index]）だけ");
            return;
        }
        if (d->twrt == nos_thread_index_seg && d->tsegment != NO_SEG && d->tsegment != nos_thread_index_seg) {
            nasm_nonfatal("wrt ..thread_index はシンボルを取らない");
            return;
        }
        nasm_zero(r);
        r.offset = (uint64_t)d->loc.offset;
        r.no_symbol = true;
        r.kind = NOS_RELOC_THREAD_INDEX_RELATIVE32;
        r.addend = (int64_t)d->toffset + (d->loc.offset + 4) - d->relbase;
        nos_reloc_add(s, &r);
        return;
    }

    /* 2. wrt の種類を確認 */
    if (d->twrt != NO_SEG &&
        d->twrt != nos_image_seg &&
        d->twrt != nos_thread_seg &&
        d->twrt != nos_import_seg &&
        d->twrt != nos_thread_direct_seg) {
        nasm_nonfatal("-f nos の wrt に書けるのは ..image・..thread・..import・..thread_index・..thread_direct だけ");
        return;
    }

    located = (d->type == OUT_ADDRESS) || (d->itemp != NULL && d->relbase != 0);
    if (!nos_resolve_target(d->tsegment, (int64_t)d->toffset, located, &t))
        return;

    target_chunk = t.chunk ? t.chunk : t.symbol->chunk;
    is_thread_target = (target_chunk && nos_chunk_is_thread(target_chunk->kind)) ||
                       (!target_chunk && t.symbol && (t.symbol->flags & NOS_SYM_THREAD));
    is_import_target = !target_chunk && t.symbol && (t.symbol->flags & NOS_SYM_IMPORT);

    if (target_chunk && target_chunk->kind == NOS_CHUNK_ATTACHED) {
        nasm_nonfatal("マップしない attached チャンク `%s' のアドレスは参照できない", target_chunk->sec_name);
        return;
    }

    nasm_zero(r);
    r.offset = (uint64_t)d->loc.offset;
    r.chunk = t.chunk;
    r.symbol = t.symbol;

    if (d->twrt == nos_image_seg) {
        if (d->type != OUT_ADDRESS || d->size != 8) {
            nasm_nonfatal("wrt ..image は 8 byte のアドレス値（dq）だけ");
            return;
        }
        if (is_thread_target) {
            nasm_nonfatal("スレッドローカルのシンボルに wrt ..image は使えない");
            return;
        }
        r.kind = NOS_RELOC_IMAGE64;
        r.addend = t.delta;
    } else if (d->twrt == nos_thread_seg) {
        if (d->type != OUT_ADDRESS || (d->size != 4 && d->size != 8)) {
            nasm_nonfatal("wrt ..thread は 4 byte か 8 byte のオフセット値だけ");
            return;
        }
        if (!is_thread_target || is_import_target) {
            nasm_nonfatal("wrt ..thread の対象は同一イメージのスレッドローカルシンボルだけ");
            return;
        }
        r.kind = (d->size == 4) ? NOS_RELOC_THREAD32 : NOS_RELOC_THREAD64;
        r.addend = t.delta;
    } else if (d->twrt == nos_thread_direct_seg) {
        if (d->type != OUT_ADDRESS || d->size != 4) {
            nasm_nonfatal("wrt ..thread_direct は 4 byte のオフセット値だけ");
            return;
        }
        if (!is_thread_target || is_import_target) {
            nasm_nonfatal("wrt ..thread_direct の対象は同一イメージのスレッドローカルシンボルだけ");
            return;
        }
        r.kind = NOS_RELOC_THREAD_DIRECT32;
        r.addend = t.delta;
    } else if (d->twrt == nos_import_seg) {
        if (d->type != OUT_RELADDR || d->size != 4 || !nos_has_mem_operand(d->itemp)) {
            nasm_nonfatal("wrt ..import は 4 byte の RIP 相対メモリー参照（call/mov [rel x wrt ..import]）だけ");
            return;
        }
        if (!is_import_target) {
            nasm_nonfatal("wrt ..import の対象は extern 名前:import=<ライブラリー> シンボルだけ");
            return;
        }
        r.kind = NOS_RELOC_IMPORT_RELATIVE32;
        r.addend = t.delta + (d->loc.offset + 4) - d->relbase;
    } else if (d->type == OUT_ADDRESS) {
        if (is_thread_target) {
            nasm_nonfatal("スレッドローカルのシンボルは wrt ..thread か wrt ..thread_direct で参照する");
            return;
        }
        if (d->size != 8) {
            nasm_nonfatal("%d byte の絶対参照は .NOS に無い（64 bit のみ）", (int)d->size);
            return;
        }
        r.kind = NOS_RELOC_ABSOLUTE64;
        r.addend = t.delta;
    } else {
        /* OUT_RELADDR, twrt == NO_SEG */
        if (is_thread_target) {
            nasm_nonfatal("スレッドローカルのシンボルは RIP 相対参照できない");
            return;
        }
        if (d->size == 4) {
            r.kind = NOS_RELOC_RELATIVE32;
            r.addend = t.delta + (d->loc.offset + 4) - d->relbase;
        } else if (d->size == 8) {
            r.kind = NOS_RELOC_RELATIVE64;
            r.addend = t.delta + d->loc.offset - d->relbase;
        } else {
            nasm_nonfatal("%d byte の相対参照は .NOS に無い", (int)d->size);
            return;
        }
    }

    nos_reloc_add(s, &r);
}

static void nos_out(const struct out_data *d)
{
    struct nos_chunk_sec *s = nos_sect_at(d->loc.segment);

    nasm_assert(s && (uint64_t)d->loc.offset == s->bytes);
    switch (d->type) {
    case OUT_RAWDATA:
        nos_put(s, d->data, d->size);
        break;
    case OUT_ZERODATA:
        nos_put(s, NULL, d->size);
        break;
    case OUT_RESERVE:
        if (!nos_chunk_is_zero(s->kind))
            nasm_warn(WARN_ZEROING, "中身を持つチャンク `%s' の RES は 0 で埋める", s->sec_name);
        nos_put(s, NULL, d->size);
        break;
    case OUT_ADDRESS:
    case OUT_RELADDR:
        nos_reference(s, d);
        break;
    case OUT_SEGMENT:
        if (d->tsegment == nos_thread_index_seg)
            nasm_nonfatal("..thread_index は [rel ..thread_index] として RIP 相対で参照する");
        else
            nasm_nonfatal("セグメントの値は .NOS に無い");
        nos_put(s, NULL, d->size);
        break;
    case OUT_REL1ADR:
    case OUT_REL2ADR:
    case OUT_REL4ADR:
    case OUT_REL8ADR:
        panic();
    }
}

/* ---- 検査と書き出し ---- */

static void nos_symbols_finish(void)
{
    int32_t line;
    const char *file;

    src_get(&line, &file);
    for (struct nos_sym *y = nos_symbols; y; y = y->next) {
        struct tokenval tv;
        expr *e;

        src_set(y->line, y->file);
        if (y->chunk && y->offset > y->chunk->bytes)
            nasm_nonfatal("シンボル `%s' のオフセット %" PRIu64 " がチャンク `%s' の外を指す",
                          y->name, y->offset, y->chunk->sec_name);
        if (!y->size_text)
            continue;
        stdscan_reset(y->size_text);
        tv.t_type = TOKEN_INVALID;
        e = evaluate(stdscan, NULL, &tv, NULL, true, NULL);
        if (!e)
            continue;
        if (tv.t_type != TOKEN_EOS || !is_simple(e) || reloc_value(e) < 0)
            nasm_nonfatal("シンボル `%s' の大きさは 0 以上の定数式で書く", y->name);
        else
            y->size = (uint64_t)reloc_value(e);
    }
    src_set(line, file);
}

/* NOS_CHUNK_UNWIND（struct nos_obj_unwind、80 byte）の静的検査 */
static void nos_unwind_check(const struct nos_chunk_sec *s)
{
    uint64_t records = s->bytes / sizeof(struct nos_obj_unwind);
    bool *has_start = nasm_zalloc(records ? records : 1);
    bool *has_scope = nasm_zalloc(records ? records : 1);
    const struct nos_reloc_rec *r;

    if (s->bytes % sizeof(struct nos_obj_unwind))
        nasm_nonfatal("unwind チャンク `%s' の大きさが %zu byte の倍数でない",
                      s->sec_name, sizeof(struct nos_obj_unwind));
    if (s->align < 8)
        nasm_nonfatal("unwind チャンク `%s' のアラインメントは 8 以上", s->sec_name);

    saa_rewind(s->relocs);
    while ((r = saa_rstruct(s->relocs))) {
        uint64_t field = r->offset % sizeof(struct nos_obj_unwind);
        uint64_t rec = r->offset / sizeof(struct nos_obj_unwind);
        const struct nos_chunk_sec *target = r->chunk ? r->chunk : (r->symbol ? r->symbol->chunk : NULL);

        if (r->kind != NOS_RELOC_IMAGE64 ||
            (field != offsetof(struct nos_obj_unwind, start) &&
             field != offsetof(struct nos_obj_unwind, scope))) {
            nasm_nonfatal("unwind チャンク `%s' のリロケーションは start と scope の欄の IMAGE64 だけ", s->sec_name);
            continue;
        }
        if (r->symbol && (r->symbol->flags & NOS_SYM_IMPORT)) {
            nasm_nonfatal("unwind チャンク `%s' からインポートシンボル `%s' は指せない",
                          s->sec_name, r->symbol->name);
            continue;
        }
        if (rec >= records)
            continue;
        if (field == offsetof(struct nos_obj_unwind, start)) {
            if (target && target->kind != NOS_CHUNK_CODE)
                nasm_nonfatal("unwind チャンク `%s' の start は code チャンクを指す", s->sec_name);
            has_start[rec] = true;
        } else {
            if (target && target->kind != NOS_CHUNK_CONSTANT)
                nasm_nonfatal("unwind チャンク `%s' の scope は constant チャンクを指す", s->sec_name);
            has_scope[rec] = true;
        }
    }

    if (s->data) {
        saa_rewind(s->data);
        for (uint64_t i = 0; i < records; i++) {
            struct nos_obj_unwind u;
            saa_rnbytes(s->data, &u, sizeof u);
            if (!has_start[i])
                nasm_nonfatal("unwind チャンク `%s' の %" PRIu64 " 番目の記録の start に IMAGE64 リロケーションがない",
                              s->sec_name, i);
            if (!le64toh(u.length))
                nasm_nonfatal("unwind チャンク `%s' の %" PRIu64 " 番目の記録の length が 0",
                              s->sec_name, i);
            if (le64toh(u.frame) & 6)
                nasm_nonfatal("unwind チャンク `%s' の %" PRIu64 " 番目の記録の frame の bit 2〜1 が 0 でない",
                              s->sec_name, i);
            if (!has_scope[i] && le64toh(u.scope))
                nasm_nonfatal("unwind チャンク `%s' の %" PRIu64 " 番目の記録の scope に値があるのにリロケーションがない",
                              s->sec_name, i);
        }
    }

    nasm_free(has_start);
    nasm_free(has_scope);
}

static void nos_constructors_check(const struct nos_chunk_sec *s)
{
    const struct nos_reloc_rec *r;

    if (s->bytes % 8)
        nasm_nonfatal("constructors チャンク `%s' の大きさが 8 の倍数でない", s->sec_name);
    if (s->align < 8)
        nasm_nonfatal("constructors チャンク `%s' のアラインメントは 8 以上", s->sec_name);
    saa_rewind(s->relocs);
    while ((r = saa_rstruct(s->relocs))) {
        if ((r->offset % 8) != 0 ||
            (r->kind != NOS_RELOC_IMAGE64 && r->kind != NOS_RELOC_ABSOLUTE64)) {
            nasm_nonfatal("constructors チャンク `%s' のリロケーションは 8 byte 整列の IMAGE64 か ABSOLUTE64 だけ",
                          s->sec_name);
        }
    }
}

static void nos_chunks_check(void)
{
    int32_t line;
    const char *file;

    src_get(&line, &file);
    for (struct nos_chunk_sec *s = nos_chunks; s; s = s->next) {
        src_set(s->line, s->file);
        if (s->kind == NOS_CHUNK_UNWIND)
            nos_unwind_check(s);
        else if (s->kind == NOS_CHUNK_CONSTRUCTORS)
            nos_constructors_check(s);
    }
    src_set(line, file);
}

static void nos_strpool_init(struct nos_strpool *pool)
{
    nasm_zero(*pool);
    pool->buf = saa_init(1);
}

static void nos_strpool_free(struct nos_strpool *pool)
{
    hash_free(&pool->index);
    saa_free(pool->buf);
}

/* UTF-8 バイト列を文字列プールへ追加（重複排除、NUL 終端は不要） */
static void nos_strpool_add(struct nos_strpool *pool, const char *text, uint64_t *off, uint64_t *bytes)
{
    struct hash_insert hi;
    void **p;
    size_t len;
    uint64_t at;

    if (!text || !*text) {
        *off = 0;
        *bytes = 0;
        return;
    }
    len = strlen(text);
    p = hash_findb(&pool->index, text, len, &hi);
    if (p) {
        *off = (uint64_t)(uintptr_t)*p;
        *bytes = (uint64_t)len;
        return;
    }
    at = pool->buf->datalen;
    saa_wbytes(pool->buf, text, len);
    hash_add(&hi, text, (void *)(uintptr_t)at);
    *off = at;
    *bytes = (uint64_t)len;
}

static uint64_t nos_align_to(uint64_t x, uint64_t align)
{
    return (x + align - 1) & ~(align - 1);
}

static void nos_write(void)
{
    struct nos_strpool strpool;
    struct SAA *chunks_buf = saa_init(sizeof(struct nos_chunk));
    struct SAA *symbols_buf = saa_init(sizeof(struct nos_symbol));
    struct SAA *relocs_buf = saa_init(sizeof(struct nos_relocation));
    struct SAA *imports_buf = saa_init(sizeof(struct nos_obj_import));
    struct SAA *import_list = saa_init(sizeof(struct nos_import_entry));
    uint64_t symbol_count = 0;
    uint64_t reloc_count = 0;
    uint64_t import_count = 0;
    uint64_t pos;
    uint64_t chunks_off, symbols_off, relocs_off, imports_off, strings_off, file_end;
    struct nos_object_head head;

    nos_strpool_init(&strpool);

    /* 1. 添付チャンクの名前を文字列プールへ登録 */
    for (struct nos_chunk_sec *s = nos_chunks; s; s = s->next) {
        if (s->kind == NOS_CHUNK_ATTACHED && s->attached_name)
            nos_strpool_add(&strpool, s->attached_name, &s->name_off, &s->name_bytes);
    }

    /* 2. 必要なチャンクアンカー（無名ローカルシンボル）を先に並べる */
    for (struct nos_chunk_sec *s = nos_chunks; s; s = s->next) {
        struct nos_symbol e;
        uint64_t flags;

        if (!s->anchor_used)
            continue;
        s->anchor_index = symbol_count++;
        flags = NOS_SYM_DEFINED | (nos_chunk_is_thread(s->kind) ? NOS_SYM_THREAD : 0);
        nasm_zero(e);
        e.name = htole64(0);
        e.name_bytes = htole64(0);
        e.shape = htole64(0);
        e.shape_bytes = htole64(0);
        e.scope = htole64(NOS_SCOPE_LOCAL);
        e.flags = htole64(flags);
        e.chunk = htole64(s->index);
        e.offset = htole64(0);
        e.size = htole64(0);
        e.import_index = htole64(NOS_NO_INDEX);
        saa_wbytes(symbols_buf, &e, sizeof e);
    }

    /* 3. シンボルとインポート表を構築 */
    for (struct nos_sym *y = nos_symbols; y; y = y->next) {
        struct nos_symbol e;
        uint64_t name_off = 0, name_bytes = 0;

        y->index = symbol_count++;
        nos_strpool_add(&strpool, y->name, &name_off, &name_bytes);

        if ((y->flags & NOS_SYM_IMPORT) && y->import_lib) {
            uint64_t found = NOS_NO_INDEX;
            const struct nos_import_entry *ie;
            uint64_t idx = 0;

            saa_rewind(import_list);
            while ((ie = saa_rstruct(import_list))) {
                if (!strcmp(ie->library, y->import_lib) && ie->flags == y->import_flags) {
                    found = idx;
                    break;
                }
                idx++;
            }
            if (found == NOS_NO_INDEX) {
                struct nos_import_entry *ne = saa_wstruct(import_list);
                struct nos_obj_import oi;
                ne->library = y->import_lib;
                ne->flags = y->import_flags;
                nos_strpool_add(&strpool, y->import_lib, &ne->lib_off, &ne->lib_bytes);
                found = import_count++;
                oi.library = htole64(ne->lib_off);
                oi.library_bytes = htole64(ne->lib_bytes);
                oi.flags = htole64(ne->flags);
                saa_wbytes(imports_buf, &oi, sizeof oi);
            }
            y->import_index = found;
        }

        nasm_zero(e);
        e.name = htole64(name_off);
        e.name_bytes = htole64(name_bytes);
        e.shape = htole64(0);
        e.shape_bytes = htole64(0);
        e.scope = htole64(y->scope);
        e.flags = htole64(y->flags);
        e.chunk = htole64(y->chunk ? y->chunk->index : NOS_NO_INDEX);
        e.offset = htole64(y->chunk ? y->offset : 0);
        e.size = htole64(y->size);
        e.import_index = htole64(y->import_index);
        saa_wbytes(symbols_buf, &e, sizeof e);
    }

    /* 4. リロケーション表をチャンク順に平坦化 */
    for (struct nos_chunk_sec *s = nos_chunks; s; s = s->next) {
        const struct nos_reloc_rec *r;

        s->reloc_first = s->reloc_count ? reloc_count : 0;
        reloc_count += s->reloc_count;
        saa_rewind(s->relocs);
        while ((r = saa_rstruct(s->relocs))) {
            struct nos_relocation e;
            uint64_t sym_idx;

            if (r->no_symbol)
                sym_idx = NOS_NO_INDEX;
            else if (r->chunk)
                sym_idx = r->chunk->anchor_index;
            else
                sym_idx = r->symbol->index;

            e.offset = htole64(r->offset);
            e.symbol = htole64(sym_idx);
            e.kind = htole64(r->kind);
            e.addend = htole64((uint64_t)r->addend);
            saa_wbytes(relocs_buf, &e, sizeof e);
        }
    }

    /* 5. ファイル内配置を決定（表は 8 byte 整列、ペイロードは min(max(align, 8), 4096) 整列） */
    pos = sizeof(struct nos_object_head);

    if (nos_chunk_count) {
        pos = nos_align_to(pos, 8);
        chunks_off = pos;
        pos += nos_chunk_count * sizeof(struct nos_chunk);
    } else {
        chunks_off = 0;
    }

    if (symbol_count) {
        pos = nos_align_to(pos, 8);
        symbols_off = pos;
        pos += symbol_count * sizeof(struct nos_symbol);
    } else {
        symbols_off = 0;
    }

    if (reloc_count) {
        pos = nos_align_to(pos, 8);
        relocs_off = pos;
        pos += reloc_count * sizeof(struct nos_relocation);
    } else {
        relocs_off = 0;
    }

    if (import_count) {
        pos = nos_align_to(pos, 8);
        imports_off = pos;
        pos += import_count * sizeof(struct nos_obj_import);
    } else {
        imports_off = 0;
    }

    if (strpool.buf->datalen) {
        pos = nos_align_to(pos, 8);
        strings_off = pos;
        pos += strpool.buf->datalen;
    } else {
        strings_off = 0;
    }

    for (struct nos_chunk_sec *s = nos_chunks; s; s = s->next) {
        if (nos_chunk_is_zero(s->kind) || s->bytes == 0) {
            s->data_offset = 0;
            continue;
        }
        uint64_t file_align = s->align;
        if (file_align < 8)
            file_align = 8;
        else if (file_align > NOS_PAGE_BYTES)
            file_align = NOS_PAGE_BYTES;
        pos = nos_align_to(pos, file_align);
        s->data_offset = pos;
        pos += s->bytes;
    }
    file_end = nos_align_to(pos, 8);

    /* 6. チャンク記述子を構築 */
    for (struct nos_chunk_sec *s = nos_chunks; s; s = s->next) {
        struct nos_chunk c;
        c.kind = htole64(s->kind);
        c.flags = htole64(s->flags);
        c.unit = htole64(0);
        c.align = htole64(s->align);
        c.data_offset = htole64(s->data_offset);
        c.bytes = htole64(s->bytes);
        c.reloc_first = htole64(s->reloc_first);
        c.reloc_count = htole64(s->reloc_count);
        c.name = htole64(s->name_off);
        c.name_bytes = htole64(s->name_bytes);
        saa_wbytes(chunks_buf, &c, sizeof c);
    }

    /* 7. ヘッダー（184 byte、形式バージョン欄なし）と各表・ペイロードを書き出し */
    nasm_zero(head);
    head.magic = htole64(NOS_MAGIC_U64);
    head.kind = htole64(NOS_KIND_OBJECT);
    head.machine = htole64(NOS_MACHINE_X86_64);
    head.head_bytes = htole64(sizeof(struct nos_object_head));
    head.features = htole64(0);
    head.feature_count = htole64(0);
    head.unit_count = htole64(1);
    head.strings = htole64(strings_off);
    head.strings_bytes = htole64(strpool.buf->datalen);
    head.shapes = htole64(0);
    head.shapes_bytes = htole64(0);
    head.chunks = htole64(chunks_off);
    head.chunk_count = htole64(nos_chunk_count);
    head.chunk_bytes = htole64(sizeof(struct nos_chunk));
    head.symbols = htole64(symbols_off);
    head.symbol_count = htole64(symbol_count);
    head.symbol_bytes = htole64(sizeof(struct nos_symbol));
    head.relocations = htole64(relocs_off);
    head.relocation_count = htole64(reloc_count);
    head.relocation_bytes = htole64(sizeof(struct nos_relocation));
    head.imports = htole64(imports_off);
    head.import_count = htole64(import_count);
    head.import_bytes = htole64(sizeof(struct nos_obj_import));

    nasm_write(&head, sizeof head, ofile);
    pos = sizeof head;

    if (nos_chunk_count) {
        if (chunks_off > pos)
            fwritezero((off_t)(chunks_off - pos), ofile);
        saa_fpwrite(chunks_buf, ofile);
        pos = chunks_off + nos_chunk_count * sizeof(struct nos_chunk);
    }
    if (symbol_count) {
        if (symbols_off > pos)
            fwritezero((off_t)(symbols_off - pos), ofile);
        saa_fpwrite(symbols_buf, ofile);
        pos = symbols_off + symbol_count * sizeof(struct nos_symbol);
    }
    if (reloc_count) {
        if (relocs_off > pos)
            fwritezero((off_t)(relocs_off - pos), ofile);
        saa_fpwrite(relocs_buf, ofile);
        pos = relocs_off + reloc_count * sizeof(struct nos_relocation);
    }
    if (import_count) {
        if (imports_off > pos)
            fwritezero((off_t)(imports_off - pos), ofile);
        saa_fpwrite(imports_buf, ofile);
        pos = imports_off + import_count * sizeof(struct nos_obj_import);
    }
    if (strpool.buf->datalen) {
        if (strings_off > pos)
            fwritezero((off_t)(strings_off - pos), ofile);
        saa_fpwrite(strpool.buf, ofile);
        pos = strings_off + strpool.buf->datalen;
    }
    for (struct nos_chunk_sec *s = nos_chunks; s; s = s->next) {
        if (s->data_offset == 0 || s->bytes == 0)
            continue;
        if (s->data_offset > pos)
            fwritezero((off_t)(s->data_offset - pos), ofile);
        saa_fpwrite(s->data, ofile);
        pos = s->data_offset + s->bytes;
    }
    if (file_end > pos)
        fwritezero((off_t)(file_end - pos), ofile);

    nos_strpool_free(&strpool);
    saa_free(chunks_buf);
    saa_free(symbols_buf);
    saa_free(relocs_buf);
    saa_free(imports_buf);
    saa_free(import_list);
}

static void nos_free(void)
{
    while (nos_chunks) {
        struct nos_chunk_sec *s = nos_chunks;

        nos_chunks = s->next;
        nasm_free(s->sec_name);
        nasm_free(s->attached_name);
        if (s->data)
            saa_free(s->data);
        saa_free(s->relocs);
        nasm_free(s);
    }
    while (nos_symbols) {
        struct nos_sym *y = nos_symbols;

        nos_symbols = y->next;
        nasm_free(y->import_lib);
        nasm_free(y->size_text);
        nasm_free(y);
    }
    hash_free(&nos_chunk_names);
    raa_free(nos_chunk_segments);
    raa_free(nos_undefined_segments);
}

static void nos_cleanup(void)
{
    nos_symbols_finish();
    nos_chunks_check();
    nos_write();
    nos_free();
}

static void nos_init(void)
{
    nos_chunks = NULL;
    nos_chunks_tail = &nos_chunks;
    nos_chunk_count = 0;
    nasm_zero(nos_chunk_names);
    nos_chunk_segments = raa_init();
    nos_default_segment = seg_alloc();

    nos_symbols = NULL;
    nos_symbols_tail = &nos_symbols;
    nos_undefined_segments = raa_init();

    nos_image_seg = seg_alloc() + 1;
    backend_label("..image", nos_image_seg, 0);
    nos_thread_seg = seg_alloc() + 1;
    backend_label("..thread", nos_thread_seg, 0);
    nos_import_seg = seg_alloc() + 1;
    backend_label("..import", nos_import_seg, 0);
    nos_thread_index_seg = seg_alloc() + 1;
    backend_label("..thread_index", nos_thread_index_seg, 0);
    nos_thread_direct_seg = seg_alloc() + 1;
    backend_label("..thread_direct", nos_thread_direct_seg, 0);
}

extern macros_t nos_stdmac[];

const struct ofmt of_nos = {
    "Nocturne の .NOS オブジェクト（x86-64）",
    "nos",
    ".NOBJ",
    OFMT_ZERODATA,
    64,
    null_debug_arr,
    &null_debug_form,
    nos_stdmac,
    nos_init,
    null_reset,
    nos_out,
    nos_symdef,
    nos_section,
    NULL, /* herelabel */
    nos_sectalign,
    null_segbase,
    null_directive,
    nos_cleanup,
    NULL /* pragmas */
};

#endif /* OF_NOS */
