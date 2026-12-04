/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/*
 * x86-64 の命令の知識（docs/nos.md の 5.6）。
 *
 * 機能の名前は、作り手の公式の文書が CPUID の欄に付けた名前を小文字にした物である（docs/nocturne-native-abi.md の §0）：
 * SDM 第 1 巻 21 章の Field Name、そこに無い欄は Intel の ISE と APX の仕様、AMD の APM の CPUID の表の名前。命令と欄の対応は、
 * SDM 第 2 巻、ISE、APX の仕様の第 6 章、APM 第 3〜5 巻と付録 D の各命令の CPUID の列から書き、LLVM のフォークの
 * X86InstrFeatureNames.td と同じ命令に同じ名前を付ける。
 *
 * 名前は、テンプレートの旗（x86/insns.dat）の表、旗が欄を表さない命令の表、オペランドのレジスターの級の表、WAIT の前置から
 * 作る。命令を動かすかは CPU が決めるので、仕様書にある命令は全部受け付け、仕様書に無い命令（reject_rules）だけを誤りにする。
 * 旗の表で名前が決まらず、テンプレートの CPU の段が x86-64 の基の段より新しい命令は、要る機能を決められないので誤りにする。
 */

#include "nosisa.h"
#include "iflag.h"
#include "tables.h"
#include "raa.h"
#include "nasmlib.h"

#include "common/nos.h"
#include "common/x86_64/cpu_baseline.h"

const char nosisa_architecture[] = "x86-64";

/* x86-64 の命令は、どの番地からでも始められる（命令の揃えの決まりが無い） */
const uint64_t nosisa_code_align = 1;

/* INT3（SDM 第 2 巻の INT n/INTO/INT3/INT1） */
const uint8_t nosisa_trap = 0xCC;

const char *const nosisa_saved[] = { "rbx", "rbp", "r12", "r13", "r14", "r15" };
const size_t nosisa_saved_count = ARRAY_SIZE(nosisa_saved);

const struct nosisa_base nosisa_bases[] = {
    { "rsp", 0 },
    { "rbp", NOS_UNWIND_FRAME_POINTER },
};
const size_t nosisa_base_count = ARRAY_SIZE(nosisa_bases);

/* 命令の符号化の形 */
enum encoding {
    ENC_LEGACY = 1u << 0,       /* 前置なし、REX、REX2 */
    ENC_VEX    = 1u << 1,
    ENC_XOP    = 1u << 2,
    ENC_EVEX   = 1u << 3,
    ENC_ANY    = ENC_LEGACY | ENC_VEX | ENC_XOP | ENC_EVEX
};

#define NO_FLAG (-1)

/* テンプレートの旗 flag から決まる名前。with の旗を持ち、without の旗を持たない、encodings の形のテンプレートに当てはまる */
struct flag_rule {
    int flag;
    unsigned int encodings;
    int with, without;
    const char *features[2];
};

#define F(flag, ...)        { flag, ENC_ANY, NO_FLAG, NO_FLAG, { __VA_ARGS__ } }
#define FE(flag, enc, ...)  { flag, enc, NO_FLAG, NO_FLAG, { __VA_ARGS__ } }

