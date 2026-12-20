/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) Nocturne contributors. */

/* NASM の Nocturne 64 bit ネイティブ ABI 実装（core.NLIB / c.NLIB / cmd_io）。
   テレタイプ・POSIX・標準入出力（stdin/stdout/stderr）を一切使わず、構造化コマンド NFrame と
   ストアハンドル（n_handle_open / n_handle_call / n_io_call / n_stream_open）だけで動く。 */
#include "compiler.h"
#include "nasmlib.h"
#include "nocturne_io.h"

#include <nocturne/core.h>
#include "cmd_io.h"

static struct cmd_ctx g_cmd;
static bool g_cmd_ready;
static struct cmd_buf g_out_line;
static struct cmd_buf g_err_line;

static int map_n_err(n_result r)
{
    return r < 0 ? (int)(-r) : N_ERR_IO;
}

static void emit_line_buf(struct cmd_buf *b, bool is_err, bool force)
{
    if (!b->data || b->len == 0)
        return;

    size_t start = 0;
    for (size_t i = 0; i < b->len; i++) {
        if (b->data[i] == '\n') {
            size_t seg = i - start;
            if (g_cmd_ready && g_cmd.out) {
                if (is_err)
                    cmd_send_error(&g_cmd, 0, "%.*s", (int)seg, (const char *)(b->data + start));
                else
                    cmd_send_text(&g_cmd, 0, (const char *)(b->data + start), seg);
            } else {
                n_log((n_text){b->data + start, seg});
            }
            start = i + 1;
        }
    }
    if (start > 0) {
        size_t rem = b->len - start;
        if (rem > 0)
            memmove(b->data, b->data + start, rem);
        b->len = rem;
        b->data[rem] = '\0';
    }
    if (force && b->len > 0) {
        if (g_cmd_ready && g_cmd.out) {
            if (is_err)
                cmd_send_error(&g_cmd, 0, "%.*s", (int)b->len, (const char *)b->data);
            else
                cmd_send_text(&g_cmd, N_COMMAND_TEXT_NO_NEWLINE, (const char *)b->data, b->len);
        } else {
            n_log((n_text){b->data, b->len});
        }
        b->len = 0;
        b->data[0] = '\0';
    }
}

static void msg_append(bool is_err, const char *s, size_t n)
{
    struct cmd_buf *b = is_err ? &g_err_line : &g_out_line;
    if (!n)
        return;
    cmd_buf_append(b, s, n);
    emit_line_buf(b, is_err, false);
}

static void flush_all_msg_streams(void)
{
    emit_line_buf(&g_out_line, false, true);
    emit_line_buf(&g_err_line, true, true);
}

