/*
 * Setup page input of the network component: form decoding and validation, HTML escaping
 * and the checks of who may change the credentials. Pure functions, no Wi-Fi or HTTP server.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "lwip/sockets.h"
#include "network_form.h"
#include "unity.h"

static uint32_t ip4(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    const uint8_t bytes[4] = {a, b, c, d}; /* network byte order */
    uint32_t v;
    memcpy(&v, bytes, sizeof(v));
    return v;
}

static network_form_err_t parse(const char *body, network_creds_t *out)
{
    return network_form_parse(body, strlen(body), out);
}

/* ---- Form decoding and validation ---- */

TEST_CASE("network: URL decoding", "[network]")
{
    char out[16];
    size_t len;
    TEST_ASSERT_EQUAL(NETWORK_DECODE_OK, network_url_decode("a+b%20c", 7, out, sizeof(out), &len));
    TEST_ASSERT_EQUAL_STRING("a b c", out);
    TEST_ASSERT_EQUAL(5, len);
    TEST_ASSERT_EQUAL(NETWORK_DECODE_OK, network_url_decode("%41%6a%4A", 9, out, sizeof(out), &len));
    TEST_ASSERT_EQUAL_STRING("AjJ", out);
    TEST_ASSERT_EQUAL(NETWORK_DECODE_OK, network_url_decode("%2B%25%26%3D", 12, out, sizeof(out), &len));
    TEST_ASSERT_EQUAL_STRING("+%&=", out);
    TEST_ASSERT_EQUAL(NETWORK_DECODE_OK, network_url_decode("", 0, out, sizeof(out), &len));
    TEST_ASSERT_EQUAL(0, len);

    const char *bad[] = {"100%", "%4", "%", "%G1", "%1G", "%%41", "%00", "a%00b", "% 1"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        memset(out, 'x', sizeof(out));
        TEST_ASSERT_EQUAL_MESSAGE(NETWORK_DECODE_SYNTAX,
                                  network_url_decode(bad[i], strlen(bad[i]), out, sizeof(out), &len), bad[i]);
        TEST_ASSERT_EQUAL_STRING("", out);
        TEST_ASSERT_EQUAL(0, len);
    }
    TEST_ASSERT_EQUAL(NETWORK_DECODE_SYNTAX, network_url_decode("ab\0c", 4, out, sizeof(out), &len));

    /* 15 bytes fit a 16-byte buffer, 16 do not */
    TEST_ASSERT_EQUAL(NETWORK_DECODE_OK, network_url_decode("123456789012345", 15, out, sizeof(out), &len));
    TEST_ASSERT_EQUAL(NETWORK_DECODE_TOO_LONG,
                      network_url_decode("1234567890123456", 16, out, sizeof(out), &len));
    TEST_ASSERT_EQUAL_STRING("", out);
}

TEST_CASE("network: form with SSID and password", "[network]")
{
    network_creds_t c;
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse("ssid=Office+Net&password=secret%21123", &c));
    TEST_ASSERT_EQUAL_STRING("Office Net", c.ssid);
    TEST_ASSERT_EQUAL_STRING("secret!123", c.password);
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse("password=12345678&ssid=a", &c));
    TEST_ASSERT_EQUAL_STRING("a", c.ssid);
    TEST_ASSERT_EQUAL_STRING("12345678", c.password);
    /* open network, unknown fields and empty pairs ignored, encoded field name */
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse("x=1&&ss%69d=Host&password=&submit=Ulo%C5%BEit&", &c));
    TEST_ASSERT_EQUAL_STRING("Host", c.ssid);
    TEST_ASSERT_EQUAL_STRING("", c.password);
    /* UTF-8 SSID */
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse("ssid=Kancel%C3%A1%C5%99&password=", &c));
    TEST_ASSERT_EQUAL_STRING("Kancel\xC3\xA1\xC5\x99", c.ssid);
}

