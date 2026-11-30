/* SPDX-FileCopyrightText: Nocturne contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef NOCTURNE_NOS_H
#define NOCTURNE_NOS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- .NOS 実行ファイル・オブジェクト形式（docs/nos.md） ----
 * 欄はすべて 64 bit（uint64_t）。文字列は UTF-8 で（offset, bytes）で指す。
 * 形式バージョン番号・版の番号・最低の版・世代・プロバイダー・契約・アーカイブ・
 * 複数 CPU の束・優先度付き構築子・__dso_handle 相当の HEADER64・Itanium LSDA 鎖は持たない。
 */

#define NOS_MAGIC_BYTES 0x89, 'N', 'O', 'S', 0x0D, 0x0A, 0x00, 0x0A
#define NOS_MAGIC_U64   0x0A000A0D534F4E89ull
#define NOS_PAGE_BYTES  4096ull
#define NOS_NO_INDEX    0xFFFFFFFFFFFFFFFFull

/* FNV-1a 64 bit（EXPORT_INDEX 引き当て専用。守りには使わない） */
#define NOS_FNV1A_OFFSET 0xCBF29CE484222325ull
#define NOS_FNV1A_PRIME  0x00000100000001B3ull

static inline uint64_t nos_hash_bytes(const void *data, uint64_t bytes) {
    const unsigned char *s = (const unsigned char *)data;
    uint64_t h = NOS_FNV1A_OFFSET;
    for (uint64_t i = 0; i < bytes; i++) {
        h ^= (uint64_t)s[i];
        h *= NOS_FNV1A_PRIME;
    }
    return h;
}

static inline uint64_t nos_hash_name(const char *s, uint64_t bytes) {
    return nos_hash_bytes(s, bytes);
}

/* ---- ファイルの種類（docs/nos.md §2） ---- */
enum nos_kind {
    NOS_KIND_PROGRAM = 1, /* .NOS */
    NOS_KIND_LIBRARY = 2, /* .NLIB */
    NOS_KIND_DRIVER  = 3, /* .NDRV */
    NOS_KIND_KERNEL  = 4, /* .NKRN */
    NOS_KIND_OBJECT  = 5, /* .NOBJ */
    NOS_KIND_DEBUG   = 6, /* .NDBG */
};

/* ---- CPU（docs/nos.md §3.1） ---- */
enum nos_machine {
    NOS_MACHINE_X86_64 = 1,
};

