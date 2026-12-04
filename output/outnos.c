/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/*
 * 出力形式 -f nos：Nocturne のオブジェクト .NOBJ（docs/nos.md の 5 章。書き方は 5.6）。形式の定義と読み手は Nocturne の木の
 * common/nos.h と common/nos_read.h にあり、書いたファイルは読み手に通してから出す。命令とレジスターの知識は nosisa.c にある。
 *
 * section は、global のラベルを定義する所で塊に分ける。塊ごとに NASM の segment を一つ持ち（herelabel の subsection）、
 * 位置は section の中の位置のまま続く（copyoffset）。だから同じ塊の中の参照は NASM が解き、塊をまたぐ参照は書き換えの項になる。
 * 塊の一覧は周ごとに作り直し、中身、書き換えの項、印は最後の周で集める。
 */

#include "compiler.h"

#include "nasm.h"
#include "nasmlib.h"
#include "nctype.h"
#include "error.h"
#include "labels.h"
#include "raa.h"
#include "hashtbl.h"
#include "stdscan.h"
#include "eval.h"
#include "quote.h"
#include "srcfile.h"
#include "macros.h"
#include "cfiid.h"
#include "outform.h"
#include "nosisa.h"

#include "common/nos.h"
#include "common/nos_read.h"

/* ---- 伸びる並び ---- */

static void *grow(void *at, size_t *cap, size_t need, size_t size)
{
    size_t n;

    if (need <= *cap)
        return at;
    for (n = *cap ? *cap : 8; n < need; n *= 2)
        ;
    *cap = n;
    return nasm_realloc(at, n * size);
}

#define VEC_OF(type) struct { type *at; size_t count, cap; }
#define vec_push(v) ((v)->at = grow((v)->at, &(v)->cap, (v)->count + 1, sizeof *(v)->at), &(v)->at[(v)->count++])
#define vec_free(v) (nasm_free((v)->at), (v)->at = NULL, (v)->count = (v)->cap = 0)

struct bytes {
    uint8_t *at;
    size_t count, cap;
};

/* 名前の集合。owned なら、名前の記憶も自分の物 */
struct names {
    const char **at;
    size_t count, cap;
};

/* b の [at, at + n) に data を書く（data が NULL なら 0）。b を越えれば、間を 0 で延ばす */
static void bytes_write(struct bytes *b, size_t at, const void *data, size_t n)
{
    size_t end = at + n;

    if (end > b->count) {
        b->at = grow(b->at, &b->cap, end, 1);
        memset(b->at + b->count, 0, end - b->count);
        b->count = end;
    }
    if (data)
        memcpy(b->at + at, data, n);
    else
        memset(b->at + at, 0, n);
}

static uint64_t align_up(uint64_t x, uint64_t align)
{
    return (x + align - 1) & ~(align - 1);
}

/* 集合に名前を足す。同じ名前があれば足さず、false を返す */
static bool names_add(struct names *set, const char *name)
{
    size_t i;

    for (i = 0; i < set->count; i++)
        if (!strcmp(set->at[i], name))
            return false;
    *vec_push(set) = name;
    return true;
}

static void names_free_owned(struct names *set)
{
    size_t i;

    for (i = 0; i < set->count; i++)
        nasm_free((char *)set->at[i]);
    vec_free(set);
}

/* ---- 誤りと字句 ---- */

/* 覚えておいた場所の誤り */
static void printf_func(2, 3) error_at(struct src_location where, const char *fmt, ...)
{
    struct src_location old = src_update(where);
    va_list ap;

    va_start(ap, fmt);
    nasm_verror(ERR_NONFATAL, fmt, ap);
    va_end(ap);
    src_update(old);
}

/* 空白で区切った語を一つ取る。引用した文字列の中の空白では区切らない。語が無ければ false */
static bool next_word(const char **p, const char **word, size_t *len)
{
    const char *s = nasm_skip_spaces(*p), *e = s;

    if (!*s)
        return false;
    while (*e && !nasm_isspace(*e)) {
        if (nasm_isquote(*e)) {
            const char *close = nasm_skip_string(e);

            e = *close ? close + 1 : close;
        } else {
            e++;
        }
    }
    *word = s;
    *len = e - s;
    *p = e;
    return true;
}

/* text[0, len) が引用した文字列一つなら、中身（空でない UTF-8、0 の byte を含まない）を nasm_strndup して返す。違えば NULL */
static char *unquote(const char *text, size_t len)
{
    char *copy, *end;
    size_t n;

    if (!len || !nasm_isquote(*text))
        return NULL;
    copy = nasm_strndup(text, len);
    n = nasm_unquote(copy, &end);
    if (*end != *text || end + 1 != copy + len || memchr(copy, '\0', n) ||
        !nos_text_valid((const uint8_t *)copy, n)) {
        nasm_free(copy);
        return NULL;
    }
    return copy;
}

/* ---- section と塊 ---- */

struct chunk;

struct reloc {
    uint64_t kind;              /* enum nos_reloc_kind */
    int64_t place;              /* 場所。section の中の位置（作った塊は塊の中の位置） */
    int32_t tsegment;           /* 相手の segment。THREAD_INDEX_RELATIVE32 は NO_SEG */
    int64_t toffset;            /* 相手の segment の中の位置 */
    int64_t extra;              /* 加数に足す、命令の形から来る値（5.4） */
    bool word;                  /* wrt ..word：相手は塊でなく、インポートか道の基の名前そのもの */
    struct src_location where;

    /* 後始末で決める相手：塊か、SYMBOLS の添字 */
    struct chunk *target;
    uint64_t symbol;
};

struct section;

struct chunk {
    struct chunk *next;         /* 同じ section の次の塊、作った塊の次の塊 */
    struct section *section;    /* 作った巻き戻しの塊は NULL */
    struct chunk *records_of;   /* 作った巻き戻しの塊：記録の範囲の code の塊 */
    int32_t seg;
    int64_t start;              /* section の中の先頭の位置 */
    int64_t end;                /* section の中の終わりの位置 */
    struct bytes data;          /* 中身（位置は start から） */
    VEC_OF(struct reloc) relocs;
    struct names features;      /* 命令が要る機能の名前（nosisa の名前で、記憶は持たない） */

    /* 頼まれた揃え：pending は sectalign の後、揃えた所より後ろにまだ何も書いていない物 */
    uint64_t pending_align, need_align;
    int64_t pending_point;
    struct src_location pending_where, need_where;

    /* 前向きの CFI（nos_cfi_entry） */
    bool cfi;
    uint64_t cfi_id;
    struct src_location cfi_where;

    /* 後始末で決める物 */
    uint64_t align, bias;       /* 揃えと、先頭の前に置く byte の数（CFI の識別子） */
    uint64_t table, entry_bytes;
    uint64_t index;             /* CHUNKS の添字。ファイルに入れない塊は NOS_NO_INDEX */
    uint64_t anchor;            /* 参照の相手の SYMBOLS の添字。まだ無ければ NOS_NO_INDEX */
    uint64_t anchor_pos;
    bool defines, referenced;
    const char *assumed_by;     /* ASSUMED にした印の名前。無ければ NULL */
    struct names allowed;       /* ASSUMED の塊の命令に許す機能（印の記憶を借りる） */
    struct src_location allowed_where;
};

struct section {
    struct section *next;
    char *name;
    uint64_t kind;              /* enum nos_chunk_kind */
    uint64_t flags;             /* NOS_CHUNK_KEEP */
    uint64_t align;             /* 2 の冪。align= と sectalign の最大 */
    char *attached;             /* ATTACHED の名前 */
    int32_t seg;                /* 先頭の塊の segment */
    struct chunk *first, *last; /* この周の塊 */
};

static struct section *sections, **sections_tail = &sections;
static struct hash_table section_index;
static struct RAA *chunk_by_seg;        /* seg >> 1 → この周の struct chunk */

static struct chunk *chunk_of(int32_t seg)
{
    return seg == NO_SEG || seg < 0 ? NULL : raa_read_ptr(chunk_by_seg, seg >> 1);
}

static uint64_t chunk_kind(const struct chunk *c)
{
    return c->section ? c->section->kind : NOS_CHUNK_UNWIND;
}

static const struct nos_chunk_rule *chunk_rule(const struct chunk *c)
{
    return nos_rule_chunk(chunk_kind(c));
}

static struct chunk *chunk_new(struct section *s, int32_t seg, int64_t start)
{
    struct chunk *c;

    nasm_new(c);
    c->section = s;
    c->seg = seg;
    c->start = c->end = start;
    c->index = c->anchor = NOS_NO_INDEX;
    if (s) {
        if (s->last)
            s->last->next = c;
        else
            s->first = c;
        s->last = c;
        chunk_by_seg = raa_write_ptr(chunk_by_seg, seg >> 1, c);
    }
    return c;
}

static void chunk_free(struct chunk *c)
{
    vec_free(&c->data);
    vec_free(&c->relocs);
    vec_free(&c->features);
    vec_free(&c->allowed);
    nasm_free(c);
}

/* 塊の種類の名前（読み手の決まりの表の名前を小文字にした物）で種類を引く。無ければ 0 */
static uint64_t chunk_kind_named(const char *name, size_t len)
{
    const struct nos_chunk_rule *rule;
    uint64_t kind;

    for (kind = 1; (rule = nos_rule_chunk(kind)); kind++)
        if (strlen(rule->name) == len && !nasm_strnicmp(rule->name, name, len))
            return kind;
    return 0;
}

