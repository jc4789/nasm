/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/*
 * 前向きの CFI の識別子（docs/nocturne-native-abi.md の §0「前向きの CFI」）と、その元の BLAKE3。BLAKE3 は、仕様
 * （J. O'Connor ほか「BLAKE3: one function, fast everywhere」）の 2.1〜2.6 節の、鍵を持たないハッシュの形だけを持つ。
 * 識別子の型の文字列は短いので、速さのための並列の形は持たない。
 */

#include "compiler.h"
#include "cfiid.h"

enum {
    BLAKE3_BLOCK_BYTES = 64,
    BLAKE3_CHUNK_BYTES = 1024,
    BLAKE3_OUT_BYTES   = 32
};

/* 2.5 節の旗 */
enum {
    BLAKE3_CHUNK_START = 1u << 0,
    BLAKE3_CHUNK_END   = 1u << 1,
    BLAKE3_PARENT      = 1u << 2,
    BLAKE3_ROOT        = 1u << 3
};

/* 2.2 節：IV は SHA-256 の初めの値と同じ */
static const uint32_t blake3_iv[8] = {
    0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
    0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19
};

/* 2.2 節：一つの段の後の、語の並べ替え */
static const uint8_t blake3_permutation[16] = {
    2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8
};

/* 圧縮の入力の一つ（2.6 節の「出力」）。根かどうかは、最後に決まる */
struct blake3_node {
    uint32_t cv[8];
    uint32_t block[16];
    uint64_t counter;
    uint32_t bytes;
    uint32_t flags;
};

static inline uint32_t blake3_rotr(uint32_t x, unsigned int n)
{
    return (x >> n) | (x << (32 - n));
}

static inline uint32_t blake3_load32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void blake3_g(uint32_t s[16], int a, int b, int c, int d, uint32_t x, uint32_t y)
{
    s[a] = s[a] + s[b] + x;
    s[d] = blake3_rotr(s[d] ^ s[a], 16);
    s[c] = s[c] + s[d];
    s[b] = blake3_rotr(s[b] ^ s[c], 12);
    s[a] = s[a] + s[b] + y;
    s[d] = blake3_rotr(s[d] ^ s[a], 8);
    s[c] = s[c] + s[d];
    s[b] = blake3_rotr(s[b] ^ s[c], 7);
}

/* 2.2 節の圧縮関数。out の 16 語の先頭 8 語が次の連鎖の値 */
static void blake3_compress(const struct blake3_node *n, uint32_t flags, uint32_t out[16])
{
    uint32_t s[16], m[16], t[16];
    int round, i;

    for (i = 0; i < 8; i++)
        s[i] = n->cv[i];
    for (i = 0; i < 4; i++)
        s[8 + i] = blake3_iv[i];
    s[12] = (uint32_t)n->counter;
    s[13] = (uint32_t)(n->counter >> 32);
    s[14] = n->bytes;
    s[15] = n->flags | flags;
    memcpy(m, n->block, sizeof m);

    for (round = 0; round < 7; round++) {
        blake3_g(s, 0, 4,  8, 12, m[0],  m[1]);
        blake3_g(s, 1, 5,  9, 13, m[2],  m[3]);
        blake3_g(s, 2, 6, 10, 14, m[4],  m[5]);
        blake3_g(s, 3, 7, 11, 15, m[6],  m[7]);
        blake3_g(s, 0, 5, 10, 15, m[8],  m[9]);
        blake3_g(s, 1, 6, 11, 12, m[10], m[11]);
        blake3_g(s, 2, 7,  8, 13, m[12], m[13]);
        blake3_g(s, 3, 4,  9, 14, m[14], m[15]);
        for (i = 0; i < 16; i++)
            t[i] = m[blake3_permutation[i]];
        memcpy(m, t, sizeof m);
    }
    for (i = 0; i < 8; i++) {
        out[i] = s[i] ^ s[i + 8];
        out[i + 8] = s[i + 8] ^ n->cv[i];
    }
}

static void blake3_chaining_value(const struct blake3_node *n, uint32_t cv[8])
{
    uint32_t out[16];

    blake3_compress(n, 0, out);
    memcpy(cv, out, 8 * sizeof(uint32_t));
}

