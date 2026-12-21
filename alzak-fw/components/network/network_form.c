/* Input handling of the Wi-Fi setup page: pure functions, no Wi-Fi or HTTP server calls. */
#include <stdio.h>
#include <string.h>
#include "lwip/sockets.h"
#include "network_form.h"

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

void network_secure_zero(void *buf, size_t len)
{
    volatile uint8_t *p = buf;
    while (len-- > 0) {
        *p++ = 0;
    }
}

network_decode_t network_url_decode(const char *in, size_t in_len, char *out, size_t out_size,
                                    size_t *out_len)
{
    network_decode_t result = NETWORK_DECODE_OK;
    size_t n = 0;
    if (out_size == 0) {
        *out_len = 0;
        return NETWORK_DECODE_TOO_LONG;
    }
    for (size_t i = 0; i < in_len; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (in_len - i < 3) {
                result = NETWORK_DECODE_SYNTAX;
                break;
            }
            int hi = hex_value(in[i + 1]);
            int lo = hex_value(in[i + 2]);
            if (hi < 0 || lo < 0) {
                result = NETWORK_DECODE_SYNTAX;
                break;
            }
            c = (unsigned char)((hi << 4) | lo);
            i += 2;
        }
        if (c == '\0') {
            result = NETWORK_DECODE_SYNTAX; /* would cut the string short */
            break;
        }
        if (n + 1 >= out_size) {
            result = NETWORK_DECODE_TOO_LONG;
            break;
        }
        out[n++] = (char)c;
    }
    if (result != NETWORK_DECODE_OK) {
        network_secure_zero(out, out_size);
        n = 0;
    }
    out[n] = '\0';
    *out_len = n;
    return result;
}

bool network_ssid_valid(const char *ssid, size_t len)
{
    if (len == 0 || len > NETWORK_SSID_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)ssid[i];
        if (c < 0x20 || c == 0x7F) {
            return false;
        }
    }
    return true;
}

bool network_password_valid(const char *password, size_t len)
{
    if (len == 0) {
        return true;
    }
    if (len < NETWORK_PASSWORD_MIN || len > NETWORK_PASSWORD_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)password[i];
        if (c < 0x20 || c > 0x7E) {
            return false;
        }
    }
    return true;
}

/* Decodes one field value into dst; maps a too long value to too_long_err. */
static network_form_err_t decode_field(const char *value, size_t value_len, char *dst,
                                       size_t dst_size, size_t *dst_len,
                                       network_form_err_t too_long_err)
{
    switch (network_url_decode(value, value_len, dst, dst_size, dst_len)) {
    case NETWORK_DECODE_OK:
        return NETWORK_FORM_OK;
    case NETWORK_DECODE_TOO_LONG:
        return too_long_err;
    default:
        return NETWORK_FORM_ERR_SYNTAX;
    }
}

network_form_err_t network_form_parse(const char *body, size_t len, network_creds_t *out)
{
    network_form_err_t err = NETWORK_FORM_OK;
    bool have_ssid = false;
    bool have_password = false;
    size_t ssid_len = 0;
    size_t password_len = 0;

    memset(out, 0, sizeof(*out));
    if (len > NETWORK_FORM_MAX_BODY) {
        return NETWORK_FORM_ERR_TOO_LONG;
    }
    size_t pos = 0;
    while (body != NULL && pos < len && err == NETWORK_FORM_OK) {
        size_t end = pos;
        while (end < len && body[end] != '&') {
            end++;
        }
        const char *pair = body + pos;
        size_t pair_len = end - pos;
        pos = end + 1;
        if (pair_len == 0) {
            continue; /* "a=1&&b=2" or a trailing '&' */
        }
        const char *eq = memchr(pair, '=', pair_len);
        if (eq == NULL) {
            err = NETWORK_FORM_ERR_SYNTAX;
            break;
        }
        char name[16];
        size_t name_len;
        network_decode_t d = network_url_decode(pair, (size_t)(eq - pair), name, sizeof(name), &name_len);
        if (d == NETWORK_DECODE_SYNTAX) {
            err = NETWORK_FORM_ERR_SYNTAX;
            break;
        }
        if (d == NETWORK_DECODE_TOO_LONG) {
            continue; /* a long name is no field of ours */
        }
        const char *value = eq + 1;
        size_t value_len = pair_len - (size_t)(eq - pair) - 1;
        if (strcmp(name, "ssid") == 0) {
            if (have_ssid) {
                err = NETWORK_FORM_ERR_DUPLICATE;
                break;
            }
            have_ssid = true;
            err = decode_field(value, value_len, out->ssid, sizeof(out->ssid), &ssid_len,
                               NETWORK_FORM_ERR_SSID);
        } else if (strcmp(name, "password") == 0) {
            if (have_password) {
                err = NETWORK_FORM_ERR_DUPLICATE;
                break;
            }
            have_password = true;
            err = decode_field(value, value_len, out->password, sizeof(out->password),
                               &password_len, NETWORK_FORM_ERR_PASSWORD);
        }
    }
    if (err == NETWORK_FORM_OK && (!have_ssid || !have_password)) {
        err = NETWORK_FORM_ERR_MISSING;
    }
    if (err == NETWORK_FORM_OK && !network_ssid_valid(out->ssid, ssid_len)) {
        err = NETWORK_FORM_ERR_SSID;
    }
    if (err == NETWORK_FORM_OK && !network_password_valid(out->password, password_len)) {
        err = NETWORK_FORM_ERR_PASSWORD;
    }
    if (err != NETWORK_FORM_OK) {
        network_secure_zero(out, sizeof(*out));
    }
    return err;
}