/* 書かなければ名前の接頭辞で決める種類（5.6）。接頭辞の後ろは終わりか '.' */
static const struct {
    const char *prefix;
    uint64_t kind;
} section_prefixes[] = {
    { ".text", NOS_CHUNK_CODE },
    { ".rodata", NOS_CHUNK_CONSTANT },
    { ".data", NOS_CHUNK_DATA },
    { ".bss", NOS_CHUNK_ZERO },
    { ".tdata", NOS_CHUNK_THREAD_DATA },
    { ".tbss", NOS_CHUNK_THREAD_ZERO },
    { ".unwind", NOS_CHUNK_UNWIND },
};

/* 使えない名前（5.6）。dot が真なら、接頭辞の後ろは終わりか '.'。偽なら、ただの接頭辞 */
static const struct {
    const char *prefix;
    bool dot;
} section_banned[] = {
    { ".init_array", true },
    { ".fini_array", true },
    { ".eh_frame", true },
    { ".debug_", false },
    { "nos.", false },
};

static bool has_prefix(const char *name, const char *prefix, bool dot)
{
    size_t n = strlen(prefix);

    return !strncmp(name, prefix, n) && (!dot || name[n] == '\0' || name[n] == '.');
}

/*
 * 種類ごとの既定の揃え：命令はアーキテクチャーが決め、添付の byte の並びは 1、ほかは 64 bit の語。
 * 揃えを要る所は、書く人が section の align= か align で頼む。
 */
static uint64_t default_align(uint64_t kind)
{
    switch (kind) {
    case NOS_CHUNK_CODE:
        return nosisa_code_align;
    case NOS_CHUNK_ATTACHED:
        return 1;
    default:
        return alignof(uint64_t);
    }
}

static struct section *section_find(const char *name)
{
    void **found = hash_find(&section_index, name, NULL);

    return found ? *found : NULL;
}

/* section 名前 [種類] [align=2 の冪] [keep]（5.6）。名前が使えなければ NULL */
static struct section *section_declare(const char *value)
{
    struct section *s = NULL;
    struct hash_insert hi;
    const char *p = value, *word;
    char *name, *attached = NULL;
    uint64_t kind = 0, align = 0, flags = 0;
    size_t len, i;

    if (!next_word(&p, &word, &len)) {
        nasm_nonfatal("section の名前が無い");
        return NULL;
    }
    name = nasm_strndup(word, len);
    for (i = 0; i < ARRAY_SIZE(section_banned); i++) {
        if (has_prefix(name, section_banned[i].prefix, section_banned[i].dot)) {
            nasm_nonfatal("section `%s' の名前は使えない（docs/nos.md の 5.6）", name);
            goto fail;
        }
    }

    while (next_word(&p, &word, &len)) {
        const char *eq = memchr(word, '=', len);
        size_t key = eq ? (size_t)(eq - word) : len, value_len = eq ? len - key - 1 : 0;
        uint64_t k;

        if (eq && key == 5 && !nasm_strnicmp(word, "align", 5)) {
            char *number = nasm_strndup(eq + 1, value_len);
            bool err;
            int64_t v = readnum(number, &err);

            if (err || v <= 0 || !is_power2((uint64_t)v))
                nasm_nonfatal("section `%s' の align=%s は 2 の冪でない", name, number);
            else if ((uint64_t)v > align)
                align = v;
            nasm_free(number);
        } else if (!eq && len == 4 && !nasm_strnicmp(word, "keep", 4)) {
            flags |= NOS_CHUNK_KEEP;
        } else if ((k = chunk_kind_named(word, key))) {
            if (kind && kind != k) {
                nasm_nonfatal("section `%s' に種類が二つある", name);
                goto fail;
            }
            kind = k;
            if (nos_rule_chunk(k)->flags & NOS_CHUNK_RULE_NAMED) {
                char *text = eq ? unquote(eq + 1, value_len) : NULL;

                if (!text) {
                    nasm_nonfatal("section `%s' の %.*s には、=\"添付の名前\"（空でない UTF-8）を書く", name,
                                  (int)key, word);
                    continue;
                }
                nasm_free(attached);
                attached = text;
            } else if (eq) {
                nasm_nonfatal("section `%s' の %.*s は値を持たない", name, (int)key, word);
            }
        } else {
            nasm_nonfatal("section `%s' の属性 `%.*s' を知らない（docs/nos.md の 5.6）", name, (int)len, word);
        }
    }

    s = section_find(name);
    if (!kind)
        kind = s ? s->kind : 0;
    for (i = 0; !kind && i < ARRAY_SIZE(section_prefixes); i++)
        if (has_prefix(name, section_prefixes[i].prefix, true))
            kind = section_prefixes[i].kind;
    if (!kind) {
        nasm_nonfatal("section `%s' の種類が決まらない：名前の接頭辞か、種類を書く（docs/nos.md の 5.6）", name);
        goto fail;
    }
    if (!s) {
        if ((nos_rule_chunk(kind)->flags & NOS_CHUNK_RULE_NAMED) && !attached) {
            nasm_nonfatal("section `%s' の attached には、=\"添付の名前\" を書く", name);
            goto fail;
        }
        nasm_new(s);
        s->name = name;
        s->kind = kind;
        s->align = default_align(kind);
        s->attached = attached;
        s->seg = seg_alloc();
        *sections_tail = s;
        sections_tail = &s->next;
        hash_find(&section_index, s->name, &hi);
        hash_add(&hi, s->name, s);
    } else {
        if (s->kind != kind)
            nasm_nonfatal("section `%s' の種類が、前の宣言と違う", name);
        if (attached && strcmp(attached, s->attached))
            nasm_nonfatal("section `%s' の添付の名前が、前の宣言と違う", name);
        nasm_free(attached);
        nasm_free(name);
    }
    if (align > s->align)
        s->align = align;
    s->flags |= flags;
    return s;

fail:
    nasm_free(attached);
    nasm_free(name);
    return NULL;
}

/* ---- wrt と特別な名前（5.4、5.6） ---- */

enum wrt {
    WRT_NONE,
    WRT_IMAGE,
    WRT_THREAD,
    WRT_THREAD_DIRECT,
    WRT_WORD,
    WRT_COUNT
};

static const char *const wrt_names[WRT_COUNT] = {
    [WRT_IMAGE] = "..image",
    [WRT_THREAD] = "..thread",
    [WRT_THREAD_DIRECT] = "..thread_direct",
    [WRT_WORD] = "..word",
};

static int32_t wrt_seg[WRT_COUNT];
static int32_t thread_index_seg;        /* ..thread_index（THREAD_INDEX_RELATIVE32 の相手） */

/* 書き方から書き換えの種類へ（5.6 の表）。幅は読み手の決まりの表の幅 */
static const struct {
    enum out_type type;
    enum wrt wrt;
    bool thread_index;
    uint64_t kind;
} reloc_forms[] = {
    { OUT_ADDRESS, WRT_NONE, false, NOS_RELOC_ABSOLUTE64 },
    { OUT_ADDRESS, WRT_IMAGE, false, NOS_RELOC_IMAGE64 },
    { OUT_ADDRESS, WRT_THREAD, false, NOS_RELOC_THREAD32 },
    { OUT_ADDRESS, WRT_THREAD, false, NOS_RELOC_THREAD64 },
    { OUT_ADDRESS, WRT_THREAD_DIRECT, false, NOS_RELOC_THREAD_DIRECT32 },
    { OUT_RELADDR, WRT_NONE, false, NOS_RELOC_RELATIVE32 },
    { OUT_RELADDR, WRT_NONE, false, NOS_RELOC_RELATIVE64 },
    { OUT_RELADDR, WRT_WORD, false, NOS_RELOC_WORD_RELATIVE32 },
    { OUT_RELADDR, WRT_NONE, true, NOS_RELOC_THREAD_INDEX_RELATIVE32 },
};

/* 相手がスレッドごとのデータの名前である種類 */
static bool reloc_wants_thread(uint64_t kind)
{
    size_t i;

    for (i = 0; i < ARRAY_SIZE(reloc_forms); i++)
        if (reloc_forms[i].kind == kind)
            return reloc_forms[i].wrt == WRT_THREAD || reloc_forms[i].wrt == WRT_THREAD_DIRECT;
    return false;
}

static enum wrt wrt_of(int32_t twrt)
{
    int w;

    if (twrt == NO_SEG)
        return WRT_NONE;
    for (w = WRT_NONE + 1; w < WRT_COUNT; w++)
        if (wrt_seg[w] == twrt)
            return w;
    return WRT_COUNT;
}

/* ---- 最後の周で集める印 ---- */

struct mark {
    char *name;                 /* ソースに書いた名前 */
    struct src_location where;
};

/* nos_assumes と nos_path：塊を ASSUMED にし、命令の機能を features に限る */
struct assume {
    const char *directive;
    struct mark target;
    struct mark base;           /* nos_path の基の名前（nos_assumes は name が NULL） */
    struct names features;      /* 記憶は自分の物 */
    struct names cpus;          /* 記憶は自分の物 */
};

struct table_mark {
    struct mark target;
    uint64_t table;
};

struct unwind_record {
    int32_t segment;
    int64_t start, length;
    int32_t scope_segment;      /* スコープが無ければ NO_SEG */
    int64_t scope_offset;
    uint64_t frame;
    uint64_t *saved;            /* nosisa_saved_count 個 */
    struct src_location where;
};

static VEC_OF(struct assume) assumes;
static VEC_OF(struct table_mark) table_marks;
static VEC_OF(struct unwind_record) unwind_records;
static bool branch_targets;