static const struct flag_rule flag_rules[] = {
    F(IF_FPU, "fpu"),
    F(IF_MMX, "mmx"),
    /* insns.dat は SSE と SSE2 が足した MMX の形に、SSE と SSE2 の旗でなく、その CPU の段の旗を付ける */
    { IF_MMX, ENC_ANY, IF_KATMAI, NO_FLAG, { "sse" } },
    { IF_MMX, ENC_ANY, IF_WILLAMETTE, NO_FLAG, { "sse2" } },
    F(IF_3DNOW, "3dnow"),
    F(IF_SSE, "sse"),
    F(IF_SSE2, "sse2"),
    F(IF_SSE3, "sse3"),
    F(IF_SSSE3, "ssse3"),
    F(IF_SSE41, "sse4_1"),
    F(IF_SSE42, "sse4_2"),
    F(IF_SSE4A, "sse4a"),
    /* insns.dat の SSE5 の旗のテンプレートは、APM 第 4 巻の FMA4（VEX）と XOP の命令である */
    FE(IF_SSE5, ENC_VEX, "fma4"),
    FE(IF_SSE5, ENC_XOP, "xop"),
    /* insns.dat は AMD の SVM の命令にも VMX の旗を付ける */
    { IF_VMX, ENC_ANY, NO_FLAG, IF_AMD, { "vmx" } },
    { IF_VMX, ENC_ANY, IF_AMD, NO_FLAG, { "svm" } },
    F(IF_AVX, "avx"),
    F(IF_AVX2, "avx2"),
    F(IF_FMA, "fma"),
    F(IF_BMI1, "bmi1"),
    F(IF_BMI2, "bmi2"),
    F(IF_TBM, "tbm"),
    F(IF_RTM, "rtm"),
    F(IF_AVX512, "avx512f"),
    F(IF_AVX512F, "avx512f"),
    F(IF_AVX512CD, "avx512cd", "avx512f"),
    F(IF_AVX512ER, "avx512er", "avx512f"),
    F(IF_AVX512PF, "avx512pf", "avx512f"),
    F(IF_AVX512VL, "avx512vl", "avx512f"),
    F(IF_AVX512DQ, "avx512dq", "avx512f"),
    F(IF_AVX512BW, "avx512bw", "avx512f"),
    F(IF_AVX512IFMA, "avx512_ifma", "avx512f"),
    F(IF_AVX512VBMI, "avx512_vbmi", "avx512f"),
    F(IF_AVX512VBMI2, "avx512_vbmi2", "avx512f"),
    F(IF_AVX512VNNI, "avx512_vnni", "avx512f"),
    F(IF_AVX512BITALG, "avx512_bitalg", "avx512f"),
    F(IF_AVX512VPOPCNTDQ, "avx512_vpopcntdq", "avx512f"),
    F(IF_AVX5124FMAPS, "avx512_4fmaps", "avx512f"),
    F(IF_AVX5124VNNIW, "avx512_4vnniw", "avx512f"),
    F(IF_AVX512FP16, "avx512_fp16", "avx512f"),
    F(IF_AVX512BF16, "avx512_bf16", "avx512f"),
    F(IF_AVX512VP2INTERSECT, "avx512_vp2intersect", "avx512f"),
    F(IF_AVX512BMM, "avx512_bmm", "avx512f"),
    F(IF_AVX10_1, "avx10.1"),
    F(IF_AVX10_2, "avx10.2"),
    F(IF_MPX, "mpx"),
    F(IF_SHA, "sha"),
    F(IF_SHA512, "sha512"),
    F(IF_HSM3, "sm3"),
    F(IF_HSM4, "sm4"),
    F(IF_AES, "aesni"),
    F(IF_VAES, "vaes"),
    F(IF_VPCLMULQDQ, "vpclmulqdq"),
    F(IF_GFNI, "gfni"),
    F(IF_F16C, "f16c"),
    F(IF_SGX, "sgx"),
    F(IF_CET, "cet_ss"),
    F(IF_ENQCMD, "enqcmd"),
    F(IF_TSXLDTRK, "tsxldtrk"),
    F(IF_AMXTILE, "amx_tile"),
    F(IF_AMXBF16, "amx_bf16", "amx_tile"),
    F(IF_AMXFP16, "amx_fp16", "amx_tile"),
    F(IF_AMXFP8, "amx_fp8", "amx_tile"),
    F(IF_AMXINT8, "amx_int8", "amx_tile"),
    F(IF_AMXCOMPLEX, "amx_complex", "amx_tile"),
    F(IF_AMXAVX512, "amx_avx512", "amx_tile"),
    F(IF_AMXMOVRS, "amx_movrs", "amx_tile"),
    F(IF_FRED, "fred"),
    F(IF_RAOINT, "rao_int"),
    F(IF_UINTR, "uintr"),
    F(IF_CMPCCXADD, "cmpccxadd"),
    F(IF_PREFETCHI, "prefetchi"),
    F(IF_MSRLIST, "msrlist"),
    F(IF_AVXNECONVERT, "avx_ne_convert"),
    F(IF_AVXVNNI, "avx_vnni"),
    F(IF_AVXVNNIINT8, "avx_vnni_int8"),
    F(IF_AVXVNNIINT16, "avx_vnni_int16"),
    F(IF_AVXIFMA, "avx_ifma"),
    F(IF_HRESET, "hreset"),
    F(IF_SMAP, "smap"),
    F(IF_APX, "apx_f"),
    F(IF_ADX, "adx"),
    F(IF_PKU, "ospke"),
    F(IF_MONITOR, "monitor"),
    F(IF_MONITORX, "monitorx"),
    F(IF_WAITPKG, "waitpkg"),
    F(IF_MSR_IMM, "msr_imm"),
    F(IF_AESKLE, "aeskle"),
    F(IF_AESKLEWIDE_KL, "aes_wide", "aeskle"),
    F(IF_INVPCID, "invpcid"),
    F(IF_PBNDKB, "pbndkb"),
    F(IF_PCONFIG, "pconfig"),
    F(IF_WBNOINVD, "wbnoinvd"),
    F(IF_SERIALIZE, "serialize"),
    F(IF_LKGS, "lkgs"),
    F(IF_WRMSRNS, "wrmsrns"),
    F(IF_CLFLUSHOPT, "clflushopt"),
    F(IF_CLWB, "clwb"),
    F(IF_RDRAND, "rdrand"),
    F(IF_RDSEED, "rdseed"),
    F(IF_RDPID, "rdpid"),
    F(IF_LZCNT, "lzcnt"),
    F(IF_PTWRITE, "ptwrite"),
    F(IF_CLDEMOTE, "cldemote"),
    F(IF_MOVDIRI, "movdiri"),
    F(IF_MOVDIR64B, "movdir64b"),
    F(IF_CLZERO, "clzero"),
    F(IF_MOVBE, "movbe"),
    F(IF_MOVRS, "movrs"),
    F(IF_INVLPGB, "invlpgb"),
    F(IF_RDPRU, "rdpru"),
    F(IF_MCOMMIT, "mcommit"),
    F(IF_RMPQUERY, "rmpquery"),
};

