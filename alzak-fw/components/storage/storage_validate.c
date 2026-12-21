/* Validation of sound ids, categories and titles (plan §6). Pure functions, no lock needed. */
#include <stdint.h>
#include "storage.h"

/* ^[a-z0-9_-]{1,max}$ */
static bool name_valid(const char *s, size_t max)
{
    if (s == NULL) {
        return false;
    }
    size_t n = 0;
    for (; s[n] != '\0'; n++) {
        char c = s[n];
        if (n >= max || !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return n > 0;
}

bool storage_id_valid(const char *id)
{
    return name_valid(id, STORAGE_ID_MAX);
}

bool storage_category_valid(const char *category)
{
    return name_valid(category, STORAGE_CATEGORY_MAX);
}

/* Decodes one UTF-8 sequence at p (len bytes left). Returns its length, 0 if malformed. */
static size_t utf8_decode(const uint8_t *p, size_t len, uint32_t *cp)
{
    static const uint32_t min_cp[5] = {0, 0, 0x80, 0x800, 0x10000}; /* rejects overlong forms */
    size_t n;
    uint32_t c = p[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    } else if ((c & 0xe0) == 0xc0) {
        n = 2;
        c &= 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
        n = 3;
        c &= 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
        n = 4;
        c &= 0x07;
    } else {
        return 0;
    }
    if (n > len) {
        return 0;
    }
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80) {
            return 0;
        }
        c = (c << 6) | (p[i] & 0x3f);
    }
    if (c < min_cp[n] || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) {
        return 0;
    }
    *cp = c;
    return n;
}

/* Well-formed UTF-8, 1 to STORAGE_TITLE_MAX bytes, no C0/C1 control characters or DEL. */
bool storage_title_valid(const char *title)
{
    if (title == NULL) {
        return false;
    }
    const uint8_t *p = (const uint8_t *)title;
    size_t len = 0;
    while (p[len] != '\0') {
        if (++len > STORAGE_TITLE_MAX) {
            return false;
        }
    }
    if (len == 0) {
        return false;
    }
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        size_t n = utf8_decode(p + i, len - i, &cp);
        if (n == 0 || cp < 0x20 || (cp >= 0x7f && cp <= 0x9f)) {
            return false;
        }
        i += n;
    }
    return true;
}