TEST_CASE("network: form rejects missing and duplicate fields", "[network]")
{
    network_creds_t c;
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_MISSING, parse("", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_MISSING, parse("ssid=a", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_MISSING, parse("password=12345678", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_MISSING, parse("SSID=a&password=", &c)); /* names are exact */
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_DUPLICATE, parse("ssid=a&ssid=b&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_DUPLICATE, parse("ssid=a&password=&password=12345678", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_DUPLICATE, parse("ssid=a&ss%69d=a&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SYNTAX, parse("ssid&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SYNTAX, parse("ssid=a&password", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SYNTAX, parse("ss%ZZid=a&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_MISSING, network_form_parse(NULL, 0, &c));
}

TEST_CASE("network: form length limits", "[network]")
{
    network_creds_t c;
    char body[700];
    const char *ssid32 = "abcdefghijklmnopqrstuvwxyz012345";
    snprintf(body, sizeof(body), "ssid=%s&password=", ssid32);
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse(body, &c));
    TEST_ASSERT_EQUAL_STRING(ssid32, c.ssid);
    snprintf(body, sizeof(body), "ssid=%sX&password=", ssid32);
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SSID, parse(body, &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SSID, parse("ssid=&password=", &c));
    /* 32 bytes, all percent-encoded (96 characters) */
    strcpy(body, "ssid=");
    for (int i = 0; i < 32; i++) {
        strcat(body, "%C3");
    }
    strcat(body, "&password=");
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse(body, &c));
    TEST_ASSERT_EQUAL(32, strlen(c.ssid));

    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_PASSWORD, parse("ssid=a&password=1234567", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse("ssid=a&password=12345678", &c));
    const char *pw63 = "123456789012345678901234567890123456789012345678901234567890123";
    snprintf(body, sizeof(body), "ssid=a&password=%s", pw63);
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse(body, &c));
    TEST_ASSERT_EQUAL_STRING(pw63, c.password);
    snprintf(body, sizeof(body), "ssid=a&password=%s4", pw63);
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_PASSWORD, parse(body, &c));

    /* the body limit: exactly 512 bytes pass, 513 do not */
    memset(body, 0, sizeof(body));
    strcpy(body, "ssid=a&password=&pad=");
    memset(body + strlen(body), 'p', NETWORK_FORM_MAX_BODY - strlen(body));
    TEST_ASSERT_EQUAL(NETWORK_FORM_MAX_BODY, strlen(body));
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse(body, &c));
    body[NETWORK_FORM_MAX_BODY] = 'p';
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_TOO_LONG, parse(body, &c));
}