#undef F
#undef FE

/* 仕様書に無い命令の旗。unless の旗を持つテンプレートは除く */
struct reject_rule {
    int flag;
    int unless;
    const char *reason;
};

static const struct reject_rule reject_rules[] = {
    { IF_CYRIX, NO_FLAG, "Cyrix の命令は使えない" },
    { IF_IA64, NO_FLAG, "IA-64 の命令は使えない" },
    { IF_UNDOC, NO_FLAG, "文書に無い命令は使えない" },
    { IF_NEVER, NO_FLAG, "実装されなかった命令は使えない" },
    /* TBM は、APM 第 3 巻に CPUID の欄と共に載っている */
    { IF_OBSOLETE, IF_TBM, "廃止された命令は使えない" },
    /* ISE の改訂 062 と 063 が仕様から外した */
    { IF_AMXTF32, NO_FLAG, "仕様から外された命令（AMX-TF32）は使えない" },
    { IF_AMXTRANSPOSE, NO_FLAG, "仕様から外された命令（AMX-TRANSPOSE）は使えない" },
};

/* テンプレートの CPU の段のうち、x86-64 の基の段より新しい物。この段の命令は、名前が決まらなければ誤り */
static const int named_levels[] = { IF_PRESCOTT, IF_NEHALEM, IF_WESTMERE, IF_SANDYBRIDGE, IF_FUTURE };

/* 命令の名前で決める物 */
enum opcode_action {
    OP_ADD,         /* 旗の表の名前に features を足す */
    OP_REPLACE,     /* 旗の表を使わず features にする（旗による拒否もしない） */
    OP_NONE         /* 名前は要らない（旗の表を使わない） */
};

struct opcode_rule {
    const char *name;           /* nasm_insn_names の名前 */
    bool prefix;                /* name で始まる全部の命令（条件の付く命令の並び） */
    unsigned int encodings;
    int with;                   /* この旗を持つテンプレートだけ */
    enum opcode_action action;
    const char *features[2];
};

