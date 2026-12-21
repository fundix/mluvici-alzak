#pragma once

/*
 * Minimal JSON writer for API responses (private to the web component).
 * Writes into a caller-provided inline buffer first and moves to the heap only when the
 * output outgrows it, so small answers need no allocation. Never fails silently: once a
 * write cannot be stored, failed is set and later writes are ignored.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *buf;        /* inline_buf or a heap buffer, always NUL-terminated */
    size_t len;
    size_t cap;
    char *inline_buf;
    bool failed;      /* out of memory: the output is incomplete */
    bool comma;       /* the next value or key needs a separating comma */
} web_json_t;

void wj_init(web_json_t *j, char *inline_buf, size_t cap);

/** Makes room for extra more bytes in one step (avoids repeated growth for long lists). */
bool wj_reserve(web_json_t *j, size_t extra);

/** True if buf is on the heap (owned by the caller after a successful build). */
bool wj_on_heap(const web_json_t *j);

/** Frees a heap buffer; the writer must not be used afterwards. */
void wj_discard(web_json_t *j);

void wj_obj_begin(web_json_t *j);
void wj_obj_end(web_json_t *j);
void wj_arr_begin(web_json_t *j);
void wj_arr_end(web_json_t *j);
void wj_key(web_json_t *j, const char *key);

/** A JSON string; NULL writes null. Escapes quotes, backslashes and control characters. */
void wj_str(web_json_t *j, const char *s);
void wj_uint(web_json_t *j, uint64_t v);
void wj_int(web_json_t *j, int64_t v);
void wj_bool(web_json_t *j, bool v);
void wj_null(web_json_t *j);

/* key + value shortcuts */
void wj_kstr(web_json_t *j, const char *key, const char *s);
void wj_kuint(web_json_t *j, const char *key, uint64_t v);
void wj_kint(web_json_t *j, const char *key, int64_t v);
void wj_kbool(web_json_t *j, const char *key, bool v);