/* x86-64 下限（x86-64-v4 + CET_SS）の上に足す機能番号（番号は増やすだけで意味を変えない） */
enum nos_x86_64_feature {
    NOS_X86_64_SSE4A = 1,
    NOS_X86_64_XSAVEOPT = 2,
    NOS_X86_64_XSAVEC = 3,
    NOS_X86_64_PCLMULQDQ = 4,
    NOS_X86_64_AES = 5,
    NOS_X86_64_VAES = 6,
    NOS_X86_64_VPCLMULQDQ = 7,
    NOS_X86_64_GFNI = 8,
    NOS_X86_64_SHA = 9,
    NOS_X86_64_SHA512 = 10,
    NOS_X86_64_SM3 = 11,
    NOS_X86_64_SM4 = 12,
    NOS_X86_64_ADX = 13,
    NOS_X86_64_RDRAND = 14,
    NOS_X86_64_RDSEED = 15,
    NOS_X86_64_PREFETCHW = 16,
    NOS_X86_64_PKU = 17,
    NOS_X86_64_CLWB = 18,
    NOS_X86_64_RDPID = 19,
    NOS_X86_64_RDPRU = 20,
    NOS_X86_64_MWAITX = 21,
    NOS_X86_64_CLZERO = 22,
    NOS_X86_64_CLDEMOTE = 23,
    NOS_X86_64_WAITPKG = 24,
    NOS_X86_64_MOVDIRI = 25,
    NOS_X86_64_MOVDIR64B = 26,
    NOS_X86_64_SERIALIZE = 27,
    NOS_X86_64_CMPCCXADD = 28,
    NOS_X86_64_RAO_INT = 29,
    NOS_X86_64_PREFETCHI = 30,
    NOS_X86_64_MOVRS = 31,
    NOS_X86_64_AVX512_VBMI = 32,
    NOS_X86_64_AVX512_VBMI2 = 33,
    NOS_X86_64_AVX512_IFMA = 34,
    NOS_X86_64_AVX512_VNNI = 35,
    NOS_X86_64_AVX512_BITALG = 36,
    NOS_X86_64_AVX512_VPOPCNTDQ = 37,
    NOS_X86_64_AVX512_BF16 = 38,
    NOS_X86_64_AVX512_FP16 = 39,
    NOS_X86_64_AVX512_VP2INTERSECT = 40,
    NOS_X86_64_AVX_VNNI = 41,
    NOS_X86_64_AVX_IFMA = 42,
    NOS_X86_64_AVX_VNNI_INT8 = 43,
    NOS_X86_64_AVX_VNNI_INT16 = 44,
    NOS_X86_64_AVX_NE_CONVERT = 45,
    NOS_X86_64_AMX_TILE = 46,
    NOS_X86_64_AMX_INT8 = 47,
    NOS_X86_64_AMX_BF16 = 48,
    NOS_X86_64_AMX_FP16 = 49,
    NOS_X86_64_AMX_COMPLEX = 50,
    NOS_X86_64_AMX_FP8 = 51,
    NOS_X86_64_AMX_MOVRS = 52,
    NOS_X86_64_AMX_AVX512 = 53,
    NOS_X86_64_AVX10_1 = 54,
    NOS_X86_64_AVX10_2 = 55,
    NOS_X86_64_APX_F = 56,
    NOS_X86_64_APX_NCI_NDD_NF = 57,
};
#define NOS_X86_64_FEATURE_COUNT 58ull

/* ================================================================
 * イメージ（.NOS / .NLIB / .NDRV / .NKRN）（docs/nos.md §3）
 * ================================================================ */

struct nos_image_head {
    uint64_t magic;         /* NOS_MAGIC_U64 */
    uint64_t kind;          /* NOS_KIND_PROGRAM..NOS_KIND_KERNEL */
    uint64_t machine;       /* NOS_MACHINE_X86_64 */
    uint64_t head_bytes;    /* sizeof(struct nos_image_head) = 136 */
    uint64_t features;      /* uint64_t[feature_count] のファイル位置 */
    uint64_t feature_count;
    uint64_t image_bytes;   /* マップする大きさ（ファイルの [0..image_bytes) をそのままマップ） */
    uint64_t page_bytes;    /* ページの揃え（4096） */
    uint64_t entry;         /* プログラム・ドライバー・カーネルの入口（ライブラリーは 0） */
    uint64_t name;          /* STRINGS 内の位置 */
    uint64_t name_bytes;
    uint64_t regions;       /* struct nos_region[region_count] のファイル位置 */
    uint64_t region_count;
    uint64_t region_bytes;  /* sizeof(struct nos_region) = 24 */
    uint64_t tables;        /* struct nos_table[table_count] のファイル位置 */
    uint64_t table_count;
    uint64_t table_bytes;   /* sizeof(struct nos_table) = 40 */
};

/* 領域の種類（docs/nos.md §3.2） */
enum nos_region_kind {
    NOS_REGION_CODE       = 1, /* 読み・実行 */
    NOS_REGION_CONSTANT   = 2, /* 読み（番地無し） */
    NOS_REGION_BOUND      = 3, /* 読み（読み込み時だけカーネルが番地・インポートを書く） */
    NOS_REGION_DATA       = 4, /* 読み・書き（番地無し） */
    NOS_REGION_DATA_BOUND = 5, /* 読み・書き（番地・インポートを含む） */
    NOS_REGION_ZERO       = 6, /* 読み・書き（0 埋め。ファイルに中身無し。image_bytes 以降） */
};