#define R(name, action, ...)        { name, false, ENC_ANY, NO_FLAG, action, { __VA_ARGS__ } }
#define RE(name, enc, action, ...)  { name, false, enc, NO_FLAG, action, { __VA_ARGS__ } }
#define RW(name, with, action, ...) { name, false, ENC_ANY, with, action, { __VA_ARGS__ } }

static const struct opcode_rule opcode_rules[] = {
    { "cmov", true, ENC_LEGACY, NO_FLAG, OP_REPLACE, { "cmov" } },
    /* SDM 第 1 巻 21 章の CMOV の欄：FCMOVcc と FCOMI の命令も表す */
    { "fcmov", true, ENC_ANY, NO_FLAG, OP_ADD, { "cmov" } },
    { "fcomi", true, ENC_ANY, NO_FLAG, OP_ADD, { "cmov" } },
    { "fucomi", true, ENC_ANY, NO_FLAG, OP_ADD, { "cmov" } },
    R("fisttp", OP_ADD, "sse3"),
    R("cmpxchg8b", OP_REPLACE, "cmpxchg8b"),
    R("cmpxchg16b", OP_REPLACE, "cmpxchg16b"),
    R("rdtsc", OP_REPLACE, "tsc"),
    R("rdtscp", OP_REPLACE, "rdtscp"),
    R("rdmsr", OP_ADD, "msr"),
    R("wrmsr", OP_ADD, "msr"),
    R("urdmsr", OP_REPLACE, "user_msr"),
    R("uwrmsr", OP_REPLACE, "user_msr"),
    R("syscall", OP_REPLACE, "syscall_sysret_64"),
    R("sysret", OP_REPLACE, "syscall_sysret_64"),
    R("clflush", OP_REPLACE, "clflush"),
    R("lahf", OP_REPLACE, "lahf_sahf_64"),
    R("sahf", OP_REPLACE, "lahf_sahf_64"),
    /* x87 と SSE の状態を共に保つ命令。insns.dat は FPU の旗を付ける */
    R("fxsave", OP_REPLACE, "fxsr"),
    R("fxrstor", OP_REPLACE, "fxsr"),
    R("fxsave64", OP_REPLACE, "fxsr"),
    R("fxrstor64", OP_REPLACE, "fxsr"),
    R("movnti", OP_REPLACE, "sse2"),
    R("lfence", OP_REPLACE, "sse2"),
    R("mfence", OP_REPLACE, "sse2"),
    R("sfence", OP_REPLACE, "sse"),
    R("prefetchnta", OP_REPLACE, "sse"),
    R("prefetcht0", OP_REPLACE, "sse"),
    R("prefetcht1", OP_REPLACE, "sse"),
    R("prefetcht2", OP_REPLACE, "sse"),
    /*
     * 0F 0D の PREFETCH、PREFETCHW、PREFETCHWT1 は、AMD では 3DNowPrefetch、LM、3DNow のどれかを申告する CPU で動き
     * （APM 第 3 巻の PREFETCH/PREFETCHW）、SDM 第 2 巻の PREFETCHW と PREFETCHWT1 は CPUID による #UD を持たない。
     * LM は SDM の Intel64 の欄
     */
    R("prefetch", OP_REPLACE, "intel64"),
    R("prefetchw", OP_REPLACE, "intel64"),
    R("prefetchwt1", OP_REPLACE, "intel64"),
    R("getsec", OP_REPLACE, "smx"),
    R("popcnt", OP_ADD, "popcnt"),
    R("xsave", OP_REPLACE, "xsave"),
    R("xrstor", OP_REPLACE, "xsave"),
    R("xsave64", OP_REPLACE, "xsave"),
    R("xrstor64", OP_REPLACE, "xsave"),
    R("xgetbv", OP_REPLACE, "xsave"),
    R("xsetbv", OP_REPLACE, "xsave"),
    R("xsaveopt", OP_REPLACE, "xsaveopt"),
    R("xsaveopt64", OP_REPLACE, "xsaveopt"),
    R("xsavec", OP_REPLACE, "xsavec"),
    R("xsavec64", OP_REPLACE, "xsavec"),
    R("xsaves", OP_REPLACE, "xsaves"),
    R("xsaves64", OP_REPLACE, "xsaves"),
    R("xrstors", OP_REPLACE, "xsaves"),
    R("xrstors64", OP_REPLACE, "xsaves"),
    R("rdfsbase", OP_REPLACE, "fsgsbase"),
    R("rdgsbase", OP_REPLACE, "fsgsbase"),
    R("wrfsbase", OP_REPLACE, "fsgsbase"),
    R("wrgsbase", OP_REPLACE, "fsgsbase"),
    /* insns.dat は AES と PCLMULQDQ の命令に SSE（VEX.128 は AVX）の旗だけを付ける */
    RE("aesenc", ENC_LEGACY, OP_ADD, "aesni"),
    RE("aesenclast", ENC_LEGACY, OP_ADD, "aesni"),
    RE("aesdec", ENC_LEGACY, OP_ADD, "aesni"),
    RE("aesdeclast", ENC_LEGACY, OP_ADD, "aesni"),
    RE("aesimc", ENC_LEGACY, OP_ADD, "aesni"),
    RE("aeskeygenassist", ENC_LEGACY, OP_ADD, "aesni"),
    RW("vaesenc", IF_AVX, OP_ADD, "aesni"),
    RW("vaesenclast", IF_AVX, OP_ADD, "aesni"),
    RW("vaesdec", IF_AVX, OP_ADD, "aesni"),
    RW("vaesdeclast", IF_AVX, OP_ADD, "aesni"),
    RW("vaesimc", IF_AVX, OP_ADD, "aesni"),
    RW("vaeskeygenassist", IF_AVX, OP_ADD, "aesni"),
    RE("pclmulqdq", ENC_LEGACY, OP_ADD, "pclmulqdq"),
    RE("pclmullqlqdq", ENC_LEGACY, OP_ADD, "pclmulqdq"),
    RE("pclmulhqlqdq", ENC_LEGACY, OP_ADD, "pclmulqdq"),
    RE("pclmullqhqdq", ENC_LEGACY, OP_ADD, "pclmulqdq"),
    RE("pclmulhqhqdq", ENC_LEGACY, OP_ADD, "pclmulqdq"),
    RW("vpclmulqdq", IF_AVX, OP_ADD, "pclmulqdq"),
    RW("vpclmullqlqdq", IF_AVX, OP_ADD, "pclmulqdq"),
    RW("vpclmulhqlqdq", IF_AVX, OP_ADD, "pclmulqdq"),
    RW("vpclmullqhqdq", IF_AVX, OP_ADD, "pclmulqdq"),
    RW("vpclmulhqhqdq", IF_AVX, OP_ADD, "pclmulqdq"),
    /* Key Locker の鍵を読む命令は、CPUID.(EAX=07H,ECX=0):ECX.KL で表す */
    R("loadiwkey", OP_REPLACE, "key_locker"),
    R("llwpcb", OP_REPLACE, "lwp"),
    R("slwpcb", OP_REPLACE, "lwp"),
    R("lwpins", OP_REPLACE, "lwp"),
    R("lwpval", OP_REPLACE, "lwp"),
    R("skinit", OP_REPLACE, "skinit"),
    R("invlpga", OP_REPLACE, "svm"),
    R("pvalidate", OP_REPLACE, "sev-snp"),
    R("rmpadjust", OP_REPLACE, "sev-snp"),
    R("psmash", OP_REPLACE, "sev-snp"),
    R("rmpupdate", OP_REPLACE, "sev-snp"),
    R("vmgexit", OP_REPLACE, "sev-es"),
    /* APM の付録 D の表 D-1 の 3DNow! の拡張 */
    R("pf2iw", OP_REPLACE, "3dnowext"),
    R("pfnacc", OP_REPLACE, "3dnowext"),
    R("pfpnacc", OP_REPLACE, "3dnowext"),
    R("pi2fw", OP_REPLACE, "3dnowext"),
    R("pswapd", OP_REPLACE, "3dnowext"),
    /* SDM 第 1 巻 21 章の SEP の欄 */
    R("sysenter", OP_REPLACE, "sep"),
    R("sysexit", OP_REPLACE, "sep"),
    /* ENDBR は、間接の分岐の検査を持たない CPU では何もしない（SDM 第 1 巻 18.1.2） */
    R("endbr32", OP_NONE),
    R("endbr64", OP_NONE),
};

