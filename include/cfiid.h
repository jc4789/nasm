/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/*
 * 前向きの CFI の、関数の型の識別子（docs/nocturne-native-abi.md の §0「前向きの CFI」）。
 */

#ifndef NASM_CFIID_H
#define NASM_CFIID_H

#include "compiler.h"

/* data[0, bytes) の BLAKE3 の、鍵を持たないハッシュの 32 byte */
void blake3_256(const void *data, size_t bytes, uint8_t out[32]);

/* 型の N! の符号化 type[0, bytes) の識別子：BLAKE3-256 の先頭の 8 byte（リトルエンディアン）。0 と 2^63 は bit 0 を反転する */
uint64_t nos_cfi_id(const char *type, size_t bytes);

#endif /* NASM_CFIID_H */