struct nos_region {
    uint64_t kind;   /* NOS_REGION_* */
    uint64_t offset; /* イメージ先頭からの位置（ZERO 以外はファイル位置と同じ） */
    uint64_t bytes;
};

/* 表の一覧（docs/nos.md §3.1） */
#define NOS_TABLE_REQUIRED (1ull << 0) /* 知らない表なら拒む */
#define NOS_TABLE_UNMAPPED (1ull << 1) /* マップしない（ファイル上は image_bytes 以降） */

enum nos_table_kind {
    NOS_TABLE_STRINGS      = 1,  /* UTF-8 文字列列 */
    NOS_TABLE_SHAPES       = 2,  /* 8 byte 整列の uint64_t 呼び出し形状印プール */
    NOS_TABLE_ADDRESS_MAP  = 3,  /* BOUND / DATA_BOUND の 8 byte 語ごとの 1 bit ビットマップ */
    NOS_TABLE_ADDRESS_LIST = 4,  /* 8 byte 未整列の番地（詰めた構造体）の位置 uint64_t[] */
    NOS_TABLE_LIBRARIES    = 5,  /* struct nos_library[] */
    NOS_TABLE_IMPORTS      = 6,  /* struct nos_import[] */
    NOS_TABLE_EXPORTS      = 7,  /* struct nos_export[]（(name, shape) byte 昇順） */
    NOS_TABLE_EXPORT_INDEX = 8,  /* struct nos_export_index[]（(name_hash, shape_hash) 昇順） */
    NOS_TABLE_FORWARDS     = 9,  /* struct nos_forward[] */
    NOS_TABLE_THREAD       = 10, /* struct nos_thread（1 項） */
    NOS_TABLE_CONSTRUCTORS = 11, /* uint64_t[]（関数位置） */
    NOS_TABLE_UNWIND       = 12, /* struct nos_unwind[]（start 昇順、32 byte） */
    NOS_TABLE_UNWIND_DESCS = 13, /* struct nos_unwind_frame[]（重複排除済みフレーム記述、56 byte） */
    NOS_TABLE_ATTACHED     = 14, /* struct nos_attached[]（UNMAPPED） */
    NOS_TABLE_DEBUG_ID     = 15, /* struct nos_debug_id（UNMAPPED） */
    NOS_TABLE_PROVENANCE   = 16, /* struct nos_provenance（UNMAPPED） */
    NOS_TABLE_DRIVER       = 17, /* struct nos_driver（REQUIRED） */
    NOS_TABLE_DRIVER_RULES = 18, /* ドライバーの結び付け規則（REQUIRED） */
    NOS_TABLE_KERNEL       = 19, /* struct nos_kernel[]（REQUIRED） */
};
#define NOS_TABLE_KIND_MAX 20ull

struct nos_table {
    uint64_t kind;        /* NOS_TABLE_* */
    uint64_t offset;      /* ファイル先頭からの位置 */
    uint64_t bytes;       /* 表全体の byte 数 */
    uint64_t entry_bytes; /* 1 項の byte 数（可変・バイト列なら 0） */
    uint64_t flags;       /* NOS_TABLE_REQUIRED | NOS_TABLE_UNMAPPED */
};

/* ADDRESS_MAP の先頭：uint64_t entry_count、続けて struct nos_address_map[entry_count]、
 * 続けて各ビットマップ（bits_offset は ADDRESS_MAP 先頭からの byte オフセット）。 */
struct nos_address_map {
    uint64_t region_offset; /* BOUND または DATA_BOUND の先頭オフセット */
    uint64_t word_count;    /* 対象 8 byte 語の数 */
    uint64_t bits_offset;   /* ADDRESS_MAP 先頭からのビットマップ開始位置 */
    uint64_t bits_bytes;    /* ceil(word_count / 8) 切り上げ */
};