static void marks_free(void)
{
    size_t i;

    for (i = 0; i < assumes.count; i++) {
        nasm_free(assumes.at[i].target.name);
        nasm_free(assumes.at[i].base.name);
        names_free_owned(&assumes.at[i].features);
        names_free_owned(&assumes.at[i].cpus);
    }
    vec_free(&assumes);
    for (i = 0; i < table_marks.count; i++)
        nasm_free(table_marks.at[i].target.name);
    vec_free(&table_marks);
    for (i = 0; i < unwind_records.count; i++)
        nasm_free(unwind_records.at[i].saved);
    vec_free(&unwind_records);
    branch_targets = false;
}

/* ---- 出力形式の口 ---- */

static void pre_define(const char *name, uint64_t value)
{
    char *define = nasm_asprintf("%s=%"PRIu64, name, value);

    pp_pre_define(define);
    nasm_free(define);
}

static void nos_init(void)
{
    const struct nos_clause_rule *clause;
    uint64_t kind;
    int w;

    for (w = WRT_NONE + 1; w < WRT_COUNT; w++) {
        wrt_seg[w] = seg_alloc() + 1;
        backend_label(wrt_names[w], wrt_seg[w], 0);
    }
    thread_index_seg = seg_alloc();
    backend_label("..thread_index", thread_index_seg, 0);

    /* outnos.mac の巻き戻しの表のマクロが使う、common/nos.h の大きさと値。節の種類は読み手の決まりの表の名前の小文字 */
    pre_define("__?nos_unwind_scope_bytes?__", sizeof(struct nos_unwind_scope));
    pre_define("__?nos_unwind_site_bytes?__", sizeof(struct nos_unwind_site));
    pre_define("__?nos_unwind_clause_bytes?__", sizeof(struct nos_unwind_clause));
    pre_define("__?nos_scope_stop?__", NOS_UNWIND_SCOPE_STOP);
    for (kind = 0; (clause = nos_rule_clause(kind)); kind++) {
        char *name = nasm_asprintf("__?nos_clause_%s?__", clause->name);
        char *p;

        for (p = name; *p; p++)
            *p = nasm_tolower(*p);
        pre_define(name, kind);
        nasm_free(name);
    }
}

static void nos_reset(void)
{
    struct section *s;

    for (s = sections; s; s = s->next) {
        struct chunk *c, *next;

        for (c = s->first; c; c = next) {
            next = c->next;
            chunk_free(c);
        }
        s->first = s->last = NULL;
    }
    raa_free(chunk_by_seg);
    chunk_by_seg = NULL;
    marks_free();
}

static int32_t nos_section(char *name, int *bits)
{
    struct section *s;

    *bits = 64;
    s = section_declare(name ? name : ".text");
    if (!s)
        return NO_SEG;
    if (!s->first)
        chunk_new(s, s->seg, 0);
    return s->last->seg;
}

/* global のラベルで塊を分ける（塊に何も書いていない所では分けない） */
static int32_t nos_herelabel(const char *name, enum label_type type, int32_t seg, int32_t *subsection,
                             bool *copyoffset)
{
    struct chunk *c = chunk_of(seg);

    (void)name;
    if (type != LBL_GLOBAL || !c || c->section->last != c || location.offset == c->start)
        return seg;
    if (*subsection == NO_SEG)
        *subsection = seg_alloc();
    *copyoffset = true;
    return chunk_new(c->section, *subsection, location.offset)->seg;
}

static void nos_sectalign(int32_t seg, unsigned int value)
{
    struct chunk *c = chunk_of(seg);

    if (!c)
        return;
    if (value > c->section->align)
        c->section->align = value;
    if (value > c->pending_align) {
        c->pending_align = value;
        c->pending_where = src_where();
    }
    c->pending_point = align_up(location.offset, c->pending_align);
}

static int32_t nos_segbase(int32_t segment)
{
    (void)segment;
    return NO_SEG;              /* .NOBJ に segment は無い */
}

static void add_feature(void *ctx, const char *feature)
{
    names_add(ctx, feature);
}

/* 書き換えの項を一つ足す */
static void add_reloc(struct chunk *c, const struct out_data *data)
{
    const struct nos_chunk_rule *rule = chunk_rule(c);
    enum wrt wrt = wrt_of(data->twrt);
    bool thread_index = data->tsegment == thread_index_seg;
    struct reloc *r;
    size_t i;

    for (i = 0; i < ARRAY_SIZE(reloc_forms); i++) {
        if (reloc_forms[i].type == data->type && reloc_forms[i].wrt == wrt &&
            reloc_forms[i].thread_index == thread_index && nos_rule_reloc(reloc_forms[i].kind)->bytes == data->size)
            break;
    }
    if (i == ARRAY_SIZE(reloc_forms)) {
        nasm_nonfatal("この %"PRIu64" byte の%s番地は、.NOBJ の書き換えの項にできない（docs/nos.md の 5.6）",
                      data->size, data->type == OUT_RELADDR ? "相対の" : "");
        return;
    }
    if (!(rule->flags & NOS_CHUNK_RULE_CONTENT)) {
        nasm_nonfatal("中身を持たない section `%s' に番地は書けない", c->section->name);
        return;
    }
    if (reloc_forms[i].kind == NOS_RELOC_ABSOLUTE64 && (rule->flags & NOS_CHUNK_RULE_CODE)) {
        nasm_nonfatal("code の塊に dq の番地（ABSOLUTE64）は書けない（docs/nos.md の 5.6）");
        return;
    }

    r = vec_push(&c->relocs);
    memset(r, 0, sizeof *r);
    r->kind = reloc_forms[i].kind;
    r->place = data->loc.offset;
    r->tsegment = thread_index ? NO_SEG : data->tsegment;
    r->toffset = data->toffset;
    r->extra = data->type == OUT_RELADDR ? data->loc.offset - data->relbase : 0;
    r->word = wrt == WRT_WORD;
    r->where = src_where();
    r->symbol = NOS_NO_INDEX;
}

static void nos_output(const struct out_data *data)
{
    struct chunk *c = chunk_of(data->loc.segment);
    const struct nos_chunk_rule *rule;
    int64_t at;

    if (!c)
        panic();
    rule = chunk_rule(c);
    at = data->loc.offset - c->start;

    /* 命令の最後の一片で、命令が要る機能を引く（EVEX の前置はもう書き終えている） */
    if (data->itemp && data->ins && data->insoffs + (int64_t)data->size == data->inslen) {
        struct names scratch = { NULL, 0, 0 };
        const char *reason;

        reason = nosisa_features(data->itemp, data->ins, add_feature,
                                 (rule->flags & NOS_CHUNK_RULE_CODE) ? &c->features : &scratch);
        vec_free(&scratch);
        if (reason)
            nasm_nonfatal("%s（docs/nos.md の 5.6）", reason);
    }

    if (c->pending_align && data->loc.offset >= c->pending_point) {
        if (c->pending_align > c->need_align) {
            c->need_align = c->pending_align;
            c->need_where = c->pending_where;
        }
        c->pending_align = 0;
    }

    switch (data->type) {
    case OUT_RESERVE:
        if (rule->flags & NOS_CHUNK_RULE_CONTENT) {
            nasm_warn(WARN_ZEROING, "中身を持つ section `%s' の予約は 0 になる", c->section->name);
            bytes_write(&c->data, at, NULL, data->size);
        }
        break;
    case OUT_ZERODATA:
        if (rule->flags & NOS_CHUNK_RULE_CONTENT)
            bytes_write(&c->data, at, NULL, data->size);
        break;
    case OUT_RAWDATA:
        if (!(rule->flags & NOS_CHUNK_RULE_CONTENT)) {
            nasm_nonfatal("中身を持たない section `%s' には予約（resb など）だけを書ける", c->section->name);
            break;
        }
        bytes_write(&c->data, at, data->data, data->size);
        break;
    case OUT_ADDRESS:
    case OUT_RELADDR:
        add_reloc(c, data);
        if (rule->flags & NOS_CHUNK_RULE_CONTENT)
            bytes_write(&c->data, at, NULL, data->size);
        break;
    default:
        nasm_nonfatal(".NOBJ に segment の参照は無い");
        break;
    }
    if (data->loc.offset + (int64_t)data->size > c->end)
        c->end = data->loc.offset + data->size;
}

/* ---- 指示（5.6） ---- */

/* value を、引用と括弧の外の ',' で区切る。前後の空白を除いた引数の並びを返す（記憶は value の中） */
static size_t split_args(char *value, char **args, size_t max)
{
    size_t n = 0;
    int depth = 0;
    char *p, *start = value;

    if (!*nasm_skip_spaces(value))
        return 0;
    for (p = value;; p++) {
        if (nasm_isquote(*p)) {
            char *close = nasm_skip_string(p);

            if (!*close)
                p = close;
            else {
                p = close;
                continue;
            }
        }
        if (*p == '(' || *p == '[')
            depth++;
        else if ((*p == ')' || *p == ']') && depth)
            depth--;
        if (*p == '\0' || (*p == ',' && !depth)) {
            bool last = *p == '\0';
            char *end = p;

            while (end > start && nasm_isspace(end[-1]))
                end--;
            *end = '\0';
            if (n < max)
                args[n] = nasm_skip_spaces(start);
            n++;
            if (last)
                break;
            start = p + 1;
        }
    }
    return n;
}