#undef R
#undef RE
#undef RW

/*
 * APX の仕様の第 6 章で、EVEX の形（map 4 と、BMI の map 2）が APX_NCI_NDD_NF も要る命令。ND が 1 の形だけが要る命令は
 * nd_only。条件の付く命令の並びは prefix。
 */
struct nci_rule {
    const char *name;
    bool prefix;
    bool nd_only;
};

static const struct nci_rule nci_rules[] = {
    { "adc", false, false }, { "add", false, false }, { "and", false, false }, { "dec", false, false },
    { "div", false, false }, { "idiv", false, false }, { "imul", false, false }, { "inc", false, false },
    { "lzcnt", false, false }, { "mul", false, false }, { "neg", false, false }, { "not", false, false },
    { "or", false, false }, { "popcnt", false, false }, { "rcl", false, false }, { "rcr", false, false },
    { "rol", false, false }, { "ror", false, false }, { "sal", false, false }, { "sar", false, false },
    { "sbb", false, false }, { "shl", false, false }, { "shld", false, false }, { "shr", false, false },
    { "shrd", false, false }, { "sub", false, false }, { "tzcnt", false, false }, { "xor", false, false },
    { "andn", false, false }, { "bextr", false, false }, { "blsi", false, false }, { "blsmsk", false, false },
    { "blsr", false, false }, { "bzhi", false, false },
    { "cmov", true, false }, { "cfcmov", true, false }, { "set", true, false }, { "ccmp", true, false },
    { "ctest", true, false },
    { "adcx", false, true }, { "adox", false, true },
};