/* 呼び出しの形の印（docs/nos.md §3.5、docs/nocturne-native-abi.md §0）
 * SHAPES（8 byte 整列）内のリトルエンディアン uint64_t 語の並び（shape_bytes は 8 の倍数）。
 * ポインター先の型は含まない。
 * 関数: [ NOS_SHAPE_FN, flags, ret_val..., param_count, param_val... ]
 * データ: [ NOS_SHAPE_DATA ]（1 語のみ。大きさ・揃えは持たない）
 * shape_bytes == 0 は形の無い印（アセンブリーの宣言など）。
 */
enum nos_shape_kind {
    NOS_SHAPE_FN   = 1ull,
    NOS_SHAPE_DATA = 2ull,
};

#define NOS_SHAPE_FN_VARIADIC (1ull << 0)
#define NOS_SHAPE_FN_UEFI     (1ull << 1)

enum nos_shape_val {
    NOS_SHAPE_VAL_VOID         = 0ull,
    NOS_SHAPE_VAL_BOOL         = 1ull,
    NOS_SHAPE_VAL_S8           = 2ull,
    NOS_SHAPE_VAL_U8           = 3ull,
    NOS_SHAPE_VAL_S16          = 4ull,
    NOS_SHAPE_VAL_U16          = 5ull,
    NOS_SHAPE_VAL_S32          = 6ull,
    NOS_SHAPE_VAL_U32          = 7ull,
    NOS_SHAPE_VAL_I64          = 8ull,
    NOS_SHAPE_VAL_PTR          = 9ull,
    NOS_SHAPE_VAL_I128         = 10ull,
    NOS_SHAPE_VAL_F16          = 11ull,
    NOS_SHAPE_VAL_BF16         = 12ull,
    NOS_SHAPE_VAL_F32          = 13ull,
    NOS_SHAPE_VAL_F64          = 14ull,
    NOS_SHAPE_VAL_F128         = 15ull,
    NOS_SHAPE_VAL_VEC          = 16ull, /* + uint64_t bytes */
    NOS_SHAPE_VAL_AGG_VEC      = 17ull, /* + uint64_t bytes, uint64_t align (§0 規則 1) */
    NOS_SHAPE_VAL_AGG_INT      = 18ull, /* + uint64_t bytes, uint64_t align (§0 規則 2) */
    NOS_SHAPE_VAL_AGG_INDIRECT = 19ull, /* + uint64_t bytes, uint64_t align (§0 規則 3) */
};

/* インポート（docs/nos.md §3.4） */
#define NOS_IMPORT_OPTIONAL (1ull << 0)

struct nos_library {
    uint64_t name;         /* STRINGS 内オフセット */
    uint64_t name_bytes;
    uint64_t import_first; /* IMPORTS 内の開始添字 */
    uint64_t import_count;
};

struct nos_import {
    uint64_t name;          /* STRINGS 内オフセット */
    uint64_t name_bytes;
    uint64_t shape;         /* SHAPES 内オフセット（8 byte 整列。0 = 形の無い印） */
    uint64_t shape_bytes;
    uint64_t target_offset; /* BOUND または DATA_BOUND 内の 8 byte 語の位置 */
    uint64_t addend;        /* 符号付き 64 bit 加数（2 の補数） */
    uint64_t flags;         /* NOS_IMPORT_OPTIONAL */
};

/* エクスポート（docs/nos.md §3.5） */
struct nos_export {
    uint64_t name;        /* STRINGS 内オフセット */
    uint64_t name_bytes;
    uint64_t shape;       /* SHAPES 内オフセット（8 byte 整列。0 = 形の無い印） */
    uint64_t shape_bytes;
    uint64_t offset;      /* イメージ先頭からの位置 */
};

struct nos_export_index {
    uint64_t name_hash;    /* 名前の FNV-1a 64 bit（索引専用） */
    uint64_t shape_hash;   /* 形状印の FNV-1a 64 bit（shape_bytes == 0 なら 0） */
    uint64_t export_index; /* EXPORTS の添字 */
};