/* 名前：識別子か $"…"（5.6）。nasm_strdup した名前を返す。合わなければ NULL */
static char *parse_name(const char *arg, const char *directive)
{
    const char *p;
    char *name;

    if (arg[0] == '$' && nasm_isquote(arg[1])) {
        name = unquote(arg + 1, strlen(arg + 1));
        if (!name)
            nasm_nonfatal("%s：名前 `%s' が、空でない UTF-8 の閉じた文字列でない", directive, arg);
    } else {
        if (arg[0] == '$')
            arg++;
        if (!nasm_isidstart(*arg)) {
            nasm_nonfatal("%s：名前が要る", directive);
            return NULL;
        }
        for (p = arg + 1; *p; p++) {
            if (!nasm_isidchar(*p)) {
                nasm_nonfatal("%s：名前 `%s' の後ろに余分な物がある", directive, arg);
                return NULL;
            }
        }
        name = nasm_strdup(arg);
    }
    if (name && *name == '.') {
        nasm_nonfatal("%s：名前は `.' で始まらない名前である（docs/nos.md の 5.6）", directive);
        nasm_free(name);
        return NULL;
    }
    return name;
}

/* 引用した文字列一つ。nasm_strdup した中身を返す。合わなければ NULL */
static char *parse_string(const char *arg, const char *directive)
{
    char *text = unquote(arg, strlen(arg));

    if (!text)
        nasm_nonfatal("%s：`%s' は、空でない UTF-8 の、引用した文字列一つでない", directive, arg);
    return text;
}

/* 式を評価する。値を *value、segment を *segment（定数なら NO_SEG）に書く */
static bool parse_expr(const char *arg, int64_t *value, int32_t *segment, const char *what)
{
    struct tokenval tokval;
    char *text = nasm_strdup(arg);
    bool ok = false;
    expr *e;

    stdscan_reset(text);
    tokval.t_type = TOKEN_INVALID;
    e = evaluate(stdscan, NULL, &tokval, NULL, true, NULL);
    if (!e) {
        /* evaluate が誤りを出した */
    } else if (tokval.t_type != TOKEN_EOS) {
        nasm_nonfatal("%s：式 `%s' の後ろに余分な物がある", what, arg);
    } else if (is_simple(e)) {
        *value = reloc_value(e);
        *segment = NO_SEG;
        ok = true;
    } else if (is_reloc(e) && reloc_wrt(e) == NO_SEG) {
        *value = reloc_value(e);
        *segment = reloc_seg(e);
        ok = true;
    } else {
        nasm_nonfatal("%s：式 `%s' は、定数でも塊の中の位置でもない", what, arg);
    }
    nasm_free(text);
    return ok;
}

/* 条件の文字列：`,` で区切った機能の名前（3.11）と、cpu: の型の名前。tune: は無視する（5.3） */
static bool parse_condition(const char *text, struct names *features, struct names *cpus, const char *directive)
{
    const char *p = text;

    for (;;) {
        const char *comma = strchr(p, ','), *end = comma ? comma : p + strlen(p), *q;
        size_t n;

        while (p < end && nasm_isspace(*p))
            p++;
        for (q = end; q > p && nasm_isspace(q[-1]); q--)
            ;
        n = q - p;
        if (cpus && n > 4 && !memcmp(p, "cpu:", 4)) {
            if (!nos_machine_name_valid((const uint8_t *)p + 4, n - 4)) {
                nasm_nonfatal("%s：CPU の型の名前 `%.*s' が名前の決まりに合わない（docs/nos.md の 3.11）",
                              directive, (int)(n - 4), p + 4);
                return false;
            }
            names_add(cpus, nasm_strndup(p + 4, n - 4));
        } else if (cpus && n > 5 && !memcmp(p, "tune:", 5)) {
            /* 調律はコンパイラーの物で、ファイルに入らない */
        } else if (!nos_machine_name_valid((const uint8_t *)p, n)) {
            nasm_nonfatal("%s：機能の名前 `%.*s' が名前の決まりに合わない（docs/nos.md の 3.11）", directive, (int)n, p);
            return false;
        } else {
            char *name = nasm_strndup(p, n);

            if (!names_add(features, name))
                nasm_free(name);
        }
        if (!comma)
            return true;
        p = comma + 1;
    }
}

static void assume_free(struct assume *a)
{
    nasm_free(a->target.name);
    nasm_free(a->base.name);
    names_free_owned(&a->features);
    names_free_owned(&a->cpus);
}

/* nos_assumes 名前, "機能,…" */
static enum directive_result dir_assumes(char *value)
{
    static const char directive[] = "nos_assumes";
    struct assume a = { .directive = directive };
    char *args[2], *text = NULL;

    if (split_args(value, args, 2) != 2) {
        nasm_nonfatal("%s：名前と、引用した機能の並びを書く", directive);
        return DIRR_ERROR;
    }
    a.target.where = src_where();
    if (!(a.target.name = parse_name(args[0], directive)) || !(text = parse_string(args[1], directive)) ||
        !parse_condition(text, &a.features, NULL, directive)) {
        nasm_free(text);
        assume_free(&a);
        return DIRR_ERROR;
    }
    nasm_free(text);
    *vec_push(&assumes) = a;
    return DIRR_OK;
}

/* nos_path 基の名前, 道の名前, "条件" */
static enum directive_result dir_path(char *value)
{
    static const char directive[] = "nos_path";
    struct assume a = { .directive = directive };
    char *args[3], *text = NULL;

    if (split_args(value, args, 3) != 3) {
        nasm_nonfatal("%s：基の名前、道の名前、引用した条件を書く", directive);
        return DIRR_ERROR;
    }
    a.target.where = a.base.where = src_where();
    if (!(a.base.name = parse_name(args[0], directive)) || !(a.target.name = parse_name(args[1], directive)) ||
        !(text = parse_string(args[2], directive)) || !parse_condition(text, &a.features, &a.cpus, directive)) {
        nasm_free(text);
        assume_free(&a);
        return DIRR_ERROR;
    }
    nasm_free(text);
    *vec_push(&assumes) = a;
    return DIRR_OK;
}

/* nos_table 名前, "表の名前"。表の名前は、表の種類の名前を小文字にした物（5.3） */
static enum directive_result dir_table(char *value)
{
    static const char directive[] = "nos_table";
    const struct nos_table_rule *rules;
    struct table_mark t = { 0 };
    char *args[2], *text;
    uint64_t count, i;

    if (split_args(value, args, 2) != 2) {
        nasm_nonfatal("%s：名前と、引用した表の名前を書く", directive);
        return DIRR_ERROR;
    }
    t.target.where = src_where();
    if (!(text = parse_string(args[1], directive)))
        return DIRR_ERROR;
    rules = nos_table_rules(&count);
    for (i = 0; i < count; i++)
        if ((rules[i].flags & NOS_TABLE_RULE_CHUNK) && !nasm_stricmp(rules[i].name, text))
            t.table = rules[i].kind;
    if (!t.table)
        nasm_nonfatal("%s：表 `%s' は、表の塊の中身にできる表でない（docs/nos.md の 5.1）", directive, text);
    nasm_free(text);
    if (!t.table || !(t.target.name = parse_name(args[0], directive)))
        return DIRR_ERROR;
    *vec_push(&table_marks) = t;
    return DIRR_OK;
}

static enum directive_result dir_branch_targets(char *value)
{
    if (*nasm_skip_spaces(value)) {
        nasm_nonfatal("nos_branch_targets は引数を持たない");
        return DIRR_ERROR;
    }
    branch_targets = true;
    return DIRR_OK;
}

/* nos_cfi_entry "型"：今の塊の先頭に識別子を置く。global のラベルの直後に書く（5.6） */
static enum directive_result dir_cfi_entry(char *value)
{
    static const char directive[] = "nos_cfi_entry";
    struct chunk *c = chunk_of(location.segment);
    char *args[1], *text;

    if (split_args(value, args, 1) != 1 || !(text = parse_string(args[0], directive)))
        return DIRR_ERROR;
    if (!c || location.offset != c->start || c->cfi) {
        nasm_nonfatal("%s は、塊を始める global のラベルの直後に、塊に一度だけ書く（docs/nos.md の 5.6）", directive);
        nasm_free(text);
        return DIRR_ERROR;
    }
    c->cfi = true;
    c->cfi_id = nos_cfi_id(text, strlen(text));
    c->cfi_where = src_where();
    nasm_free(text);
    return DIRR_OK;
}

/* nos_unwind 先頭, 終わり, 基準, オフセット, スコープ [, レジスター, n]… */
static enum directive_result dir_unwind(char *value)
{
    static const char directive[] = "nos_unwind";
    const size_t max = 5 + 2 * nosisa_saved_count;
    struct unwind_record u = { 0 };
    enum directive_result result = DIRR_ERROR;
    char **args = nasm_malloc(max * sizeof *args);
    int64_t end, offset;
    int32_t end_segment, segment;
    size_t n, i, k;

    n = split_args(value, args, max);
    if (n < 5 || n > max || (n - 5) % 2) {
        nasm_nonfatal("%s：先頭、終わり、基準、オフセット、スコープの後に、レジスターと n の組を書く", directive);
        goto done;
    }
    u.where = src_where();
    u.saved = nasm_zalloc(nosisa_saved_count * sizeof *u.saved);

    if (!parse_expr(args[0], &u.start, &u.segment, directive) || !parse_expr(args[1], &end, &end_segment, directive))
        goto done;
    if (u.segment == NO_SEG || end_segment != u.segment || !chunk_of(u.segment) || end <= u.start) {
        nasm_nonfatal("%s：先頭と終わりは、同じ塊の中の位置で、終わりは先頭より後ろである", directive);
        goto done;
    }
    u.length = end - u.start;

    for (k = 0; k < nosisa_base_count; k++)
        if (!nasm_stricmp(args[2], nosisa_bases[k].name))
            break;
    if (k == nosisa_base_count) {
        nasm_nonfatal("%s：基準 `%s' は、フレームの基準のレジスターでない", directive, args[2]);
        goto done;
    }
    if (!parse_expr(args[3], &offset, &segment, directive))
        goto done;
    if (segment != NO_SEG || offset < 0 || ((uint64_t)offset & ~NOS_UNWIND_FRAME_OFFSET)) {
        nasm_nonfatal("%s：オフセットは、0 以上の 8 の倍数の定数である", directive);
        goto done;
    }
    u.frame = nosisa_bases[k].frame | (uint64_t)offset;

