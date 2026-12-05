/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/* Nocturne 構造化コマンド（N_COMMAND_START_SCHEMA / cmd_io）とストア入出力の橋渡し。 */
#ifndef NASM_NOCTURNE_IO_H
#define NASM_NOCTURNE_IO_H 1

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

/* 構造化出力チャンネルへの番兵ポインター（c.NLIB の FILE* には決して渡さない）。 */
#define NASM_NOCTURNE_OUT_STREAM ((FILE *)(uintptr_t)1)
#define NASM_NOCTURNE_ERR_STREAM ((FILE *)(uintptr_t)2)

static inline bool nasm_nocturne_is_msg_stream(FILE *f)
{
    return f == NASM_NOCTURNE_OUT_STREAM || f == NASM_NOCTURNE_ERR_STREAM;
}

int nasm_main(int argc, char **argv);

int nasm_nocturne_fprintf(FILE *f, const char *fmt, ...);
int nasm_nocturne_vfprintf(FILE *f, const char *fmt, va_list ap);
int nasm_nocturne_fputs(const char *s, FILE *f);
int nasm_nocturne_fputc(int c, FILE *f);
size_t nasm_nocturne_fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f);
int nasm_nocturne_fflush(FILE *f);
int nasm_nocturne_fclose(FILE *f);
[[noreturn]] void nasm_nocturne_exit(int code);

FILE *nasm_nocturne_open_read(const char *filename);
FILE *nasm_nocturne_open_write(const char *filename);
bool nasm_nocturne_file_exists(const char *filename);
int64_t nasm_nocturne_file_size(FILE *f);
int64_t nasm_nocturne_file_size_by_path(const char *pathname);
bool nasm_nocturne_file_time(time_t *t, const char *pathname);
char *nasm_nocturne_realpath(const char *rel_path);
int nasm_nocturne_rename(const char *oldpath, const char *newpath);
int nasm_nocturne_remove(const char *path);
size_t nasm_nocturne_stack_limit(void);

#endif /* NASM_NOCTURNE_IO_H */