struct nos_forward {
    uint64_t name;          /* STRINGS 内オフセット */
    uint64_t name_bytes;
    uint64_t shape;         /* SHAPES 内オフセット（8 byte 整列。0 = 形の無い印） */
    uint64_t shape_bytes;
    uint64_t library;       /* 転送先ライブラリー名（STRINGS） */
    uint64_t library_bytes;
    uint64_t target;        /* 転送先での名前（STRINGS） */
    uint64_t target_bytes;
};

/* スレッドごとのデータ（docs/nos.md §3.6） */
struct nos_thread {
    uint64_t template_offset; /* 初期値テンプレートのイメージ内位置（file_bytes == 0 なら 0） */
    uint64_t file_bytes;      /* 初期値の大きさ */
    uint64_t total_bytes;     /* 全体の大きさ（file_bytes 以上） */
    uint64_t align;           /* 2 のべき乗（1 以上） */
    uint64_t index_offset;    /* BOUND 内の 8 byte 語 thread_index の位置（無ければ NOS_NO_INDEX） */
};

/* 巻き戻し（docs/nos.md §3.8、docs/nocturne-native-abi.md §0）
 * 平坦 64 bit 表のみ。バイトコード・Itanium action 連結リスト・型ごとの BOUND スロットを持たない。
 */
#define NOS_UNWIND_FRAME_RBP    0x1ull
#define NOS_UNWIND_FRAME_OFFSET 0xFFFFFFFFFFFFFFF8ull
#define NOS_UNWIND_SAVED        6u

/* 重複排除されるフレーム復元記述（NOS_TABLE_UNWIND_DESCS、56 byte） */
struct nos_unwind_frame {
    uint64_t frame;                   /* bit 0: 0=rsp / 1=rbp、bit 63..3: 8 の倍数オフセット */
    uint64_t saved[NOS_UNWIND_SAVED]; /* rbx, rbp, r12, r13, r14, r15。0=未保存、n=[F - 8n] */
};

/* イメージ内の巻き戻し範囲記録（NOS_TABLE_UNWIND、32 byte、start 昇順） */
struct nos_unwind {
    uint64_t start;      /* コード範囲の先頭（イメージ先頭からの byte 数） */
    uint64_t length;     /* コード範囲の長さ（byte） */
    uint64_t frame_desc; /* NOS_TABLE_UNWIND_DESCS の添字 */
    uint64_t scope;      /* CONSTANT 内の struct nos_unwind_scope の位置。0 は片付けも捕捉も無し */
};

/* .NOBJ の NOS_CHUNK_UNWIND が持つ自己完結レコード（80 byte）。
 * リンカーが (frame, saved[6]) を重複排除して NOS_TABLE_UNWIND + NOS_TABLE_UNWIND_DESCS に分ける。 */
struct nos_obj_unwind {
    uint64_t start;
    uint64_t length;
    uint64_t frame;
    uint64_t saved[NOS_UNWIND_SAVED];
    uint64_t scope;
};

/* 関数スコープの例外捕捉・片付け表（CONSTANT 領域、40 byte） */
struct nos_unwind_scope {
    uint64_t matcher;      /* イメージ全体で 1 語の BOUND 型照合関数スロットの位置（型捕捉無ければ 0） */
    uint64_t sites;        /* struct nos_unwind_site[site_count] のイメージ内位置（start 昇順） */
    uint64_t site_count;
    uint64_t clauses;      /* struct nos_unwind_clause[clause_count] のイメージ内位置 */
    uint64_t clause_count;
};

/* 呼び出し位置範囲から着地と連続スライス節へ（CONSTANT 領域、40 byte） */
struct nos_unwind_site {
    uint64_t start;        /* 呼び出し命令範囲の先頭（イメージ先頭から） */
    uint64_t length;       /* 範囲の長さ（byte） */
    uint64_t landing;      /* 着地先コードのイメージ内位置。0 は着地無し（巻き戻し続行） */
    uint64_t clause_first; /* clauses[] の開始添字 */
    uint64_t clause_count; /* 順に照合する節の数（landing != 0 かつ 0 なら片付けのみ） */
};

