#include "web_json.h"

#include <stdlib.h>
#include <string.h>

void wj_init(web_json_t *j, char *inline_buf, size_t cap)
{
    j->buf = inline_buf;
    j->inline_buf = inline_buf;
    j->cap = cap;
    j->len = 0;
    j->failed = (cap == 0);
    j->comma = false;
    if (cap > 0) {
        inline_buf[0] = '\0';
    }
}

bool wj_on_heap(const web_json_t *j)
{
    return j->buf != j->inline_buf;
}

void wj_discard(web_json_t *j)
{
    if (wj_on_heap(j)) {
        free(j->buf);
    }
    j->buf = j->inline_buf;
    j->len = 0;
    j->failed = true;
}

bool wj_reserve(web_json_t *j, size_t extra)
{
    if (j->failed) {
        return false;
    }
    if (j->len + extra + 1 <= j->cap) {
        return true;
    }
    size_t cap = j->cap * 2;
    if (cap < j->len + extra + 1) {
        cap = j->len + extra + 1 + 64;
    }
    char *buf;
    if (wj_on_heap(j)) {
        buf = realloc(j->buf, cap);
    } else {
        buf = malloc(cap);
        if (buf) {
            memcpy(buf, j->buf, j->len + 1);
        }
    }
    if (!buf) {
        j->failed = true;
        return false;
    }
    j->buf = buf;
    j->cap = cap;
    return true;
}

static void put(web_json_t *j, const char *s, size_t n)
{
    if (!wj_reserve(j, n)) {
        return;
    }
    memcpy(j->buf + j->len, s, n);
    j->len += n;
    j->buf[j->len] = '\0';
}

static void putc_(web_json_t *j, char c)
{
    put(j, &c, 1);
}

static void sep(web_json_t *j)
{
    if (j->comma) {
        putc_(j, ',');
    }
}

static void put_string(web_json_t *j, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    putc_(j, '"');
    const char *run = s;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 0x20 && c != '"' && c != '\\') {
            continue;
        }
        put(j, run, (size_t)(s - run));
        run = s + 1;
        if (c == '"' || c == '\\') {
            char esc[2] = {'\\', (char)c};
            put(j, esc, 2);
        } else {
            char esc[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 0xf]};
            put(j, esc, 6);
        }
    }
    put(j, run, (size_t)(s - run));
    putc_(j, '"');
}

void wj_obj_begin(web_json_t *j)
{
    sep(j);
    putc_(j, '{');
    j->comma = false;
}

void wj_obj_end(web_json_t *j)
{
    putc_(j, '}');
    j->comma = true;
}

void wj_arr_begin(web_json_t *j)
{
    sep(j);
    putc_(j, '[');
    j->comma = false;
}

void wj_arr_end(web_json_t *j)
{
    putc_(j, ']');
    j->comma = true;
}

void wj_key(web_json_t *j, const char *key)
{
    sep(j);
    put_string(j, key);
    putc_(j, ':');
    j->comma = false;
}

void wj_str(web_json_t *j, const char *s)
{
    if (!s) {
        wj_null(j);
        return;
    }
    sep(j);
    put_string(j, s);
    j->comma = true;
}

void wj_uint(web_json_t *j, uint64_t v)
{
    /* No printf: 64-bit formats depend on the libc configuration. */
    char digits[20];
    size_t n = 0;
    do {
        digits[n++] = (char)('0' + (v % 10));
        v /= 10;
    } while (v);
    char out[20];
    for (size_t i = 0; i < n; i++) {
        out[i] = digits[n - 1 - i];
    }
    sep(j);
    put(j, out, n);
    j->comma = true;
}

void wj_int(web_json_t *j, int64_t v)
{
    if (v < 0) {
        sep(j);
        putc_(j, '-');
        j->comma = false;
        wj_uint(j, (uint64_t)(-(v + 1)) + 1);
    } else {
        wj_uint(j, (uint64_t)v);
    }
}

void wj_bool(web_json_t *j, bool v)
{
    sep(j);
    if (v) {
        put(j, "true", 4);
    } else {
        put(j, "false", 5);
    }
    j->comma = true;
}

void wj_null(web_json_t *j)
{
    sep(j);
    put(j, "null", 4);
    j->comma = true;
}

void wj_kstr(web_json_t *j, const char *key, const char *s)
{
    wj_key(j, key);
    wj_str(j, s);
}

void wj_kuint(web_json_t *j, const char *key, uint64_t v)
{
    wj_key(j, key);
    wj_uint(j, v);
}

void wj_kint(web_json_t *j, const char *key, int64_t v)
{
    wj_key(j, key);
    wj_int(j, v);
}

void wj_kbool(web_json_t *j, const char *key, bool v)
{
    wj_key(j, key);
    wj_bool(j, v);
}