int nasm_nocturne_vfprintf(FILE *f, const char *fmt, va_list ap)
{
    if (!nasm_nocturne_is_msg_stream(f))
        return vfprintf(f, fmt, ap);

    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    if (n < 0) {
        va_end(ap2);
        return n;
    }
    char stack_buf[512];
    char *buf = (size_t)n < sizeof stack_buf ? stack_buf : malloc((size_t)n + 1);
    if (!buf) {
        va_end(ap2);
        return -1;
    }
    vsnprintf(buf, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    msg_append(f == NASM_NOCTURNE_ERR_STREAM, buf, (size_t)n);
    if (buf != stack_buf)
        free(buf);
    return n;
}

int nasm_nocturne_fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = nasm_nocturne_vfprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int nasm_nocturne_fputs(const char *s, FILE *f)
{
    if (!nasm_nocturne_is_msg_stream(f))
        return fputs(s, f);
    msg_append(f == NASM_NOCTURNE_ERR_STREAM, s, strlen(s));
    return 0;
}

int nasm_nocturne_fputc(int c, FILE *f)
{
    if (!nasm_nocturne_is_msg_stream(f))
        return fputc(c, f);
    char ch = (char)c;
    msg_append(f == NASM_NOCTURNE_ERR_STREAM, &ch, 1);
    return (unsigned char)ch;
}

size_t nasm_nocturne_fwrite(const void *ptr, size_t size, size_t nmemb, FILE *f)
{
    if (!nasm_nocturne_is_msg_stream(f))
        return fwrite(ptr, size, nmemb, f);
    size_t total = size * nmemb;
    msg_append(f == NASM_NOCTURNE_ERR_STREAM, (const char *)ptr, total);
    return nmemb;
}

int nasm_nocturne_fflush(FILE *f)
{
    if (f == NULL) {
        flush_all_msg_streams();
        return fflush(NULL);
    }
    if (f == NASM_NOCTURNE_OUT_STREAM) {
        emit_line_buf(&g_out_line, false, true);
        return 0;
    }
    if (f == NASM_NOCTURNE_ERR_STREAM) {
        emit_line_buf(&g_err_line, true, true);
        return 0;
    }
    return fflush(f);
}

int nasm_nocturne_fclose(FILE *f)
{
    if (!f || nasm_nocturne_is_msg_stream(f)) {
        if (f)
            nasm_nocturne_fflush(f);
        return 0;
    }
    return fclose(f);
}

[[noreturn]] void nasm_nocturne_exit(int code)
{
    flush_all_msg_streams();
    fflush(NULL);
    if (g_cmd_ready) {
        cmd_send_done(&g_cmd, code);
        cmd_free(&g_cmd);
        g_cmd_ready = false;
    }
    cmd_buf_free(&g_out_line);
    cmd_buf_free(&g_err_line);
    n_process_exit(code);
}

/* ---- ストア経由のファイル操作 ---- */

FILE *nasm_nocturne_open_read(const char *filename)
{
    if (!filename || !*filename) {
        errno = N_ERR_INVALID;
        return NULL;
    }
    n_handle h = 0;
    bool owned = false;
    n_result r = cmd_store_open(&g_cmd, filename, N_STORE_ACCESS_READ, &h, &owned);
    if (r < 0) {
        errno = map_n_err(r);
        return NULL;
    }
    if (!cmd_store_is_file_handle(h)) {
        if (owned)
            n_handle_close(h);
        errno = N_ERR_WRONG_TYPE;
        return NULL;
    }
    /* n_stream_open はハンドル所有権を引き取るため、非所有ハンドルは複製して渡す */
    n_handle stream_h = h;
    if (!owned) {
        r = n_handle_duplicate(h, N_STORE_ACCESS_READ | N_ACCESS_QUERY, &stream_h);
        if (r < 0) {
            errno = map_n_err(r);
            return NULL;
        }
    }
    FILE *fp = NULL;
    r = n_stream_open(stream_h, "rb", &fp);
    if (r < 0) {
        n_handle_close(stream_h);
        errno = map_n_err(r);
        return NULL;
    }
    return fp;
}

FILE *nasm_nocturne_open_write(const char *filename)
{
    if (!filename || !*filename) {
        errno = N_ERR_INVALID;
        return NULL;
    }
    n_handle h = 0;
    n_result r = cmd_store_create(&g_cmd, filename, N_STORE_ACCESS_READ | N_STORE_ACCESS_WRITE,
                                  N_STORE_OPEN_CREATE, N_TYPE_FILE, &h);
    if (r < 0) {
        errno = map_n_err(r);
        return NULL;
    }
    FILE *fp = NULL;
    r = n_stream_open(h, "wb", &fp);
    if (r < 0) {
        n_handle_close(h);
        errno = map_n_err(r);
        return NULL;
    }
    return fp;
}

bool nasm_nocturne_file_exists(const char *filename)
{
    if (!filename || !*filename)
        return false;
    n_handle h = 0;
    bool owned = false;
    n_result r = cmd_store_open(&g_cmd, filename, N_STORE_ACCESS_READ, &h, &owned);
    if (r < 0)
        return false;
    bool is_file = cmd_store_is_file_handle(h);
    if (owned)
        n_handle_close(h);
    return is_file;
}

int64_t nasm_nocturne_file_size(FILE *f)
{
    if (!f || nasm_nocturne_is_msg_stream(f))
        return -1;
    n_handle h = n_stream_handle(f);
    if (!h)
        return -1;
    struct n_store_info info;
    if (cmd_store_info(h, &info, NULL, 0, NULL, 0) < 0)
        return -1;
    return (int64_t)info.size;
}

int64_t nasm_nocturne_file_size_by_path(const char *pathname)
{
    if (!pathname || !*pathname)
        return -1;
    n_handle h = 0;
    bool owned = false;
    if (cmd_store_open(&g_cmd, pathname, N_STORE_ACCESS_READ, &h, &owned) < 0)
        return -1;
    struct n_store_info info;
    char tbuf[32] = "";
    n_result r = cmd_store_info(h, &info, tbuf, sizeof tbuf, NULL, 0);
    if (owned)
        n_handle_close(h);
    if (r < 0 || strcmp(tbuf, N_TYPE_FILE) != 0)
        return -1;
    return (int64_t)info.size;
}

bool nasm_nocturne_file_time(time_t *t, const char *pathname)
{
    if (!t || !pathname || !*pathname)
        return false;
    n_handle h = 0;
    bool owned = false;
    if (cmd_store_open(&g_cmd, pathname, N_STORE_ACCESS_READ, &h, &owned) < 0)
        return false;
    struct n_store_info info;
    n_result r = cmd_store_info(h, &info, NULL, 0, NULL, 0);
    if (owned)
        n_handle_close(h);
    if (r < 0)
        return false;
    *t = (time_t)(info.modified / (int64_t)N_NS_PER_S);
    return true;
}

char *nasm_nocturne_realpath(const char *rel_path)
{
    if (!rel_path || !*rel_path)
        return nasm_strdup("");
    char *norm = NULL;
    if (cmd_path_normalize(g_cmd.cwd_str ? g_cmd.cwd_str : "C:\\", rel_path, &norm) < 0 || !norm)
        return nasm_strdup(rel_path);
    char *copy = nasm_strdup(norm);
    free(norm);
    return copy;
}

int nasm_nocturne_rename(const char *oldpath, const char *newpath)
{
    n_handle sp = 0, dp = 0;
    bool sp_own = false, dp_own = false;
    char *sleaf = NULL, *dleaf = NULL;
    n_result r = cmd_store_open_parent(&g_cmd, oldpath, N_STORE_ACCESS_READ | N_STORE_ACCESS_WRITE, &sp, &sp_own, &sleaf);
    if (r < 0) {
        errno = map_n_err(r);
        return -1;
    }
    r = cmd_store_open_parent(&g_cmd, newpath, N_STORE_ACCESS_READ | N_STORE_ACCESS_WRITE, &dp, &dp_own, &dleaf);
    if (r < 0) {
        free(sleaf);
        if (sp_own)
            n_handle_close(sp);
        errno = map_n_err(r);
        return -1;
    }
    struct n_store_move mv = {
        .name = {(const uint8_t *)sleaf, strlen(sleaf)},
        .to = dp,
        .to_name = {(const uint8_t *)dleaf, strlen(dleaf)},
    };
    r = n_handle_call(sp, N_STORE_REPLACE, &mv, sizeof mv);
    free(sleaf);
    free(dleaf);
    if (dp_own)
        n_handle_close(dp);
    if (sp_own)
        n_handle_close(sp);
    if (r < 0) {
        errno = map_n_err(r);
        return -1;
    }
    return 0;
}

int nasm_nocturne_remove(const char *path)
{
    n_handle ph = 0;
    bool own = false;
    char *leaf = NULL;
    n_result r = cmd_store_open_parent(&g_cmd, path, N_STORE_ACCESS_READ | N_STORE_ACCESS_WRITE, &ph, &own, &leaf);
    if (r < 0) {
        errno = map_n_err(r);
        return -1;
    }
    struct n_store_name req = {
        .name = {(const uint8_t *)leaf, strlen(leaf)},
    };
    r = n_handle_call(ph, N_STORE_REMOVE, &req, sizeof req);
    free(leaf);
    if (own)
        n_handle_close(ph);
    if (r < 0) {
        errno = map_n_err(r);
        return -1;
    }
    return 0;
}

size_t nasm_nocturne_stack_limit(void)
{
    n_handle self = n_thread_self();
    if (!self)
        return SIZE_MAX;
    struct n_frame *f = NULL;
    if (cmd_handle_query(self, N_TEXT(N_THREAD_QUERY_STACK), sizeof(struct n_thread_stack), &f) < 0 || !f)
        return SIZE_MAX;
    size_t limit = SIZE_MAX;
    if (n_frame_is(f, N_THREAD_STACK_SCHEMA)) {
        const struct n_thread_stack *st = n_frame_payload(f);
        if (st->bytes > 0)
            limit = (size_t)st->bytes;
    }
    n_free(f);
    return limit;
}

int64_t n_process_entry(const struct n_startup_frame *sf)
{
    cmd_buf_init(&g_out_line);
    cmd_buf_init(&g_err_line);
    if (cmd_init(&g_cmd, sf) < 0)
        return 1;
    g_cmd_ready = true;

    int argc = (int)g_cmd.argc + 1;
    char **argv = calloc((size_t)argc + 1, sizeof *argv);
    if (!argv) {
        cmd_send_error(&g_cmd, -N_ERR_NO_MEMORY, "nasm: out of memory");
        return cmd_finish(&g_cmd, 1);
    }
    argv[0] = "nasm";
    for (uint64_t i = 0; i < g_cmd.argc; i++)
        argv[i + 1] = g_cmd.argv[i];

    int rc = nasm_main(argc, argv);

    free(argv);
    flush_all_msg_streams();
    fflush(NULL);
    int64_t out = cmd_finish(&g_cmd, rc);
    g_cmd_ready = false;
    cmd_buf_free(&g_out_line);
    cmd_buf_free(&g_err_line);
    return out;
}