    if (!parse_expr(args[4], &u.scope_offset, &u.scope_segment, directive))
        goto done;
    if (u.scope_segment == NO_SEG && u.scope_offset) {
        nasm_nonfatal("%s：スコープは、0 か、スコープの記録のラベルである", directive);
        goto done;
    }

    for (i = 5; i < n; i += 2) {
        int64_t slot;

        for (k = 0; k < nosisa_saved_count; k++)
            if (!nasm_stricmp(args[i], nosisa_saved[k]))
                break;
        if (k == nosisa_saved_count) {
            nasm_nonfatal("%s：`%s' は、巻き戻しの記録が保つレジスターでない", directive, args[i]);
            goto done;
        }
        if (u.saved[k]) {
            nasm_nonfatal("%s：レジスター `%s' が二度ある", directive, args[i]);
            goto done;
        }
        if (!parse_expr(args[i + 1], &slot, &segment, directive))
            goto done;
        if (segment != NO_SEG || slot < 2) {
            nasm_nonfatal("%s：`%s' の n は 2 以上の定数である（[F - 8] は戻りの番地）", directive, args[i]);
            goto done;
        }
        u.saved[k] = slot;
    }
    *vec_push(&unwind_records) = u;
    u.saved = NULL;
    result = DIRR_OK;
done:
    nasm_free(u.saved);
    nasm_free(args);
    return result;
}

static const struct {
    enum directive directive;
    enum directive_result (*handle)(char *value);
} directives[] = {
    { D_NOS_ASSUMES, dir_assumes },
    { D_NOS_PATH, dir_path },
    { D_NOS_TABLE, dir_table },
    { D_NOS_BRANCH_TARGETS, dir_branch_targets },
    { D_NOS_CFI_ENTRY, dir_cfi_entry },
    { D_NOS_UNWIND, dir_unwind },
};

/* 印はラベルを引くので、最後の周で読む */
static enum directive_result nos_directive(enum directive directive, char *value)
{
    size_t i;

    for (i = 0; i < ARRAY_SIZE(directives); i++) {
        if (directives[i].directive != directive)
            continue;
        if (!value || !pass_final())
            return DIRR_OK;
        return directives[i].handle(value);
    }
    return DIRR_UNKNOWN;
}

/* ---- 後始末：名前 ---- */

struct strings {
    struct bytes bytes;
    struct hash_table index;
};

static uint64_t string_add(struct strings *s, const void *text, size_t n)
{
    struct hash_insert hi;
    void **found = hash_findb(&s->index, text, n, &hi);
    uint64_t *offset;
    void *key;

    if (found)
        return *(uint64_t *)*found;
    offset = nasm_malloc(sizeof *offset);
    *offset = s->bytes.count;
    bytes_write(&s->bytes, s->bytes.count, text, n);
    key = nasm_malloc(n ? n : 1);
    memcpy(key, text, n);
    hash_add(&hi, key, offset);
    return *offset;
}

/* 機能の名前の集合を、byte の昇順に並べた NAMES の範囲にする（3.11）。同じ集合は同じ範囲を使う */
struct feature_ranges {
    struct strings *strings;
    VEC_OF(struct nos_name) names;
    struct hash_table index;
};

static int compare_names(const void *a, const void *b)
{
    const char *x = *(const char *const *)a, *y = *(const char *const *)b;
    size_t nx = strlen(x), ny = strlen(y);
    int c = memcmp(x, y, nx < ny ? nx : ny);

    return c ? c : (nx > ny) - (nx < ny);
}

static void feature_range(struct feature_ranges *r, struct names *set, uint64_t *first, uint64_t *count)
{
    struct hash_insert hi;
    struct bytes key = { NULL, 0, 0 };
    uint64_t *range;
    void **found;
    size_t i;

    *first = *count = 0;
    if (!set->count)
        return;
    qsort(set->at, set->count, sizeof *set->at, compare_names);
    for (i = 0; i < set->count; i++)
        bytes_write(&key, key.count, set->at[i], strlen(set->at[i]) + 1);
    found = hash_findb(&r->index, key.at, key.count, &hi);
    if (found) {
        range = *found;
        vec_free(&key);
    } else {
        range = nasm_malloc(2 * sizeof *range);
        range[0] = r->names.count;
        range[1] = set->count;
        for (i = 0; i < set->count; i++) {
            struct nos_name *n = vec_push(&r->names);

            n->name_bytes = strlen(set->at[i]);
            n->name = string_add(r->strings, set->at[i], n->name_bytes);
        }
        hash_add(&hi, key.at, range);
    }
    *first = range[0];
    *count = range[1];
}

struct sym {
    const char *label;          /* ソースの名前（作った名前は NULL） */
    const char *name;           /* ファイルに書く名前 */
    char *owned;                /* name が自分の物なら、その記憶 */
    struct chunk *chunk;        /* 定義の塊。無ければ NULL */
    int32_t segment;
    int64_t offset;             /* 定義なら section の中の位置、外部なら 0 */
    uint64_t scope, flags, size;
    char *library;              /* インポートと転送の先 */
    bool optional;
    bool path_base;
};

struct build {
    struct strings strings;
    struct feature_ranges features;
    VEC_OF(struct sym) syms;
    struct hash_table by_label; /* ソースの名前 → syms の添字 */
    struct RAA *extern_by_seg;  /* 外部の名前の seg >> 1 → syms の添字 + 1 */
    struct chunk *made;         /* 作った巻き戻しの塊の並び */
    VEC_OF(struct chunk *) chunks;      /* ファイルに入れる塊（添字の順） */
};

static void index_label(struct build *b, const char *label, size_t index)
{
    struct hash_insert hi;
    uint64_t *at;

    if (hash_find(&b->by_label, label, &hi))
        return;
    at = nasm_malloc(sizeof *at);
    *at = index;
    hash_add(&hi, nasm_strdup(label), at);
}

static struct sym *sym_by_label(struct build *b, const char *label)
{
    void **found = hash_find(&b->by_label, label, NULL);

    return found ? &b->syms.at[*(uint64_t *)*found] : NULL;
}

/* 名前の印（global、extern、static の : の後ろ。5.6） */
struct attributes {
    bool function, data, thread, export, gate, repeatable, optional;
    char *import, *forward;
    const char *size;           /* 大きさの式（special の中） */
};

enum {
    ON_GLOBAL = 1 << 0,
    ON_EXTERN = 1 << 1,
    ON_STATIC = 1 << 2,
    ON_ALL = ON_GLOBAL | ON_EXTERN | ON_STATIC
};

static const struct {
    const char *name;
    unsigned int on;            /* 書ける宣言 */
    bool value;                 /* 名前=値 */
    size_t field;               /* struct attributes の中の bool か char * */
} attribute_rules[] = {
    { "function", ON_ALL, false, offsetof(struct attributes, function) },
    { "data", ON_ALL, false, offsetof(struct attributes, data) },
    { "thread", ON_ALL, false, offsetof(struct attributes, thread) },
    { "export", ON_GLOBAL, false, offsetof(struct attributes, export) },
    { "gate", ON_GLOBAL, false, offsetof(struct attributes, gate) },
    { "repeatable", ON_GLOBAL, false, offsetof(struct attributes, repeatable) },
    { "optional", ON_EXTERN, false, offsetof(struct attributes, optional) },
    { "import", ON_EXTERN, true, offsetof(struct attributes, import) },
    { "forward", ON_GLOBAL, true, offsetof(struct attributes, forward) },
};

static unsigned int declared_on(enum label_type type)
{
    switch (type) {
    case LBL_GLOBAL:
        return ON_GLOBAL;
    case LBL_STATIC:
        return ON_STATIC;
    default:
        return ON_EXTERN;
    }
}

static bool parse_attributes(const char *special, enum label_type type, const char *name, struct attributes *a)
{
    const char *p = special, *word;
    bool ok = true;
    size_t len, i;

    memset(a, 0, sizeof *a);
    while (p && next_word(&p, &word, &len)) {
        const char *eq = memchr(word, '=', len);
        size_t key = eq ? (size_t)(eq - word) : len;

        for (i = 0; i < ARRAY_SIZE(attribute_rules); i++)
            if (strlen(attribute_rules[i].name) == key && !memcmp(attribute_rules[i].name, word, key) &&
                attribute_rules[i].value == !!eq)
                break;
        if (i == ARRAY_SIZE(attribute_rules)) {
            /* 印でない最初の語から後ろは、大きさの式 */
            a->size = word;
            break;
        }
        if (!(attribute_rules[i].on & declared_on(type))) {
            nasm_nonfatal("名前 `%s' の宣言に、印 `%s' は書けない（docs/nos.md の 5.6）", name, attribute_rules[i].name);
            ok = false;
        } else if (attribute_rules[i].value) {
            char **field = (char **)((char *)a + attribute_rules[i].field);
            char *value = nasm_isquote(eq[1]) ? unquote(eq + 1, len - key - 1) : nasm_strndup(eq + 1, len - key - 1);

            if (!value || !nos_text_valid((const uint8_t *)value, strlen(value))) {
                nasm_nonfatal("名前 `%s' の %s の値が、空でない UTF-8 でない", name, attribute_rules[i].name);
                nasm_free(value);
                ok = false;
            } else {
                nasm_free(*field);
                *field = value;
            }
        } else {
            *(bool *)((char *)a + attribute_rules[i].field) = true;
        }
    }
    if (a->function && a->data) {
        nasm_nonfatal("名前 `%s' に function と data が共にある", name);
        ok = false;
    }
    if (a->gate && !a->export) {
        nasm_nonfatal("名前 `%s' の gate は export と一緒に書く", name);
        ok = false;
    }
    if (a->optional && !a->import) {
        nasm_nonfatal("名前 `%s' の optional は import= と一緒に書く", name);
        ok = false;
    }
    return ok;
}