TEST_CASE("network: form rejects malicious input and clears the output", "[network]")
{
    network_creds_t c;
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SYNTAX, parse("ssid=a%00b&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SYNTAX, parse("ssid=a&password=1234567%00", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SYNTAX, parse("ssid=%XY&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SYNTAX, parse("ssid=abc%&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SSID, parse("ssid=a%0Ab&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SSID, parse("ssid=a%1Bb&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SSID, parse("ssid=%7F&password=", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_PASSWORD, parse("ssid=a&password=heslo%C3%A1123", &c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_PASSWORD, parse("ssid=a&password=12345678%0D%0A", &c));

    char body[600] = "ssid=";
    memset(body + 5, 'A', 400);
    strcat(body, "&password=");
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SSID, parse(body, &c));

    /* a valid but hostile SSID is stored as text; only escaping makes it safe to show */
    TEST_ASSERT_EQUAL(NETWORK_FORM_OK, parse("ssid=%3Cscript%3Ealert(1)%3C%2Fscript%3E&password=", &c));
    TEST_ASSERT_EQUAL_STRING("<script>alert(1)</script>", c.ssid);

    /* on error nothing of the password is left in the output */
    memset(&c, 0x55, sizeof(c));
    TEST_ASSERT_EQUAL(NETWORK_FORM_ERR_SSID, parse("password=secret123&ssid=", &c));
    const uint8_t *p = (const uint8_t *)&c;
    for (size_t i = 0; i < sizeof(c); i++) {
        TEST_ASSERT_EQUAL_UINT8(0, p[i]);
    }
}

TEST_CASE("network: SSID and password validators", "[network]")
{
    TEST_ASSERT_TRUE(network_ssid_valid(" spaces ", 8));
    TEST_ASSERT_FALSE(network_ssid_valid("", 0));
    TEST_ASSERT_FALSE(network_ssid_valid("a\tb", 3));
    TEST_ASSERT_FALSE(network_ssid_valid("ab\0", 3));
    TEST_ASSERT_TRUE(network_password_valid("", 0));
    TEST_ASSERT_TRUE(network_password_valid("~ !\"#$%&", 8));
    TEST_ASSERT_FALSE(network_password_valid("1234567", 7));
    TEST_ASSERT_FALSE(network_password_valid("1234567\x7F", 8));
}

TEST_CASE("network: HTML escaping", "[network]")
{
    char out[64];
    TEST_ASSERT_TRUE(network_html_escape("<script>alert('x')</script>", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt;", out);
    TEST_ASSERT_TRUE(network_html_escape("a&b\"c", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("a&amp;b&quot;c", out);
    TEST_ASSERT_TRUE(network_html_escape("Kancel\xC3\xA1\xC5\x99", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("Kancel\xC3\xA1\xC5\x99", out);

    /* too small: a NUL-terminated prefix that never ends inside an entity */
    TEST_ASSERT_FALSE(network_html_escape("&&&", out, 8));
    TEST_ASSERT_EQUAL_STRING("&amp;", out);
    TEST_ASSERT_FALSE(network_html_escape("ab<", out, 4));
    TEST_ASSERT_EQUAL_STRING("ab", out);
    TEST_ASSERT_FALSE(network_html_escape("a", out, 0));

    /* the worst SSID fits the page buffer: 32 × '"' → 192 bytes */
    char ssid[33];
    char page[32 * 6 + 1];
    memset(ssid, '"', 32);
    ssid[32] = '\0';
    TEST_ASSERT_TRUE(network_html_escape(ssid, page, sizeof(page)));
    TEST_ASSERT_EQUAL(192, strlen(page));
}

TEST_CASE("network: setup AP name from the MAC", "[network]")
{
    const uint8_t mac[6] = {0x24, 0x0A, 0xC4, 0x12, 0xab, 0x0f};
    char ssid[33];
    network_ap_ssid_from_mac(mac, ssid, sizeof(ssid));
    TEST_ASSERT_EQUAL_STRING("Alzak-AB0F", ssid);
}

/* ---- Who may change the credentials ---- */

TEST_CASE("network: only setup AP clients may post", "[network]")
{
    uint32_t ap = ip4(192, 168, 4, 1);
    uint32_t mask = ip4(255, 255, 255, 0);
    TEST_ASSERT_TRUE(network_setup_client_allowed(ap, ip4(192, 168, 4, 2), ap, mask, true));
    /* request to the station address from the office LAN */
    TEST_ASSERT_FALSE(network_setup_client_allowed(ip4(10, 0, 0, 5), ip4(10, 0, 0, 7), ap, mask, true));
    /* LAN host that sends to 192.168.4.1 through the station interface */
    TEST_ASSERT_FALSE(network_setup_client_allowed(ap, ip4(10, 0, 0, 7), ap, mask, true));
    TEST_ASSERT_FALSE(network_setup_client_allowed(ap, ip4(192, 168, 4, 2), ap, mask, false));
    TEST_ASSERT_FALSE(network_setup_client_allowed(ap, ap, ap, mask, true));
    TEST_ASSERT_FALSE(network_setup_client_allowed(ap, ip4(192, 168, 4, 2), ap, 0, true));
    TEST_ASSERT_FALSE(network_setup_client_allowed(0, ip4(192, 168, 4, 2), 0, mask, true));
}

TEST_CASE("network: socket address to IPv4", "[network]")
{
    uint32_t ip = 0;
    struct sockaddr_in in4;
    memset(&in4, 0, sizeof(in4));
    in4.sin_family = AF_INET;
    in4.sin_addr.s_addr = ip4(192, 168, 4, 1);
    TEST_ASSERT_TRUE(network_sockaddr_ipv4(&in4, sizeof(in4), &ip));
    TEST_ASSERT_EQUAL_HEX32(ip4(192, 168, 4, 1), ip);
    TEST_ASSERT_FALSE(network_sockaddr_ipv4(&in4, 2, &ip));
    TEST_ASSERT_FALSE(network_sockaddr_ipv4(NULL, sizeof(in4), &ip));

    struct sockaddr_in6 in6;
    memset(&in6, 0, sizeof(in6));
    in6.sin6_family = AF_INET6;
    const uint8_t mapped[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 192, 168, 4, 7};
    memcpy(in6.sin6_addr.s6_addr, mapped, sizeof(mapped));
    ip = 0;
    TEST_ASSERT_TRUE(network_sockaddr_ipv4(&in6, sizeof(in6), &ip));
    TEST_ASSERT_EQUAL_HEX32(ip4(192, 168, 4, 7), ip);
    in6.sin6_addr.s6_addr[0] = 0xfe; /* a real IPv6 address */
    in6.sin6_addr.s6_addr[1] = 0x80;
    TEST_ASSERT_FALSE(network_sockaddr_ipv4(&in6, sizeof(in6), &ip));
    in4.sin_family = 99;
    TEST_ASSERT_FALSE(network_sockaddr_ipv4(&in4, sizeof(in4), &ip));
}

TEST_CASE("network: Origin header check", "[network]")
{
    uint32_t ap = ip4(192, 168, 4, 1);
    TEST_ASSERT_TRUE(network_origin_allowed(NULL, ap));
    TEST_ASSERT_TRUE(network_origin_allowed("http://192.168.4.1", ap));
    TEST_ASSERT_TRUE(network_origin_allowed("http://192.168.4.1:80", ap));
    TEST_ASSERT_FALSE(network_origin_allowed("", ap));
    TEST_ASSERT_FALSE(network_origin_allowed("null", ap));
    TEST_ASSERT_FALSE(network_origin_allowed("http://192.168.4.10", ap));
    TEST_ASSERT_FALSE(network_origin_allowed("http://192.168.4.1.evil.example", ap));
    TEST_ASSERT_FALSE(network_origin_allowed("http://192.168.4.1:8080", ap));
    TEST_ASSERT_FALSE(network_origin_allowed("https://192.168.4.1", ap));
    TEST_ASSERT_FALSE(network_origin_allowed("http://evil.example", ap));
}

TEST_CASE("network: secure zero clears a buffer", "[network]")
{
    char secret[16] = "topsecret";
    network_secure_zero(secret, sizeof(secret));
    for (size_t i = 0; i < sizeof(secret); i++) {
        TEST_ASSERT_EQUAL_INT(0, secret[i]);
    }
}
