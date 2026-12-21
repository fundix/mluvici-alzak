/*
 * The embedded web UI (components/web/web_ui.c and the table generated from components/web/www):
 * the gzip members, ETag matching, and the real handler on an HTTP server over lwIP loopback.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_rom_crc.h"
#include "lwip/sockets.h"
#include "miniz.h"
#include "unity.h"
#include "web_ui.h"

#include "esp_netif.h"

#define UI_BUDGET_BYTES (20 * 1024) /* all compressed files together (M2 budget) */
#define UI_TEST_PORT    8181

static const web_ui_asset_t *asset(const char *path)
{
    for (size_t i = 0; i < web_ui_asset_count; i++) {
        if (strcmp(web_ui_assets[i].path, path) == 0) {
            return &web_ui_assets[i];
        }
    }
    return NULL;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Inflates an asset (NUL-terminated); checks the gzip header, the CRC-32 and the size. */
static char *inflate_asset(const web_ui_asset_t *a)
{
    static const uint8_t header[10] = {0x1f, 0x8b, 0x08, 0x00, 0, 0, 0, 0, 0x02, 0xff};
    TEST_ASSERT_GREATER_THAN(sizeof(header) + 8, a->gz_len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY_MESSAGE(header, a->gz, sizeof(header), a->path); /* no name, mtime 0 */
    const uint8_t *trailer = a->gz + a->gz_len - 8;
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(a->raw_len, le32(trailer + 4), a->path);
    char *raw = malloc(a->raw_len + 1);
    TEST_ASSERT_NOT_NULL(raw);
    size_t n = tinfl_decompress_mem_to_mem(raw, a->raw_len, a->gz + sizeof(header), a->gz_len - sizeof(header) - 8, 0);
    TEST_ASSERT_EQUAL_MESSAGE(a->raw_len, n, a->path);
    TEST_ASSERT_EQUAL_HEX32_MESSAGE(le32(trailer), esp_rom_crc32_le(0, (const uint8_t *)raw, (uint32_t)n), a->path);
    raw[n] = '\0';
    return raw;
}

TEST_CASE("web ui: every file is a reproducible gzip member within the budget", "[web]")
{
    size_t total = 0;
    TEST_ASSERT_GREATER_OR_EQUAL(4, web_ui_asset_count);
    for (size_t i = 0; i < web_ui_asset_count; i++) {
        const web_ui_asset_t *a = &web_ui_assets[i];
        TEST_ASSERT_EQUAL_PTR_MESSAGE(a, asset(a->path), "paths are unique");
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(a->content_type, "; charset=utf-8"), a->path);
        TEST_ASSERT_EQUAL_MESSAGE(18, strlen(a->etag), a->path); /* "<16 hex digits>" */
        TEST_ASSERT_EQUAL('"', a->etag[0]);
        TEST_ASSERT_EQUAL('"', a->etag[17]);
        TEST_ASSERT_EQUAL(16, strspn(a->etag + 1, "0123456789abcdef"));
        char *raw = inflate_asset(a);
        TEST_ASSERT_EQUAL_MESSAGE(a->raw_len, strlen(raw), "text without NUL bytes");
        free(raw);
        total += a->gz_len;
    }
    printf("web ui: %u files, %u bytes compressed\n", (unsigned)web_ui_asset_count, (unsigned)total);
    TEST_ASSERT_LESS_THAN(UI_BUDGET_BYTES, total);

    TEST_ASSERT_EQUAL_STRING("text/html; charset=utf-8", asset("/")->content_type);
    TEST_ASSERT_EQUAL_STRING("text/css; charset=utf-8", asset("/app.css")->content_type);
    TEST_ASSERT_EQUAL_STRING("text/javascript; charset=utf-8", asset("/app.js")->content_type);
    TEST_ASSERT_EQUAL_STRING("text/javascript; charset=utf-8", asset("/admin.js")->content_type);

    /* the page is Czech, loads only embedded files and keeps the Wi-Fi setup link */
    char *html = inflate_asset(asset("/"));
    TEST_ASSERT_EQUAL(0, strncmp(html, "<!DOCTYPE html>", 15));
    static const char *needles[] = {"<html lang=\"cs\">", "<meta charset=\"utf-8\">", "href=\"/app.css\"",
                                    "src=\"/app.js\"", "src=\"/admin.js\"", "href=\"/setup\""};
    for (size_t i = 0; i < sizeof(needles) / sizeof(needles[0]); i++) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(html, needles[i]), needles[i]);
    }
    TEST_ASSERT_NULL(strstr(html, "<script>")); /* the CSP allows no inline script */
    TEST_ASSERT_NULL(strstr(html, "<style"));
    free(html);
}