static void attributes_free(struct attributes *a)
{
    nasm_free(a->import);
    nasm_free(a->forward);
}

static void collect_label(const struct label_info *info, void *ctx)
{
    struct build *b = ctx;
    struct attributes a;
    struct sym s;

    switch (info->type) {
    case LBL_GLOBAL:
    case LBL_STATIC:
    case LBL_REQUIRED:
        break;
    case LBL_COMMON:
        nasm_nonfatal("common の名前 `%s' は .NOBJ に無い（docs/nos.md の 5.2）", info->name);
        return;
    default:
        return;                 /* ラベル、参照されない extern、NASM と出力形式の特別な名前 */
    }
    if (!strncmp(info->label, "..", 2))
        return;
    if (!nos_text_valid((const uint8_t *)info->name, strlen(info->name))) {
        nasm_nonfatal("名前 `%s' が UTF-8 でない", info->name);
        return;
    }
    if (!parse_attributes(info->special, info->type, info->name, &a))
        goto done;

    memset(&s, 0, sizeof s);
    s.label = info->label;
    s.name = info->name;
    s.segment = info->segment;
    s.flags = (a.function ? NOS_SYM_FUNCTION : 0) | (a.thread ? NOS_SYM_THREAD : 0);

    if (info->type == LBL_REQUIRED || !info->defined) {
        /* 外部の名前と転送 */
        if (info->type == LBL_STATIC) {
            nasm_nonfatal("static の名前 `%s' に定義が無い", info->name);
            goto done;
        }
        if (info->type == LBL_GLOBAL && !a.forward) {
            nasm_nonfatal("global の名前 `%s' に、定義も forward= も無い", info->name);
            goto done;
        }
        if (a.size)
            nasm_nonfatal("定義の無い名前 `%s' は大きさを持たない", info->name);
        s.scope = NOS_SCOPE_IMAGE;
        if (a.forward) {
            s.flags |= NOS_SYM_EXPORT | NOS_SYM_IMPORT;
            s.library = a.forward;
            a.forward = NULL;
        } else if (a.import) {
            s.flags |= NOS_SYM_IMPORT;
            s.library = a.import;
            s.optional = a.optional;
            a.import = NULL;
        }
        if (info->type == LBL_REQUIRED)
            b->extern_by_seg = raa_write(b->extern_by_seg, info->segment >> 1, b->syms.count + 1);
    } else {
        /* このファイルの定義 */
        const struct nos_chunk_rule *rule;

        s.chunk = chunk_of(info->segment);
        if (!s.chunk) {
            nasm_nonfatal("名前 `%s' は塊の中の位置でない（名前は塊の中の位置に付ける：docs/nos.md の 5.2）", info->name);
            goto done;
        }
        rule = chunk_rule(s.chunk);
        if (a.thread && !(rule->flags & NOS_CHUNK_RULE_THREAD)) {
            nasm_nonfatal("名前 `%s' の thread は、スレッドごとのデータの section の名前にだけ書ける", info->name);
            goto done;
        }
        if (rule->flags & NOS_CHUNK_RULE_THREAD)
            s.flags |= NOS_SYM_THREAD;
        s.flags |= NOS_SYM_DEFINED | (a.export ? NOS_SYM_EXPORT : 0) | (a.gate ? NOS_SYM_GATE : 0) |
                   (a.repeatable ? NOS_SYM_REPEATABLE : 0);
        s.scope = info->type == LBL_GLOBAL ? NOS_SCOPE_IMAGE : NOS_SCOPE_LOCAL;
        s.offset = info->offset;
        s.chunk->defines = true;
        if (a.size) {
            int64_t size;
            int32_t segment;

            if (parse_expr(a.size, &size, &segment, info->name)) {
                if (segment != NO_SEG || size < 0)
                    nasm_nonfatal("名前 `%s' の大きさが、0 以上の定数でない", info->name);
                else
                    s.size = size;
            }
        }
    }
    index_label(b, info->label, b->syms.count);
    *vec_push(&b->syms) = s;
done:
    attributes_free(&a);
}

/* ---- 後始末：塊 ---- */

/* 塊の揃えと、CFI の識別子の分の前置き */
static void place_chunks(void)
{
    struct section *s;
    struct chunk *c;

    for (s = sections; s; s = s->next) {
        const struct nos_chunk_rule *rule = nos_rule_chunk(s->kind);

        for (c = s->first; c; c = c->next) {
            uint64_t low = c->start ? (uint64_t)c->start & -(uint64_t)c->start : s->align;

            c->align = low < s->align ? low : s->align;
            if (c->need_align > c->align)
                error_at(c->need_where, "塊の中で align %"PRIu64" を頼んだが、塊の揃えは %"PRIu64" である"
                         "（section の揃えを上げるか、塊の先頭を揃える：docs/nos.md の 5.6）", c->need_align, c->align);
            if (rule->flags & NOS_CHUNK_RULE_RECORDS)
                c->entry_bytes = sizeof(struct nos_obj_unwind) + nosisa_saved_count * sizeof(uint64_t);
            if (c->cfi) {
                if (!(rule->flags & NOS_CHUNK_RULE_CODE))
                    error_at(c->cfi_where, "nos_cfi_entry は code の塊にだけ書ける");
                c->bias = align_up(sizeof(uint64_t), c->align);
            }
        }
    }
}

static uint64_t chunk_bytes(const struct chunk *c)
{
    return c->end - c->start + c->bias;
}

/* 名前の定義の、塊の中の位置 */
static uint64_t sym_position(const struct sym *s)
{
    return s->offset - s->chunk->start + s->chunk->bias;
}

/* 印の相手：このファイルで定義した、`.' で始まらない名前 */
static struct sym *mark_target(struct build *b, const struct mark *m, const char *directive)
{
    struct sym *s = sym_by_label(b, m->name);

    if (!s || !s->chunk) {
        error_at(m->where, "%s：`%s' はこのファイルで定義した名前でない", directive, m->name);
        return NULL;
    }
    return s;
}

static void apply_marks(struct build *b)
{
    size_t i, k;

    for (i = 0; i < table_marks.count; i++) {
        const struct table_mark *t = &table_marks.at[i];
        struct sym *s = mark_target(b, &t->target, "nos_table");

        if (!s)
            continue;
        if (!(chunk_rule(s->chunk)->flags & NOS_CHUNK_RULE_TABLE)) {
            error_at(t->target.where, "nos_table：`%s' の塊は表の塊になれない種類である（docs/nos.md の 5.1）",
                     t->target.name);
            continue;
        }
        s->chunk->table = t->table;
        s->chunk->entry_bytes = nos_rule_table(t->table)->entry_bytes;
    }

    for (i = 0; i < assumes.count; i++) {
        struct assume *a = &assumes.at[i];
        struct sym *s = mark_target(b, &a->target, a->directive), *base;
        struct chunk *c;

        if (!s)
            continue;
        if (a->base.name) {
            if (!(base = mark_target(b, &a->base, a->directive)))
                continue;
            if (!(chunk_rule(base->chunk)->flags & NOS_CHUNK_RULE_CODE)) {
                error_at(a->base.where, "%s：`%s' は code の塊の名前でない", a->directive, a->base.name);
                continue;
            }
            base->path_base = true;
        }
        c = s->chunk;
        if (!(chunk_rule(c)->flags & NOS_CHUNK_RULE_CODE)) {
            error_at(a->target.where, "%s：`%s' は code の塊の名前でない", a->directive, a->target.name);
            continue;
        }
        if (c->assumed_by) {
            error_at(a->target.where, "%s：`%s' の塊には、もう %s がある", a->directive, a->target.name, c->assumed_by);
            continue;
        }
        c->assumed_by = a->directive;
        c->allowed_where = a->target.where;
        for (k = 0; k < a->features.count; k++)
            names_add(&c->allowed, a->features.at[k]);
    }
}

/* ASSUMED の塊の命令が要る機能は、許した機能の中にある（5.6） */
static void check_assumed(const struct chunk *c)
{
    size_t i, k;

    for (i = 0; i < c->features.count; i++) {
        for (k = 0; k < c->allowed.count; k++)
            if (!strcmp(c->features.at[i], c->allowed.at[k]))
                break;
        if (k == c->allowed.count)
            error_at(c->allowed_where, "%s：塊の命令が機能 `%s' を要るが、条件に無い", c->assumed_by, c->features.at[i]);
    }
}