static bool name_matches(const char *rule, bool prefix, const char *name)
{
    return prefix ? !strncmp(name, rule, strlen(rule)) : !strcmp(name, rule);
}

/* 命令ごとに当てはまる opcode_rules の項（初めて見た時に引く） */
struct opcode_rules {
    size_t count;
    const struct opcode_rule *rule[];
};

static struct RAA *opcode_cache;

static const struct opcode_rules *rules_of(enum opcode opcode)
{
    struct opcode_rules *r = raa_read_ptr(opcode_cache, opcode);
    const char *name;
    size_t i, n = 0;

    if (r)
        return r;
    name = nasm_insn_names[opcode];
    r = nasm_malloc(sizeof *r + ARRAY_SIZE(opcode_rules) * sizeof r->rule[0]);
    for (i = 0; i < ARRAY_SIZE(opcode_rules); i++)
        if (name_matches(opcode_rules[i].name, opcode_rules[i].prefix, name))
            r->rule[n++] = &opcode_rules[i];
    r->count = n;
    opcode_cache = raa_write_ptr(opcode_cache, opcode, r);
    return r;
}

static unsigned int encoding_of(const insn *ins)
{
    if (ins->rex & REX_EV)
        return ENC_EVEX;
    if (ins->rex & REX_V)
        return (ins->vex_cm >> 6) == RV_XOP ? ENC_XOP : ENC_VEX;
    return ENC_LEGACY;
}

static bool has_flag(const struct itemplate *t, int flag)
{
    return flag != NO_FLAG && itemp_has(t, flag);
}

/* 汎用レジスターの 16〜31 を使う（REX2 か EVEX の R4・X4・B4 が、ベクターでなく汎用レジスターを指す） */
static bool uses_high_gpr(const insn *ins)
{
    return ((ins->rex & REX_B1) && !(ins->rex & REX_BV)) ||
           ((ins->rex & REX_X1) && !(ins->rex & REX_XV)) ||
           ((ins->rex & REX_R1) && !(ins->rex & REX_RV));
}

static bool needs_nci(const insn *ins, const char *name)
{
    size_t i;

    for (i = 0; i < ARRAY_SIZE(nci_rules); i++) {
        if (!name_matches(nci_rules[i].name, nci_rules[i].prefix, name))
            continue;
        return !nci_rules[i].nd_only || (ins->evex & EVEX_ND);
    }
    return false;
}

/* 下限の名前でなければ add に渡す */
struct feature_sink {
    nosisa_add add;
    void *ctx;
    bool named;                 /* 名前が一つでも決まった（下限の名前を含む） */
};