enum nos_unwind_clause_kind {
    NOS_UNWIND_CLAUSE_CLEANUP   = 0ull, /* selector = 0, type_offset = 0 */
    NOS_UNWIND_CLAUSE_CATCH_ALL = 1ull, /* どの例外も捕捉。type_offset = 0 */
    NOS_UNWIND_CLAUSE_CATCH     = 2ull, /* type_offset は CONSTANT 内の struct n_cxx_type の位置 */
};

/* 個別節（CONSTANT 領域、24 byte。連結リスト無し、BOUND 参照無し） */
struct nos_unwind_clause {
    uint64_t kind;        /* enum nos_unwind_clause_kind */
    uint64_t selector;    /* 着地時に rdx へ渡す番号（片付けは 0） */
    uint64_t type_offset; /* NOS_UNWIND_CLAUSE_CATCH: イメージ内 CONSTANT 型記述子位置、他は 0 */
};

/* 添付・デバッグ・出どころ（docs/nos.md §3.9） */
struct nos_attached {
    uint64_t name;       /* STRINGS 内オフセット */
    uint64_t name_bytes;
    uint64_t offset;     /* ファイル先頭からの位置（UNMAPPED 領域） */
    uint64_t bytes;
};

struct nos_debug_id {
    uint64_t id[4];
};

struct nos_provenance {
    uint64_t hash_kind;
    uint64_t hash_offset;
    uint64_t hash_bytes;
    uint64_t sig_kind;
    uint64_t sig_offset;
    uint64_t sig_bytes;
};

/* ドライバーとカーネルの表（docs/nos.md §3.10） */
#define NOS_DRIVER_BOOT (1ull << 0)

struct nos_driver {
    uint64_t name;       /* STRINGS 内オフセット */
    uint64_t name_bytes;
    uint64_t flags;      /* NOS_DRIVER_* */
};

struct nos_kernel {
    uint64_t levels;     /* ページテーブル段数（4 または 5） */
    uint64_t image_min;
    uint64_t image_max;
    uint64_t direct_min;
    uint64_t direct_max;
    uint64_t boot_flags;
};

/* ================================================================
 * オブジェクト（.NOBJ）（docs/nos.md §5）
 * ================================================================ */

struct nos_object_head {
    uint64_t magic;            /* NOS_MAGIC_U64 */
    uint64_t kind;             /* NOS_KIND_OBJECT */
    uint64_t machine;          /* NOS_MACHINE_X86_64 */
    uint64_t head_bytes;       /* sizeof(struct nos_object_head) = 184 */
    uint64_t features;         /* uint64_t[feature_count] のファイル位置 */
    uint64_t feature_count;
    uint64_t unit_count;       /* 翻訳単位の数（1 以上） */
    uint64_t strings;          /* UTF-8 文字列プールのファイル位置 */
    uint64_t strings_bytes;
    uint64_t shapes;           /* 8 byte 整列 uint64_t 形状印プールのファイル位置 */
    uint64_t shapes_bytes;
    uint64_t chunks;           /* struct nos_chunk[chunk_count] のファイル位置 */
    uint64_t chunk_count;
    uint64_t chunk_bytes;      /* sizeof(struct nos_chunk) = 80 */
    uint64_t symbols;          /* struct nos_symbol[symbol_count] のファイル位置 */
    uint64_t symbol_count;
    uint64_t symbol_bytes;     /* sizeof(struct nos_symbol) = 80 */
    uint64_t relocations;      /* struct nos_relocation[relocation_count] のファイル位置 */
    uint64_t relocation_count;
    uint64_t relocation_bytes; /* sizeof(struct nos_relocation) = 32 */
    uint64_t imports;          /* struct nos_obj_import[import_count] のファイル位置 */
    uint64_t import_count;
    uint64_t import_bytes;     /* sizeof(struct nos_obj_import) = 24 */
};

