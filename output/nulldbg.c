/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright 1996-2014 The NASM Authors - All Rights Reserved */
/* Copyright (c) Nocturne contributors. */

/*
 * デバッグ情報を出さない時の dfmt。-f nos はデバッグ情報を出さない（docs/nos.md の 5.6）ので、組みの本体が呼ぶ口は
 * 全部これに届く。
 */

#include "nasm.h"
#include "nasmlib.h"
#include "outform.h"

static void null_debug_init(void)
{
}

static void null_debug_linenum(const char *filename, int32_t linenumber, int32_t segto)
{
    (void)filename;
    (void)linenumber;
    (void)segto;
}

static void null_debug_deflabel(char *name, int32_t segment, int64_t offset, int is_global, char *special)
{
    (void)name;
    (void)segment;
    (void)offset;
    (void)is_global;
    (void)special;
}

static void null_debug_directive(const char *directive, const char *params)
{
    (void)directive;
    (void)params;
}

static void null_debug_typevalue(int32_t type)
{
    (void)type;
}

static void null_debug_output(int type, void *param)
{
    (void)type;
    (void)param;
}

static void null_debug_cleanup(void)
{
}

const struct dfmt null_debug_form = {
    "Null",
    "null",
    null_debug_init,
    null_debug_linenum,
    null_debug_deflabel,
    NULL,                       /* .debug_smacros */
    NULL,                       /* .debug_include */
    NULL,                       /* .debug_mmacros */
    null_debug_directive,
    null_debug_typevalue,
    null_debug_output,
    null_debug_cleanup,
    NULL                        /* pragma list */
};

const struct dfmt * const null_debug_arr[2] = { &null_debug_form, NULL };