/* 作った巻き戻しの塊：記録の範囲の code の塊ごとに一つ（リンカーは、残る code の塊の記録だけを残す） */
static void make_unwind_chunks(struct build *b)
{
    const uint64_t record = sizeof(struct nos_obj_unwind) + nosisa_saved_count * sizeof(uint64_t);
    struct chunk **tail = &b->made;
    size_t i;

    for (i = 0; i < unwind_records.count; i++) {
        const struct unwind_record *u = &unwind_records.at[i];
        struct chunk *code = chunk_of(u->segment), *c;
        struct nos_obj_unwind head;
        struct reloc *r;
        uint64_t at;

        if (!(chunk_rule(code)->flags & NOS_CHUNK_RULE_CODE)) {
            error_at(u->where, "nos_unwind：範囲は code の塊の中にある");
            continue;
        }
        for (c = b->made; c && c->records_of != code; c = c->next)
            ;
        if (!c) {
            c = chunk_new(NULL, NO_SEG, 0);
            c->records_of = code;
            c->align = alignof(struct nos_obj_unwind);
            c->entry_bytes = record;
            *tail = c;
            tail = &c->next;
        }
        at = c->data.count;
        head.start = 0;
        head.length = u->length;
        head.scope = 0;
        head.frame = u->frame;
        bytes_write(&c->data, at, &head, sizeof head);
        bytes_write(&c->data, at + sizeof head, u->saved, nosisa_saved_count * sizeof(uint64_t));
        c->end = c->data.count;

        r = vec_push(&c->relocs);
        memset(r, 0, sizeof *r);
        r->kind = NOS_RELOC_IMAGE64;
        r->place = at + offsetof(struct nos_obj_unwind, start);
        r->tsegment = u->segment;
        r->toffset = u->start;
        r->where = u->where;
        r->symbol = NOS_NO_INDEX;
        if (u->scope_segment != NO_SEG) {
            r = vec_push(&c->relocs);
            memset(r, 0, sizeof *r);
            r->kind = NOS_RELOC_IMAGE64;
            r->place = at + offsetof(struct nos_obj_unwind, scope);
            r->tsegment = u->scope_segment;
            r->toffset = u->scope_offset;
            r->where = u->where;
            r->symbol = NOS_NO_INDEX;
        }
    }
}

/* 全部の塊を、section の順、作った塊の順にたどる。*s は c の section */
static struct chunk *next_chunk(struct build *b, struct section **s, struct chunk *c)
{
    if (c && c->next)
        return c->next;
    if (c && !c->section)
        return NULL;            /* 作った塊の終わり */
    for (*s = c ? (*s)->next : sections; *s; *s = (*s)->next)
        if ((*s)->first)
            return (*s)->first;
    return b->made;
}

/* wrt ..word の相手：インポートか、nos_path の基の関数（5.6） */
static bool word_target(struct build *b, const struct reloc *r, uint64_t *symbol)
{
    uint64_t ext = r->tsegment == NO_SEG ? 0 : raa_read(b->extern_by_seg, r->tsegment >> 1);
    size_t i;

    if (ext) {
        if ((b->syms.at[ext - 1].flags & (NOS_SYM_IMPORT | NOS_SYM_EXPORT)) == NOS_SYM_IMPORT && !r->toffset) {
            *symbol = ext - 1;
            return true;
        }
    } else {
        for (i = 0; i < b->syms.count; i++) {
            const struct sym *s = &b->syms.at[i];

            if (s->path_base && s->segment == r->tsegment && s->offset == r->toffset) {
                *symbol = i;
                return true;
            }
        }
    }
    error_at(r->where, "wrt ..word の相手は、インポートか nos_path の基の関数である（docs/nos.md の 5.6）");
    return false;
}

/* 書き換えの項の相手を決め、相手の塊に参照の印を付ける。決まらなければ誤り */
static void resolve_relocs(struct build *b)
{
    struct section *s = NULL;
    struct chunk *c;
    size_t i;

    for (c = next_chunk(b, &s, NULL); c; c = next_chunk(b, &s, c)) {
        for (i = 0; i < c->relocs.count; i++) {
            struct reloc *r = &c->relocs.at[i];
            uint64_t ext;

            if (r->kind == NOS_RELOC_THREAD_INDEX_RELATIVE32)
                continue;
            if (r->word) {
                word_target(b, r, &r->symbol);
                continue;
            }
            ext = r->tsegment == NO_SEG ? 0 : raa_read(b->extern_by_seg, r->tsegment >> 1);
            if (ext) {
                r->symbol = ext - 1;
            } else if ((r->target = chunk_of(r->tsegment))) {
                r->target->referenced = true;
            } else {
                error_at(r->where, "書き換えの項の相手が、塊の中の位置でも外部の名前でもない");
            }
        }
    }
}

/* ファイルに入れる塊を決め、添字を付ける：中身か名前を持つ塊、参照される塊、作った塊 */
static void choose_chunks(struct build *b)
{
    struct section *s = NULL;
    struct chunk *c;

    for (c = next_chunk(b, &s, NULL); c; c = next_chunk(b, &s, c)) {
        if (chunk_bytes(c) || c->defines || c->referenced || c->cfi) {
            c->index = b->chunks.count;
            *vec_push(&b->chunks) = c;
        }
    }
}

/* 参照の相手：塊の先頭にある最初の global の名前。無ければ塊の先頭を指す名前 .nos.chunk.N（5.6） */
static void choose_anchors(struct build *b)
{
    size_t i;

    for (i = 0; i < b->syms.count; i++) {
        struct sym *s = &b->syms.at[i];

        if (s->chunk && s->scope == NOS_SCOPE_IMAGE && s->offset == s->chunk->start && s->chunk->anchor == NOS_NO_INDEX) {
            s->chunk->anchor = i;
            s->chunk->anchor_pos = sym_position(s);
        }
    }
    for (i = 0; i < b->chunks.count; i++) {
        struct chunk *c = b->chunks.at[i];
        struct sym *s;

        if (c->cfi && c->anchor == NOS_NO_INDEX)
            error_at(c->cfi_where, "nos_cfi_entry は、塊を始める global のラベルの直後に書く（docs/nos.md の 5.6）");
        if (c->anchor != NOS_NO_INDEX || !c->referenced)
            continue;
        s = vec_push(&b->syms);
        memset(s, 0, sizeof *s);
        s->owned = nasm_asprintf(".nos.chunk.%zu", i);
        s->name = s->owned;
        s->chunk = c;
        s->offset = c->start;
        s->scope = NOS_SCOPE_LOCAL;
        s->flags = NOS_SYM_DEFINED | ((chunk_rule(c)->flags & NOS_CHUNK_RULE_THREAD) ? NOS_SYM_THREAD : 0);
        c->anchor = b->syms.count - 1;
        c->anchor_pos = 0;
    }
}

static int compare_relocs(const void *a, const void *b)
{
    const struct reloc *x = a, *y = b;

    return (x->place > y->place) - (x->place < y->place);
}

/* 塊 c の書き換えの項を、ファイルの項にする */
static void emit_relocs(struct build *b, struct chunk *c, void *out_vec)
{
    VEC_OF(struct nos_relocation) *out = out_vec;
    size_t i;

    qsort(c->relocs.at, c->relocs.count, sizeof *c->relocs.at, compare_relocs);
    for (i = 0; i < c->relocs.count; i++) {
        const struct reloc *r = &c->relocs.at[i];
        uint64_t symbol = r->symbol;
        int64_t addend = r->extra;
        struct nos_relocation *e;

        if (r->target) {
            symbol = r->target->anchor;
            addend += r->toffset - r->target->start + (int64_t)r->target->bias - (int64_t)r->target->anchor_pos;
        } else if (!r->word) {
            addend += r->toffset;
        }
        if (symbol == NOS_NO_INDEX && !(nos_rule_reloc(r->kind)->flags & NOS_RELOC_RULE_NO_SYMBOL))
            continue;           /* 相手が決まらなかった（resolve_relocs が誤りを出した） */
        if (reloc_wants_thread(r->kind) && !(b->syms.at[symbol].flags & NOS_SYM_THREAD)) {
            error_at(r->where, "wrt ..thread と ..thread_direct の相手は、スレッドごとのデータの名前である");
            continue;
        }
        e = vec_push(out);
        e->offset = r->place - c->start + c->bias;
        e->symbol = symbol;
        e->kind = r->kind;
        e->addend = (uint64_t)addend;
    }
}

/* ---- 後始末：ファイル ---- */

struct table_out {
    uint64_t kind;
    const void *at;
    uint64_t bytes, entry_bytes;
};