/* 64 byte までの bytes を、0 で埋めた 16 語の塊にする */
static void blake3_block(const uint8_t *p, size_t bytes, uint32_t block[16])
{
    uint8_t buf[BLAKE3_BLOCK_BYTES] = { 0 };
    int i;

    memcpy(buf, p, bytes);
    for (i = 0; i < 16; i++)
        block[i] = blake3_load32(buf + 4 * i);
}

/* 2.3 節：チャンク一つ（1024 byte まで）の、最後の塊の圧縮の入力 */
static void blake3_chunk(const uint8_t *p, size_t bytes, uint64_t counter, struct blake3_node *n)
{
    size_t blocks = bytes ? (bytes + BLAKE3_BLOCK_BYTES - 1) / BLAKE3_BLOCK_BYTES : 1;
    size_t i;

    memcpy(n->cv, blake3_iv, sizeof n->cv);
    n->counter = counter;
    for (i = 0; i + 1 < blocks; i++) {
        blake3_block(p, BLAKE3_BLOCK_BYTES, n->block);
        n->bytes = BLAKE3_BLOCK_BYTES;
        n->flags = i == 0 ? BLAKE3_CHUNK_START : 0;
        blake3_chaining_value(n, n->cv);
        p += BLAKE3_BLOCK_BYTES;
        bytes -= BLAKE3_BLOCK_BYTES;
    }
    blake3_block(p, bytes, n->block);
    n->bytes = (uint32_t)bytes;
    n->flags = (blocks == 1 ? BLAKE3_CHUNK_START : 0) | BLAKE3_CHUNK_END;
}

/* 2.4 節：二つの子の連鎖の値を持つ親 */
static void blake3_parent(const uint32_t left[8], const uint32_t right[8], struct blake3_node *n)
{
    memcpy(n->cv, blake3_iv, sizeof n->cv);
    memcpy(n->block, left, 8 * sizeof(uint32_t));
    memcpy(n->block + 8, right, 8 * sizeof(uint32_t));
    n->counter = 0;
    n->bytes = BLAKE3_BLOCK_BYTES;
    n->flags = BLAKE3_PARENT;
}

void blake3_256(const void *data, size_t bytes, uint8_t out[32])
{
    /* 木の左の縁の連鎖の値。深さはチャンクの数の bit の数を超えない */
    uint32_t stack[64][8];
    unsigned int depth = 0;
    const uint8_t *p = data;
    uint64_t chunk = 0;
    struct blake3_node n;
    uint32_t words[16], cv[8];
    int i;

    /* 最後のチャンクの前のチャンクは、木の左から順に足し、完全な部分木を親にまとめる（2.4 節） */
    while (bytes > BLAKE3_CHUNK_BYTES) {
        uint64_t total;

        blake3_chunk(p, BLAKE3_CHUNK_BYTES, chunk, &n);
        blake3_chaining_value(&n, cv);
        p += BLAKE3_CHUNK_BYTES;
        bytes -= BLAKE3_CHUNK_BYTES;
        for (total = ++chunk; !(total & 1); total >>= 1) {
            blake3_parent(stack[--depth], cv, &n);
            blake3_chaining_value(&n, cv);
        }
        memcpy(stack[depth++], cv, sizeof cv);
    }

    blake3_chunk(p, bytes, chunk, &n);
    while (depth) {
        blake3_chaining_value(&n, cv);
        blake3_parent(stack[--depth], cv, &n);
    }

    /* 2.6 節：根の圧縮の出力の先頭 32 byte */
    blake3_compress(&n, BLAKE3_ROOT, words);
    for (i = 0; i < BLAKE3_OUT_BYTES / 4; i++) {
        out[4 * i]     = (uint8_t)words[i];
        out[4 * i + 1] = (uint8_t)(words[i] >> 8);
        out[4 * i + 2] = (uint8_t)(words[i] >> 16);
        out[4 * i + 3] = (uint8_t)(words[i] >> 24);
    }
}

uint64_t nos_cfi_id(const char *type, size_t bytes)
{
    uint8_t hash[BLAKE3_OUT_BYTES];
    uint64_t id = 0;
    int i;

    blake3_256(type, bytes, hash);
    for (i = 7; i >= 0; i--)
        id = (id << 8) | hash[i];
    /* 0 と 2^63 は 2 の補数が自分と同じで、照らす命令（mov r11, -識別子）の即値に識別子の bytes が現れる */
    if (id == 0 || id == UINT64_C(1) << 63)
        id ^= 1;
    return id;
}