bool network_html_escape(const char *in, char *out, size_t out_size)
{
    size_t n = 0;
    if (out_size == 0) {
        return false;
    }
    for (; *in != '\0'; in++) {
        char single[2] = {*in, '\0'};
        const char *rep = single;
        switch (*in) {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;"; break;
        case '>': rep = "&gt;"; break;
        case '"': rep = "&quot;"; break;
        case '\'': rep = "&#39;"; break;
        default: break;
        }
        size_t rep_len = strlen(rep);
        if (n + rep_len >= out_size) {
            out[n] = '\0';
            return false;
        }
        memcpy(out + n, rep, rep_len);
        n += rep_len;
    }
    out[n] = '\0';
    return true;
}

void network_ap_ssid_from_mac(const uint8_t mac[6], char *out, size_t out_size)
{
    snprintf(out, out_size, "Alzak-%02X%02X", mac[4], mac[5]);
}

bool network_sockaddr_ipv4(const void *sockaddr, size_t len, uint32_t *ip)
{
    struct sockaddr_storage ss;
    if (sockaddr == NULL || len < sizeof(struct sockaddr_in) || len > sizeof(ss)) {
        return false;
    }
    memset(&ss, 0, sizeof(ss));
    memcpy(&ss, sockaddr, len);
    if (ss.ss_family == AF_INET) {
        const struct sockaddr_in *in4 = (const struct sockaddr_in *)&ss;
        *ip = in4->sin_addr.s_addr;
        return true;
    }
    if (ss.ss_family == AF_INET6 && len >= sizeof(struct sockaddr_in6)) {
        static const uint8_t v4_mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)&ss;
        if (memcmp(in6->sin6_addr.s6_addr, v4_mapped, sizeof(v4_mapped)) != 0) {
            return false;
        }
        memcpy(ip, &in6->sin6_addr.s6_addr[12], sizeof(*ip));
        return true;
    }
    return false;
}

bool network_setup_client_allowed(uint32_t local_ip, uint32_t peer_ip, uint32_t ap_ip,
                                  uint32_t ap_mask, bool ap_active)
{
    if (!ap_active || ap_ip == 0 || ap_mask == 0) {
        return false;
    }
    if (local_ip != ap_ip || peer_ip == ap_ip) {
        return false;
    }
    return (peer_ip & ap_mask) == (ap_ip & ap_mask);
}

bool network_origin_allowed(const char *origin, uint32_t ap_ip)
{
    if (origin == NULL) {
        return true; /* no browser form post, or an old browser */
    }
    const uint8_t *b = (const uint8_t *)&ap_ip; /* network byte order: a.b.c.d */
    char expected[24];
    int n = snprintf(expected, sizeof(expected), "http://%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    if (n <= 0 || strncmp(origin, expected, (size_t)n) != 0) {
        return false;
    }
    return origin[n] == '\0' || strcmp(origin + n, ":80") == 0;
}
