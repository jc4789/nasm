/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/* Nocturne 64 bit ネイティブ ABI（ILP64・純 ISO C23・非 POSIX・非テレタイプ）向け構成定義。 */
#ifndef NASM_CONFIG_NOCTURNE_H
#define NASM_CONFIG_NOCTURNE_H 1

#define HAVE_INTTYPES_H 1
#define HAVE_STDARG_H 1
#define HAVE_STDBIT_H 1
#define HAVE_STDBOOL_H 1
#define HAVE_STDC_INLINE 1
#define HAVE_STDC_LEADING_ZEROS 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_WCHAR_H 1
#define HAVE_SNPRINTF 1
#define HAVE_VSNPRINTF 1
#define HAVE_ISCNTRL 1
#define HAVE_FUNC_NAME 1
#define HAVE_TYPEOF 1
#define HAVE_UINTMAX_T 1
#define HAVE_UINTPTR_T 1
#define HAVE_UNSIGNED_LONG_LONG_INT 1
#define HAVE_VARIADIC_MACROS 1
#define HAVE__BOOL 1
#define HAVE___BUILTIN_CHOOSE_EXPR 1
#define HAVE___BUILTIN_CONSTANT_P 1
#define HAVE___BUILTIN_EXPECT 1
#define HAVE___BUILTIN_PREFETCH 1
#define HAVE___BUILTIN_UNREACHABLE 1

#define HAVE_DECL_STRCASECMP 0
#define HAVE_DECL_STRICMP 0
#define HAVE_DECL_STRLCPY 0
#define HAVE_DECL_STRNCASECMP 0
#define HAVE_DECL_STRNICMP 0
#define HAVE_DECL_STRNLEN 0
#define HAVE_DECL_STRSEP 0

#define no_return _Noreturn

#define STDC_HEADERS 1
#define WORDS_LITTLEENDIAN 1

#define PACKAGE_NAME "nasm"
#define PACKAGE_TARNAME "nasm"
#define PACKAGE_VERSION "3.02"
#define PACKAGE_STRING "nasm 3.02"
#define PACKAGE_BUGREPORT "https://bugs.nasm.us/"
#define PACKAGE_URL "https://www.nasm.us/"

#include <stdint.h>
#include <time.h>
typedef int64_t off_t;
#define fseeko fseek
#define ftello ftell

#endif /* NASM_CONFIG_NOCTURNE_H */
