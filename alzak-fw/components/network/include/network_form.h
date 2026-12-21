#pragma once

/*
 * Input handling of the Wi-Fi setup page, free of esp_wifi and HTTP server calls (internal
 * header, public only for the unit tests): form decoding and validation, HTML escaping and
 * the checks that only clients of the setup access point may change the credentials.
 * IPv4 addresses are uint32_t in network byte order, as lwIP and esp_netif store them.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NETWORK_FORM_MAX_BODY     512 /* bytes of a POST body */
#define NETWORK_SSID_MAX          32  /* bytes */
#define NETWORK_PASSWORD_MIN      8   /* WPA2 passphrase, printable ASCII */
#define NETWORK_PASSWORD_MAX      63

typedef struct {
    char ssid[NETWORK_SSID_MAX + 1];
    char password[NETWORK_PASSWORD_MAX + 1]; /* empty for an open network */
} network_creds_t;

typedef enum {
    NETWORK_FORM_OK = 0,
    NETWORK_FORM_ERR_SYNTAX,    /* bad percent-encoding, NUL byte or a field without '=' */
    NETWORK_FORM_ERR_TOO_LONG,  /* body longer than NETWORK_FORM_MAX_BODY */
    NETWORK_FORM_ERR_MISSING,   /* ssid or password missing */
    NETWORK_FORM_ERR_DUPLICATE, /* ssid or password given twice */
    NETWORK_FORM_ERR_SSID,      /* SSID not 1-32 bytes or with control characters */
    NETWORK_FORM_ERR_PASSWORD,  /* password not empty and not 8-63 printable ASCII characters */
} network_form_err_t;

typedef enum {
    NETWORK_DECODE_OK = 0,
    NETWORK_DECODE_SYNTAX,   /* '%' not followed by two hex digits, or %00 */
    NETWORK_DECODE_TOO_LONG, /* the decoded text does not fit */
} network_decode_t;

/**
 * Decodes application/x-www-form-urlencoded text: '+' → space, %XX → byte.
 * out always receives a NUL-terminated string (empty on error); *out_len gets its length.
 */
network_decode_t network_url_decode(const char *in, size_t in_len, char *out, size_t out_size,
                                    size_t *out_len);

/** 1-32 bytes without control characters (UTF-8 allowed). */
bool network_ssid_valid(const char *ssid, size_t len);

/** Empty (open network) or 8-63 printable ASCII characters. */
bool network_password_valid(const char *password, size_t len);

/**
 * Parses and validates the POST body "ssid=…&password=…" (both fields required, unknown
 * fields ignored). On any error out is cleared.
 */
network_form_err_t network_form_parse(const char *body, size_t len, network_creds_t *out);

/**
 * Copies in with & < > " ' replaced by entities. Returns false if out is too small; out then
 * holds a NUL-terminated prefix that never ends inside an entity.
 */
bool network_html_escape(const char *in, char *out, size_t out_size);

/** "Alzak-XXXX" from the last two MAC bytes, upper-case hex. out_size ≥ 11. */
void network_ap_ssid_from_mac(const uint8_t mac[6], char *out, size_t out_size);

/**
 * Extracts the IPv4 address of a socket address: AF_INET, or AF_INET6 holding an
 * IPv4-mapped address (::ffff:a.b.c.d) as the HTTP server uses with IPv6 enabled.
 */
bool network_sockaddr_ipv4(const void *sockaddr, size_t len, uint32_t *ip);

/**
 * True when a request reached the access point address from a client in its subnet while the
 * access point is on. local_ip/peer_ip: the connection's own and remote address.
 */
bool network_setup_client_allowed(uint32_t local_ip, uint32_t peer_ip, uint32_t ap_ip,
                                  uint32_t ap_mask, bool ap_active);

/**
 * Origin header check against cross-site form posts: a missing header (NULL) is allowed,
 * otherwise it must be exactly "http://<ap_ip>" (optionally with ":80").
 */
bool network_origin_allowed(const char *origin, uint32_t ap_ip);

/** Overwrites a buffer that held a password, also when the compiler sees no later read. */
void network_secure_zero(void *buf, size_t len);

#ifdef __cplusplus
}
#endif
