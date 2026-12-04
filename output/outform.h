/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright 1996-2022 The NASM Authors - All Rights Reserved */
/* Copyright (c) Nocturne contributors. */

/*
 * 出力形式は -f nos だけで、既定である（docs/nos.md の 5.6）。デバッグ情報は出さないので、dfmt は null_debug_form だけである。
 */

#ifndef NASM_OUTFORM_H
#define NASM_OUTFORM_H

#include "nasm.h"

extern const struct ofmt of_nos;

extern const struct dfmt null_debug_form;
extern const struct dfmt * const null_debug_arr[2];

#endif /* NASM_OUTFORM_H */
