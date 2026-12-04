/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/*
 * x86-64 の命令の知識（docs/nos.md の 5.6）：アーキテクチャーの名前、組んだ命令が要る機能の名前（名前の作り方は
 * docs/nocturne-native-abi.md の §0）、仕様書に無い命令、巻き戻しの記録のレジスター、届いてはならない所を埋める byte。
 * -f nos の書き手（outnos.c）はアーキテクチャーを知らず、この口だけを使う。
 */

#ifndef NASM_NOSISA_H
#define NASM_NOSISA_H

#include "compiler.h"
#include "nasm.h"
#include "insns.h"

/* ARCHITECTURES の項の名前（docs/nos.md の 3.11） */
extern const char nosisa_architecture[];

/* code の塊の既定の揃え：命令が要る揃え */
extern const uint64_t nosisa_code_align;

/* 届いてはならない所を埋める byte（前向きの CFI の識別子の前の詰め物） */
extern const uint8_t nosisa_trap;

/* 巻き戻しの記録の saved の並び（docs/nocturne-native-abi.md の §0：保たれるレジスター） */
extern const char *const nosisa_saved[];
extern const size_t nosisa_saved_count;

/* フレームの上端 F の基準のレジスターと、その時の frame の bit 0（common/nos.h の NOS_UNWIND_FRAME_POINTER） */
struct nosisa_base {
    const char *name;
    uint64_t frame;
};
extern const struct nosisa_base nosisa_bases[];
extern const size_t nosisa_base_count;

typedef void (*nosisa_add)(void *ctx, const char *feature);

/*
 * 組んだ命令一つが要る機能の名前のうち、アーキテクチャーの下限（common/x86_64/cpu_baseline.h）に無い物を add に渡す。
 * 仕様書に無い命令と、要る機能の名前を決められない命令は、理由の文を返す（使える時は NULL）。
 */
const char *nosisa_features(const struct itemplate *t, const insn *ins, nosisa_add add, void *ctx);

#endif /* NASM_NOSISA_H */