/* 塊の種類（docs/nos.md §5.1） */
enum nos_chunk_kind {
    NOS_CHUNK_CODE         = 1,
    NOS_CHUNK_CONSTANT     = 2,
    NOS_CHUNK_DATA         = 3,
    NOS_CHUNK_ZERO         = 4,
    NOS_CHUNK_THREAD_DATA  = 5,
    NOS_CHUNK_THREAD_ZERO  = 6,
    NOS_CHUNK_CONSTRUCTORS = 7,
    NOS_CHUNK_UNWIND       = 8,
    NOS_CHUNK_ATTACHED     = 9,
};

#define NOS_CHUNK_KEEP         (1ull << 0) /* 翻訳単位が残る時に必ず残す（docs/nos.md §5.1, §5.5） */
#define NOS_CHUNK_DRIVER       (1ull << 1) /* ドライバー宣言（NOS_TABLE_DRIVER） */
#define NOS_CHUNK_DRIVER_RULES (1ull << 2) /* ドライバー規則（NOS_TABLE_DRIVER_RULES） */
#define NOS_CHUNK_KERNEL       (1ull << 3) /* カーネル表（NOS_TABLE_KERNEL） */
#define NOS_CHUNK_FORWARDS     (1ull << 4) /* 転送エクスポート宣言（NOS_TABLE_FORWARDS） */

struct nos_chunk {
    uint64_t kind;        /* NOS_CHUNK_* */
    uint64_t flags;       /* NOS_CHUNK_KEEP ほか */
    uint64_t unit;        /* 翻訳単位番号（0..unit_count-1） */
    uint64_t align;       /* 2 のべき乗（1 以上） */
    uint64_t data_offset; /* ファイル先頭からのデータ位置（ZERO / THREAD_ZERO は 0） */
    uint64_t bytes;       /* 論理サイズ */
    uint64_t reloc_first; /* relocations[] 内の開始添字 */
    uint64_t reloc_count;
    uint64_t name;        /* ATTACHED 用の名前（STRINGS 内オフセット。ほかは 0） */
    uint64_t name_bytes;
};

/* 名前の範囲と旗（docs/nos.md §5.2, §5.3） */
enum nos_scope {
    NOS_SCOPE_LOCAL = 0, /* このオブジェクトの中だけ */
    NOS_SCOPE_IMAGE = 1, /* リンクするイメージの中で見える */
};

#define NOS_SYM_DEFINED    (1ull << 0) /* chunk + offset に定義がある */
#define NOS_SYM_REPEATABLE (1ull << 1) /* 複数オブジェクトの定義を 1 つに残す（inline / template） */
#define NOS_SYM_EXPORT     (1ull << 2) /* [[nocturne::export]] */
#define NOS_SYM_IMPORT     (1ull << 3) /* [[nocturne::import("...")]]（import_index が有効） */
#define NOS_SYM_FUNCTION   (1ull << 4) /* 関数 */
#define NOS_SYM_THREAD     (1ull << 5) /* スレッドごとのデータ */

struct nos_symbol {
    uint64_t name;         /* STRINGS 内オフセット */
    uint64_t name_bytes;
    uint64_t shape;        /* SHAPES 内オフセット（8 byte 整列。0 = 形の無い印） */
    uint64_t shape_bytes;
    uint64_t scope;        /* NOS_SCOPE_LOCAL または NOS_SCOPE_IMAGE */
    uint64_t flags;        /* NOS_SYM_* */
    uint64_t chunk;        /* 定義されている塊の添字（未定義なら NOS_NO_INDEX） */
    uint64_t offset;       /* 塊の中のオフセット */
    uint64_t size;         /* 大きさ（表示・道具用。0 可） */
    uint64_t import_index; /* imports[] の添字（NOS_SYM_IMPORT でなければ NOS_NO_INDEX） */
};

struct nos_obj_import {
    uint64_t library;       /* STRINGS 内オフセット */
    uint64_t library_bytes;
    uint64_t flags;         /* NOS_IMPORT_OPTIONAL */
};