static void emit(struct feature_sink *sink, const char *feature)
{
    size_t i;

    if (!feature)
        return;
    sink->named = true;
    for (i = 0; i < ARRAY_SIZE(cpu_baseline); i++)
        if (!strcmp(cpu_baseline[i].name, feature))
            return;
    sink->add(sink->ctx, feature);
}

static void emit_two(struct feature_sink *sink, const char *const features[2])
{
    emit(sink, features[0]);
    emit(sink, features[1]);
}

/*
 * オペランドのレジスターの級が要る機能。without の旗のテンプレートは除く。insns.dat は SSE2 が足した MMX のレジスターの
 * 形に MMX の旗を付けず、3DNow! の命令は MMX のレジスターを使っても 3dnow と 3dnowext で表す
 */
struct register_rule {
    opflags_t class;
    int without;
    const char *feature;
};

static const struct register_rule register_rules[] = {
    { REG_CLASS_FPUREG, NO_FLAG, "fpu" },
    { REG_CLASS_RM_MMX, IF_3DNOW, "mmx" },
};

static void emit_registers(struct feature_sink *sink, const struct itemplate *t)
{
    size_t i;
    int k;

    for (i = 0; i < ARRAY_SIZE(register_rules); i++) {
        if (has_flag(t, register_rules[i].without))
            continue;
        for (k = 0; k < t->operands; k++)
            if (t->opd[k] & register_rules[i].class)
                emit(sink, register_rules[i].feature);
    }
}

const char *nosisa_features(const struct itemplate *t, const insn *ins, nosisa_add add, void *ctx)
{
    struct feature_sink sink = { add, ctx, false };
    const unsigned int encoding = encoding_of(ins);
    const char *name = nasm_insn_names[t->opcode];
    const struct opcode_rules *rules;
    bool by_flags = true, named_by_rule = false;
    size_t i;

    /* 前置の 9B は WAIT の命令である（SDM 第 2 巻の WAIT/FWAIT）。前置だけの行は PSEUDO のテンプレートで来る */
    if (ins->prefixes[PPS_WAIT])
        emit(&sink, "fpu");
    if (itemp_has(t, IF_PSEUDO))
        return NULL;

    rules = rules_of(t->opcode);
    for (i = 0; i < rules->count; i++) {
        const struct opcode_rule *r = rules->rule[i];

        if (!(r->encodings & encoding) || (r->with != NO_FLAG && !itemp_has(t, r->with)))
            continue;
        switch (r->action) {
        case OP_REPLACE:
        case OP_NONE:
            by_flags = false;
            /* fall through */
        case OP_ADD:
            named_by_rule = true;
            emit_two(&sink, r->features);
            break;
        }
    }

    if (by_flags) {
        for (i = 0; i < ARRAY_SIZE(reject_rules); i++)
            if (itemp_has(t, reject_rules[i].flag) && !has_flag(t, reject_rules[i].unless))
                return reject_rules[i].reason;
        for (i = 0; i < ARRAY_SIZE(flag_rules); i++) {
            const struct flag_rule *r = &flag_rules[i];

            if (itemp_has(t, r->flag) && (r->encodings & encoding) &&
                (r->with == NO_FLAG || itemp_has(t, r->with)) && !has_flag(t, r->without))
                emit_two(&sink, r->features);
        }
    }
    emit_registers(&sink, t);

    /* APX の仕様の 3.1.4.3：拡張した汎用レジスターと REX2 は APX_F、新しい形の制御は APX_NCI_NDD_NF も要る */
    if ((ins->rex & REX_2) || uses_high_gpr(ins))
        emit(&sink, "apx_f");
    if (encoding == ENC_EVEX && itemp_has(t, IF_APX) && needs_nci(ins, name)) {
        emit(&sink, "apx_f");
        emit(&sink, "apx_nci_ndd_nf");
    }

    if (!sink.named && !named_by_rule) {
        for (i = 0; i < ARRAY_SIZE(named_levels); i++)
            if (itemp_has(t, named_levels[i]))
                return "この命令が要る機能の名前を決められない";
    }
    return NULL;
}