static void nos_cleanup(void)
{
    struct build b;
    VEC_OF(struct nos_chunk) chunks = { NULL, 0, 0 };
    VEC_OF(struct nos_symbol) symbols = { NULL, 0, 0 };
    VEC_OF(struct nos_relocation) relocations = { NULL, 0, 0 };
    VEC_OF(struct nos_obj_import) imports = { NULL, 0, 0 };
    VEC_OF(struct nos_obj_path) paths = { NULL, 0, 0 };
    struct nos_architecture architecture;
    struct bytes file = { NULL, 0, 0 };
    struct table_out tables[8];
    struct nos_head head;
    struct nos_fault fault;
    struct nos_file read;
    size_t table_count = 0, i, k;
    uint64_t position;

    memset(&b, 0, sizeof b);
    b.features.strings = &b.strings;

    place_chunks();
    label_each(collect_label, &b);
    apply_marks(&b);
    make_unwind_chunks(&b);
    resolve_relocs(&b);
    choose_chunks(&b);
    choose_anchors(&b);

    memset(&architecture, 0, sizeof architecture);
    architecture.name_bytes = strlen(nosisa_architecture);
    architecture.name = string_add(&b.strings, nosisa_architecture, architecture.name_bytes);
    architecture.flags = branch_targets ? NOS_ARCHITECTURE_BRANCH_TARGETS : 0;

    /* 塊と書き換えの項 */
    for (i = 0; i < b.chunks.count; i++) {
        struct chunk *c = b.chunks.at[i];
        const struct nos_chunk_rule *rule = chunk_rule(c);
        struct nos_chunk *e = vec_push(&chunks);

        memset(e, 0, sizeof *e);
        e->kind = chunk_kind(c);
        e->flags = (c->section ? c->section->flags : 0) | (c->assumed_by ? NOS_CHUNK_ASSUMED : 0);
        e->unit = 0;
        e->align = c->align;
        e->bytes = chunk_bytes(c);
        e->table = c->table;
        e->entry_bytes = c->entry_bytes;
        if (rule->flags & NOS_CHUNK_RULE_NAMED) {
            e->name_bytes = strlen(c->section->attached);
            e->name = string_add(&b.strings, c->section->attached, e->name_bytes);
        }
        if (rule->flags & NOS_CHUNK_RULE_CODE) {
            if (c->assumed_by)
                check_assumed(c);
            feature_range(&b.features, &c->features, &e->feature_first, &e->feature_count);
        }
        if (e->entry_bytes && e->bytes % e->entry_bytes)
            nasm_nonfatal("section `%s' の塊の大きさ %"PRIu64" が、項の大きさ %"PRIu64" の倍数でない",
                          c->section ? c->section->name : c->records_of->section->name, e->bytes, e->entry_bytes);
        e->reloc_first = relocations.count;
        emit_relocs(&b, c, &relocations);
        e->reloc_count = relocations.count - e->reloc_first;
        if (!e->reloc_count)
            e->reloc_first = 0;
    }

    /* 名前、インポート、転送 */
    for (i = 0; i < b.syms.count; i++) {
        const struct sym *s = &b.syms.at[i];
        struct nos_symbol *e = vec_push(&symbols);

        memset(e, 0, sizeof *e);
        e->name_bytes = strlen(s->name);
        e->name = string_add(&b.strings, s->name, e->name_bytes);
        e->scope = s->scope;
        e->flags = s->flags;
        e->chunk = NOS_NO_INDEX;
        e->import_index = NOS_NO_INDEX;
        if (s->chunk) {
            e->chunk = s->chunk->index;
            e->offset = sym_position(s);
            e->size = s->size;
            if (e->offset + e->size > chunks.at[e->chunk].bytes)
                nasm_nonfatal("名前 `%s' の大きさ %"PRIu64" が塊の外へ出る", s->name, s->size);
        }
        if (s->library) {
            const uint64_t flags = s->optional ? NOS_IMPORT_OPTIONAL : 0;
            const uint64_t bytes = strlen(s->library);
            const uint64_t at = string_add(&b.strings, s->library, bytes);

            for (k = 0; k < imports.count; k++)
                if (imports.at[k].library == at && imports.at[k].library_bytes == bytes && imports.at[k].flags == flags)
                    break;
            if (k == imports.count) {
                struct nos_obj_import *m = vec_push(&imports);

                m->library = at;
                m->library_bytes = bytes;
                m->flags = flags;
            }
            e->import_index = k;
        }
    }

    /* 関数の任意の道（照らす順） */
    for (i = 0; i < assumes.count; i++) {
        struct assume *a = &assumes.at[i];
        struct sym *base, *entry;
        uint64_t first, count;

        if (!a->base.name || !(base = sym_by_label(&b, a->base.name)) || !(entry = sym_by_label(&b, a->target.name)))
            continue;
        feature_range(&b.features, &a->features, &first, &count);
        for (k = 0; k < (a->cpus.count ? a->cpus.count : 1); k++) {
            struct nos_obj_path *p = vec_push(&paths);

            memset(p, 0, sizeof *p);
            p->base = base - b.syms.at;
            p->entry = entry - b.syms.at;
            p->feature_first = first;
            p->feature_count = count;
            if (a->cpus.count) {
                p->cpu_bytes = strlen(a->cpus.at[k]);
                p->cpu = string_add(&b.strings, a->cpus.at[k], p->cpu_bytes);
            }
        }
    }

    if (erropt.worst >= ERR_NONFATAL)
        goto done;

    /* 表は種類の昇順（3.1）。空の表は一覧に入れない */
    {
        const struct table_out all[] = {
            { NOS_TABLE_STRINGS, b.strings.bytes.at, b.strings.bytes.count, 0 },
            { NOS_TABLE_NAMES, b.features.names.at, b.features.names.count * sizeof(struct nos_name),
              sizeof(struct nos_name) },
            { NOS_TABLE_ARCHITECTURES, &architecture, sizeof architecture, sizeof architecture },
            { NOS_TABLE_CHUNKS, chunks.at, chunks.count * sizeof(struct nos_chunk), sizeof(struct nos_chunk) },
            { NOS_TABLE_SYMBOLS, symbols.at, symbols.count * sizeof(struct nos_symbol), sizeof(struct nos_symbol) },
            { NOS_TABLE_RELOCATIONS, relocations.at, relocations.count * sizeof(struct nos_relocation),
              sizeof(struct nos_relocation) },
            { NOS_TABLE_OBJECT_IMPORTS, imports.at, imports.count * sizeof(struct nos_obj_import),
              sizeof(struct nos_obj_import) },
            { NOS_TABLE_OBJECT_PATHS, paths.at, paths.count * sizeof(struct nos_obj_path), sizeof(struct nos_obj_path) },
        };

        static_assert(ARRAY_SIZE(all) == ARRAY_SIZE(tables), "tables");
        for (i = 0; i < ARRAY_SIZE(all); i++)
            if (all[i].bytes)
                tables[table_count++] = all[i];
    }

    /* 置き場：頭、表の一覧、表、塊の中身。どれも 8 byte に揃える */
    position = sizeof head + table_count * sizeof(struct nos_table);
    for (i = 0; i < table_count; i++)
        position = align_up(position, sizeof(uint64_t)) + tables[i].bytes;
    for (i = 0; i < b.chunks.count; i++) {
        if (!(chunk_rule(b.chunks.at[i])->flags & NOS_CHUNK_RULE_CONTENT) || !chunks.at[i].bytes)
            continue;
        position = align_up(position, sizeof(uint64_t));
        chunks.at[i].data_offset = position;
        position += chunks.at[i].bytes;
    }

    memset(&head, 0, sizeof head);
    head.magic = NOS_MAGIC_U64;
    head.kind = NOS_KIND_OBJECT;
    head.head_bytes = sizeof head;
    head.tables = sizeof head;
    head.table_count = table_count;
    head.table_bytes = sizeof(struct nos_table);
    bytes_write(&file, 0, &head, sizeof head);
    bytes_write(&file, sizeof head, NULL, table_count * sizeof(struct nos_table));
    for (i = 0; i < table_count; i++) {
        struct nos_table entry = {
            .kind = tables[i].kind,
            .architecture = NOS_NO_INDEX,
            .offset = align_up(file.count, sizeof(uint64_t)),
            .bytes = tables[i].bytes,
            .entry_bytes = tables[i].entry_bytes,
            .flags = 0,
        };

        bytes_write(&file, entry.offset, tables[i].at, tables[i].bytes);
        memcpy(file.at + head.tables + i * sizeof entry, &entry, sizeof entry);
    }
    for (i = 0; i < b.chunks.count; i++) {
        const struct chunk *c = b.chunks.at[i];
        const struct nos_chunk *e = &chunks.at[i];

        if (!e->data_offset)
            continue;
        bytes_write(&file, e->data_offset, NULL, e->bytes);
        if (c->cfi) {
            uint8_t id[sizeof(uint64_t)];

            memset(file.at + e->data_offset, nosisa_trap, c->bias - sizeof id);
            for (k = 0; k < sizeof id; k++)
                id[k] = (uint8_t)(c->cfi_id >> (8 * k));
            memcpy(file.at + e->data_offset + c->bias - sizeof id, id, sizeof id);
        }
        memcpy(file.at + e->data_offset + c->bias, c->data.at, c->data.count);
    }
    if (file.count != position)
        panic();

    /* 9 章の読み手に通す。file の記憶は nasm_realloc の物で、8 byte に揃っている */
    fault = nos_read(file.at, file.count, &read);
    if (fault.status != NOS_OK)
        nasm_fatal("書いた .NOBJ が common/nos_read.h の読み手を通らない：%s（表 %"PRIu64"、項 %"PRId64"）",
                   nos_status_text(fault.status), fault.table,
                   fault.entry == NOS_NO_INDEX ? (int64_t)-1 : (int64_t)fault.entry);
    nasm_write(file.at, file.count, ofile);

done:
    vec_free(&file);
    vec_free(&chunks);
    vec_free(&symbols);
    vec_free(&relocations);
    vec_free(&imports);
    vec_free(&paths);
    for (i = 0; i < b.syms.count; i++) {
        nasm_free(b.syms.at[i].owned);
        nasm_free(b.syms.at[i].library);
    }
    vec_free(&b.syms);
    vec_free(&b.chunks);
    while (b.made) {
        struct chunk *next = b.made->next;

        chunk_free(b.made);
        b.made = next;
    }
    vec_free(&b.features.names);
    hash_free_all(&b.features.index, true);
    hash_free_all(&b.strings.index, true);
    vec_free(&b.strings.bytes);
    hash_free_all(&b.by_label, true);
    raa_free(b.extern_by_seg);
    nos_reset();
    while (sections) {
        struct section *next = sections->next;

        nasm_free(sections->name);
        nasm_free(sections->attached);
        nasm_free(sections);
        sections = next;
    }
    sections_tail = &sections;
    hash_free(&section_index);
}

const struct ofmt of_nos = {
    "Nocturne のオブジェクト（.NOBJ、docs/nos.md の 5 章）",
    "nos",
    ".NOBJ",
    64,
    null_debug_arr,
    &null_debug_form,
    &nos_stdmac,
    nos_init,
    nos_reset,
    nos_output,
    nos_section,
    nos_herelabel,
    nos_sectalign,
    nos_segbase,
    nos_directive,
    nos_cleanup,
    NULL
};