/* 書き換えの種類（docs/nos.md §5.4） */
enum nos_reloc_kind {
    NOS_RELOC_ABSOLUTE64              = 1, /* 相手の番地（イメージでは補正対象／インポートならインポート語） */
    NOS_RELOC_RELATIVE32              = 2, /* 相手の番地 - (場所 + 4) */
    NOS_RELOC_IMAGE64                 = 3, /* 相手の番地 - イメージ先頭 */
    NOS_RELOC_THREAD32                = 4, /* 相手のスレッドごとのデータ内正オフセット（32 bit、indexed TLS） */
    NOS_RELOC_THREAD64                = 5, /* 相手のスレッドごとのデータ内正オフセット（64 bit、indexed TLS） */
    NOS_RELOC_IMPORT_RELATIVE32       = 6, /* 相手のインポート語の番地 - (場所 + 4) */
    NOS_RELOC_THREAD_INDEX_RELATIVE32 = 7, /* 自イメージの thread_index 語の番地 - (場所 + 4)（symbol == NOS_NO_INDEX） */
    NOS_RELOC_RELATIVE64              = 8, /* 相手の番地 - 場所（64 bit 符号付き自己相対オフセット） */
    NOS_RELOC_THREAD_DIRECT32         = 9, /* プログラム専用の FSBASE 相対スレッド内正オフセット（32 bit） */
};
#define NOS_RELOC_MAX 9ull

struct nos_relocation {
    uint64_t offset; /* 塊の先頭からの位置 */
    uint64_t symbol; /* symbols[] の添字（THREAD_INDEX_RELATIVE32 は NOS_NO_INDEX） */
    uint64_t kind;   /* NOS_RELOC_* */
    uint64_t addend; /* 符号付き 64 bit 加数（2 の補数） */
};

/* ---- 構造体の大きさの検証 ---- */
#if defined(__cplusplus) || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L)
static_assert(sizeof(struct nos_image_head) == 136, "nos_image_head");
static_assert(sizeof(struct nos_region) == 24, "nos_region");
static_assert(sizeof(struct nos_table) == 40, "nos_table");
static_assert(sizeof(struct nos_address_map) == 32, "nos_address_map");
static_assert(sizeof(struct nos_library) == 32, "nos_library");
static_assert(sizeof(struct nos_import) == 56, "nos_import");
static_assert(sizeof(struct nos_export) == 40, "nos_export");
static_assert(sizeof(struct nos_export_index) == 24, "nos_export_index");
static_assert(sizeof(struct nos_forward) == 64, "nos_forward");
static_assert(sizeof(struct nos_thread) == 40, "nos_thread");
static_assert(sizeof(struct nos_unwind_frame) == 56, "nos_unwind_frame");
static_assert(sizeof(struct nos_unwind) == 32, "nos_unwind");
static_assert(sizeof(struct nos_obj_unwind) == 80, "nos_obj_unwind");
static_assert(sizeof(struct nos_unwind_scope) == 40, "nos_unwind_scope");
static_assert(sizeof(struct nos_unwind_site) == 40, "nos_unwind_site");
static_assert(sizeof(struct nos_unwind_clause) == 24, "nos_unwind_clause");
static_assert(sizeof(struct nos_attached) == 32, "nos_attached");
static_assert(sizeof(struct nos_debug_id) == 32, "nos_debug_id");
static_assert(sizeof(struct nos_provenance) == 48, "nos_provenance");
static_assert(sizeof(struct nos_driver) == 24, "nos_driver");
static_assert(sizeof(struct nos_kernel) == 48, "nos_kernel");
static_assert(sizeof(struct nos_object_head) == 184, "nos_object_head");
static_assert(sizeof(struct nos_chunk) == 80, "nos_chunk");
static_assert(sizeof(struct nos_symbol) == 80, "nos_symbol");
static_assert(sizeof(struct nos_obj_import) == 24, "nos_obj_import");
static_assert(sizeof(struct nos_relocation) == 32, "nos_relocation");
#endif

#ifdef __cplusplus
}
#endif

#endif /* NOCTURNE_NOS_H */