TEST_CASE("web ui: If-None-Match names the ETag", "[web]")
{
    const web_ui_asset_t a = {.path = "/", .etag = "\"0123456789abcdef\""};
    static const char *match[] = {
        "\"0123456789abcdef\"", "W/\"0123456789abcdef\"", "\"ffff\", \"0123456789abcdef\"", "*", "  * ",
    };
    static const char *no_match[] = {
        "", " ", "0123456789abcdef", "\"0123456789abcde\"", "\"0123456789abcdef0\"", "\"*\"", "*x", "* x",
    };
    for (size_t i = 0; i < sizeof(match) / sizeof(match[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(web_ui_etag_matches(&a, match[i]), match[i]);
    }
    for (size_t i = 0; i < sizeof(no_match) / sizeof(no_match[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(web_ui_etag_matches(&a, no_match[i]), no_match[i]);
    }
    TEST_ASSERT_FALSE(web_ui_etag_matches(&a, NULL));
    TEST_ASSERT_FALSE(web_ui_etag_matches(NULL, "*"));
}

/* ---- the handler on a real server (lwIP loopback, works in QEMU) ---- */

typedef struct {
    char *buf;          /* status line and headers, NUL-terminated, then the body */
    size_t head_len;    /* up to and including the blank line */
    size_t body_len;
} http_answer_t;

static size_t content_length(const char *head)
{
    const char *p = strstr(head, "\r\nContent-Length: ");
    return p ? (size_t)strtoul(p + 18, NULL, 10) : 0;
}

static void http_get(const char *path, const char *extra, http_answer_t *out)
{
    const size_t size = 16 * 1024;
    out->buf = calloc(1, size + 1);
    TEST_ASSERT_NOT_NULL(out->buf);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    TEST_ASSERT_GREATER_OR_EQUAL(0, s);
    struct timeval tv = {.tv_sec = 5};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(UI_TEST_PORT)};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    TEST_ASSERT_EQUAL(0, connect(s, (struct sockaddr *)&addr, sizeof(addr)));
    char req[256];
    int n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: alzak\r\nAccept-Encoding: gzip\r\n%s\r\n", path, extra);
    TEST_ASSERT_EQUAL(n, send(s, req, (size_t)n, 0));

    size_t len = 0, want = 0;
    char *end = NULL;
    while (!end || len < want) { /* headers, then Content-Length bytes of body */
        TEST_ASSERT_LESS_THAN_MESSAGE(size, len, "answer too large");
        int r = recv(s, out->buf + len, size - len, 0);
        TEST_ASSERT_GREATER_THAN_MESSAGE(0, r, "connection closed or timed out");
        len += (size_t)r;
        if (!end) {
            out->buf[len] = '\0';
            end = strstr(out->buf, "\r\n\r\n");
            want = end ? (size_t)(end + 4 - out->buf) + content_length(out->buf) : 0;
        }
    }
    close(s);
    out->head_len = (size_t)(end + 4 - out->buf);
    out->body_len = len - out->head_len;
    end[2] = '\0'; /* the header block keeps its last "\r\n" for header() */
}

/* True if the header block has exactly this line. */
static bool header(const http_answer_t *a, const char *name, const char *value)
{
    char line[384];
    snprintf(line, sizeof(line), "\r\n%s: %s\r\n", name, value);
    return strstr(a->buf, line) != NULL;
}

static void expect_ui_headers(const http_answer_t *r, const web_ui_asset_t *a)
{
    TEST_ASSERT_TRUE(header(r, "Content-Type", a->content_type));
    TEST_ASSERT_TRUE(header(r, "Cache-Control", "no-cache"));
    TEST_ASSERT_TRUE(header(r, "ETag", a->etag));
    TEST_ASSERT_TRUE(header(r, "Content-Security-Policy", WEB_UI_CSP));
    TEST_ASSERT_TRUE(header(r, "X-Content-Type-Options", "nosniff"));
    TEST_ASSERT_TRUE(header(r, "Referrer-Policy", "no-referrer"));
}

TEST_CASE("web ui: files are served compressed with security headers and 304", "[web]")
{
    TEST_ASSERT_EQUAL(ESP_OK, esp_netif_init()); /* starts lwIP (loopback only); no-op if running */
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = UI_TEST_PORT;
    cfg.ctrl_port = UI_TEST_PORT + 1;
    cfg.max_uri_handlers = web_ui_asset_count;
    httpd_handle_t server = NULL;
    TEST_ASSERT_EQUAL(ESP_OK, httpd_start(&server, &cfg));
    TEST_ASSERT_EQUAL(ESP_OK, web_ui_register(server));

    const web_ui_asset_t *index = asset("/"), *js = asset("/app.js");
    http_answer_t r;
    http_get("/", "", &r);
    TEST_ASSERT_EQUAL(0, strncmp(r.buf, "HTTP/1.1 200 OK\r\n", 17));
    expect_ui_headers(&r, index);
    TEST_ASSERT_TRUE(header(&r, "Content-Encoding", "gzip"));
    TEST_ASSERT_EQUAL(index->gz_len, r.body_len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(index->gz, r.buf + r.head_len, index->gz_len); /* 1f 8b ... as stored */
    free(r.buf);

    char inm[64];
    snprintf(inm, sizeof(inm), "If-None-Match: %s\r\n", index->etag);
    http_get("/", inm, &r);
    TEST_ASSERT_EQUAL(0, strncmp(r.buf, "HTTP/1.1 304 Not Modified\r\n", 27));
    expect_ui_headers(&r, index);
    TEST_ASSERT_FALSE(header(&r, "Content-Encoding", "gzip"));
    TEST_ASSERT_EQUAL(0, r.body_len);
    free(r.buf);

    http_get("/app.js?v=1", inm, &r); /* another file's ETag: full answer; the query is ignored */
    TEST_ASSERT_EQUAL(0, strncmp(r.buf, "HTTP/1.1 200 OK\r\n", 17));
    expect_ui_headers(&r, js);
    TEST_ASSERT_EQUAL(js->gz_len, r.body_len);
    free(r.buf);

    http_get("/index.html", "", &r);
    TEST_ASSERT_EQUAL(0, strncmp(r.buf, "HTTP/1.1 404", 12));
    free(r.buf);

    TEST_ASSERT_EQUAL(ESP_OK, httpd_stop(server));
}
