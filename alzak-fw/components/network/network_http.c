/*
 * Wi-Fi setup page at NETWORK_SETUP_PATH (Czech). GET shows the state and, for clients of the
 * setup access point, the form; POST stores new credentials (setup access point clients only).
 * Everything echoed is HTML-escaped; the password is never echoed or logged.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "network.h"
#include "network_form.h"
#include "network_priv.h"
#include "network_sm.h"
#include "storage.h"

#define FORM_CONTENT_TYPE "application/x-www-form-urlencoded"
#define ESCAPED_SSID_MAX  (NETWORK_SSID_MAX * 6 + 1) /* every byte may become "&quot;" */

static const char *TAG = "network_http";

static const char PAGE_START[] = "<!DOCTYPE html><html lang=\"cs\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">";
static const char PAGE_REFRESH[] = "<meta http-equiv=\"refresh\" content=\"8;url=" NETWORK_SETUP_PATH "\">";
static const char PAGE_HEAD_END[] = "<title>Alzák – Wi-Fi</title><style>"
    "body{font-family:sans-serif;max-width:32em;margin:1em auto;padding:0 1em;line-height:1.4}"
    "label{display:block;margin:.8em 0}"
    "input{display:block;width:100%;box-sizing:border-box;padding:.5em;font-size:1em}"
    "button{padding:.6em 1.2em;font-size:1em}.note{color:#555;font-size:.9em}.err{color:#a00}"
    "</style></head><body><h1>Alzák – nastavení Wi-Fi</h1>";
static const char PAGE_END[] = "</body></html>";

typedef struct {
    char ssid[ESCAPED_SSID_MAX];
    char ap_ssid[ESCAPED_SSID_MAX];
    char line[640];
} page_buf_t;

typedef struct {
    char body[NETWORK_FORM_MAX_BODY + 1];
    network_creds_t creds;
    storage_wifi_t stored;
    char ssid_html[ESCAPED_SSID_MAX];
    char line[512];
} post_buf_t;

/* True when the request came from a client of the setup access point to its address. */
static bool request_via_ap(httpd_req_t *req, uint32_t *ap_ip)
{
    uint32_t ip;
    uint32_t mask;
    if (!network_priv_ap_addr(&ip, &mask)) {
        return false;
    }
    int fd = httpd_req_to_sockfd(req);
    struct sockaddr_storage local;
    struct sockaddr_storage peer;
    socklen_t local_len = sizeof(local);
    socklen_t peer_len = sizeof(peer);
    uint32_t local_ip;
    uint32_t peer_ip;
    if (fd < 0 || getsockname(fd, (struct sockaddr *)&local, &local_len) != 0 ||
        getpeername(fd, (struct sockaddr *)&peer, &peer_len) != 0 ||
        !network_sockaddr_ipv4(&local, local_len, &local_ip) ||
        !network_sockaddr_ipv4(&peer, peer_len, &peer_ip)) {
        return false;
    }
    *ap_ip = ip;
    return network_setup_client_allowed(local_ip, peer_ip, ip, mask, true);
}

static esp_err_t send_head(httpd_req_t *req, const char *status, bool refresh)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; frame-ancestors 'none'");
    esp_err_t err = httpd_resp_sendstr_chunk(req, PAGE_START);
    if (err == ESP_OK && refresh) {
        err = httpd_resp_sendstr_chunk(req, PAGE_REFRESH);
    }
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, PAGE_HEAD_END);
    }
    return err;
}

static esp_err_t send_end(httpd_req_t *req)
{
    esp_err_t err = httpd_resp_sendstr_chunk(req, PAGE_END);
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, NULL);
    }
    return err;
}

/* A page with a fixed message (no user input in it). */
static esp_err_t send_message(httpd_req_t *req, const char *status, const char *title, const char *text)
{
    esp_err_t err = send_head(req, status, false);
    if (err == ESP_OK) {
        httpd_resp_sendstr_chunk(req, "<h2>");
        httpd_resp_sendstr_chunk(req, title);
        httpd_resp_sendstr_chunk(req, "</h2><p class=\"err\">");
        httpd_resp_sendstr_chunk(req, text);
        httpd_resp_sendstr_chunk(req, "</p><p><a href=\"" NETWORK_SETUP_PATH "\">Zpět</a></p>");
        err = send_end(req);
    }
    return err;
}

static void format_state(const network_status_t *st, page_buf_t *buf)
{
    switch (st->wifi) {
    case NETWORK_WIFI_UNCONFIGURED:
        snprintf(buf->line, sizeof(buf->line), "<p>Wi-Fi zatím není nastavená.</p>");
        break;
    case NETWORK_WIFI_CONNECTING:
        snprintf(buf->line, sizeof(buf->line), "<p>Připojuji se k síti „%s“…</p>", buf->ssid);
        break;
    case NETWORK_WIFI_CONNECTED:
        snprintf(buf->line, sizeof(buf->line),
                 "<p>Připojeno k síti „%s“, adresa <b>%s</b>%s<b>%s</b>, signál %d dBm.</p>", buf->ssid,
                 st->ip, st->host[0] != '\0' ? " nebo " : "", st->host, st->rssi);
        break;
    case NETWORK_WIFI_RETRYING:
    default:
        snprintf(buf->line, sizeof(buf->line),
                 "<p class=\"err\">Síť „%s“ není dostupná nebo nesedí heslo. "
                 "Další pokus za %u s.</p>", buf->ssid, (unsigned)((st->retry_in_ms + 999) / 1000));
        break;
    }
}

static void format_ap(const network_status_t *st, page_buf_t *buf)
{
    size_t n = (size_t)snprintf(buf->line, sizeof(buf->line), "<p>Nastavovací síť <b>%s</b> je %s.",
                                buf->ap_ssid, st->ap_active ? "zapnutá" : "vypnutá");
    if (n < sizeof(buf->line) && st->service_remaining_s > 0) {
        snprintf(buf->line + n, sizeof(buf->line) - n, " Servisní režim skončí za %u min %02u s.",
                 (unsigned)(st->service_remaining_s / 60), (unsigned)(st->service_remaining_s % 60));
    } else if (n < sizeof(buf->line) && !st->ap_active) {
        snprintf(buf->line + n, sizeof(buf->line) - n,
                 " Zapne ji servisní režim (podržet tlačítko 8 s).");
    }
    strlcat(buf->line, "</p>", sizeof(buf->line));
}

static esp_err_t setup_get(httpd_req_t *req)
{
    network_status_t st;
    uint32_t ap_ip = 0;
    page_buf_t *buf = calloc(1, sizeof(*buf));
    if (buf == NULL) {
        return httpd_resp_send_500(req);
    }
    network_get_status(&st);
    bool via_ap = request_via_ap(req, &ap_ip);
    network_html_escape(st.ssid, buf->ssid, sizeof(buf->ssid));
    network_html_escape(st.ap_ssid, buf->ap_ssid, sizeof(buf->ap_ssid));

    esp_err_t err = send_head(req, "200 OK", false);
    if (err == ESP_OK) {
        format_state(&st, buf);
        err = httpd_resp_sendstr_chunk(req, buf->line);
    }
    if (err == ESP_OK) {
        format_ap(&st, buf);
        err = httpd_resp_sendstr_chunk(req, buf->line);
    }
    if (err == ESP_OK && via_ap) {
        snprintf(buf->line, sizeof(buf->line),
                 "<form method=\"post\" action=\"" NETWORK_SETUP_PATH "\" accept-charset=\"utf-8\">"
                 "<label>Název sítě (SSID)<input name=\"ssid\" maxlength=\"32\" required value=\"%s\"></label>"
                 "<label>Heslo<input name=\"password\" type=\"password\" maxlength=\"63\" "
                 "autocomplete=\"new-password\"></label>"
                 "<p class=\"note\">Heslo má 8 až 63 znaků. U otevřené sítě ho nechte prázdné.</p>"
                 "<button type=\"submit\">Uložit a připojit</button></form>", buf->ssid);
        err = httpd_resp_sendstr_chunk(req, buf->line);
    } else if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, "<p class=\"note\">Síť lze změnit jen ze zařízení "
                                            "připojeného k nastavovací síti.</p>");
    }
    if (err == ESP_OK) {
        err = httpd_resp_sendstr_chunk(req, "<p><a href=\"" NETWORK_SETUP_PATH "\">Obnovit stav</a></p>");
    }
    if (err == ESP_OK) {
        err = send_end(req);
    }
    free(buf);
    return err;
}

static const char *form_error_text(network_form_err_t err)
{
    switch (err) {
    case NETWORK_FORM_ERR_TOO_LONG:
        return "Formulář je příliš dlouhý.";
    case NETWORK_FORM_ERR_MISSING:
        return "Chybí název sítě nebo heslo.";
    case NETWORK_FORM_ERR_DUPLICATE:
        return "Pole formuláře je uvedeno dvakrát.";
    case NETWORK_FORM_ERR_SSID:
        return "Název sítě musí mít 1 až 32 bajtů a nesmí obsahovat řídicí znaky.";
    case NETWORK_FORM_ERR_PASSWORD:
        return "Heslo musí mít 8 až 63 znaků bez diakritiky. U otevřené sítě nechte heslo prázdné.";
    case NETWORK_FORM_ERR_SYNTAX:
    default:
        return "Formulář má chybný formát.";
    }
}

static bool form_content_type(httpd_req_t *req)
{
    char type[64];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK) {
        return false;
    }
    size_t n = strlen(FORM_CONTENT_TYPE);
    return strncasecmp(type, FORM_CONTENT_TYPE, n) == 0 &&
           (type[n] == '\0' || type[n] == ';' || type[n] == ' ');
}

static bool origin_ok(httpd_req_t *req, uint32_t ap_ip)
{
    char origin[48];
    size_t len = httpd_req_get_hdr_value_len(req, "Origin");
    if (len == 0) {
        return network_origin_allowed(NULL, ap_ip);
    }
    if (len >= sizeof(origin) || httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) != ESP_OK) {
        return false;
    }
    return network_origin_allowed(origin, ap_ip);
}

/* Reads the whole body; false on a socket error or timeout. */
static bool read_body(httpd_req_t *req, char *body, size_t len)
{
    size_t got = 0;
    int timeouts = 0;
    while (got < len) {
        int r = httpd_req_recv(req, body + got, len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= 3) {
            continue;
        }
        if (r <= 0) {
            return false;
        }
        got += (size_t)r;
    }
    body[got] = '\0';
    return true;
}

static esp_err_t send_saved(httpd_req_t *req, post_buf_t *buf)
{
    esp_err_t err = send_head(req, "200 OK", true);
    if (err == ESP_OK) {
        snprintf(buf->line, sizeof(buf->line),
                 "<h2>Údaje uloženy</h2><p>Alzák se připojuje k síti „%s“. "
                 "Stránka se za chvíli obnoví a ukáže výsledek.</p>"
                 "<p class=\"note\">Když se připojení nepodaří, nastavovací síť zůstane zapnutá "
                 "a údaje můžete opravit. Po úspěšném připojení se za %u min vypne.</p>",
                 buf->ssid_html, (unsigned)((NETWORK_AP_LINGER_S + 59) / 60));
        err = httpd_resp_sendstr_chunk(req, buf->line);
    }
    if (err == ESP_OK) {
        err = send_end(req);
    }
    return err;
}

/* Reads, validates and stores the credentials; buf is cleared by the caller. */
static esp_err_t store_credentials(httpd_req_t *req, post_buf_t *buf)
{
    if (!read_body(req, buf->body, req->content_len)) {
        return ESP_FAIL; /* closes the connection */
    }
    network_form_err_t ferr = network_form_parse(buf->body, req->content_len, &buf->creds);
    if (ferr != NETWORK_FORM_OK) {
        return send_message(req, "400 Bad Request", "Údaje nelze uložit", form_error_text(ferr));
    }
    memcpy(buf->stored.ssid, buf->creds.ssid, sizeof(buf->creds.ssid));
    memcpy(buf->stored.password, buf->creds.password, sizeof(buf->creds.password));
    esp_err_t err = storage_wifi_set(&buf->stored);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "storing the credentials failed: %s", esp_err_to_name(err));
        return send_message(req, "500 Internal Server Error", "Údaje nelze uložit",
                            "Zápis do paměti selhal. Zkuste to prosím znovu.");
    }
    network_html_escape(buf->creds.ssid, buf->ssid_html, sizeof(buf->ssid_html));
    esp_err_t result = send_saved(req, buf);
    /* Answer first: the reconnect may move the access point to the router's channel. */
    err = network_priv_credentials_saved();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "reconnect not started: %s", esp_err_to_name(err));
    }
    return result;
}

static esp_err_t setup_post(httpd_req_t *req)
{
    uint32_t ap_ip = 0;
    if (!request_via_ap(req, &ap_ip) || !origin_ok(req, ap_ip)) {
        return send_message(req, "403 Forbidden", "Přístup odepřen",
                            "Síť lze změnit jen ze zařízení připojeného k nastavovací síti.");
    }
    if (!form_content_type(req)) {
        return send_message(req, "415 Unsupported Media Type", "Chybný požadavek",
                            "Očekávám odeslaný formulář.");
    }
    if (req->content_len > NETWORK_FORM_MAX_BODY) {
        return send_message(req, "413 Content Too Large", "Chybný požadavek",
                            form_error_text(NETWORK_FORM_ERR_TOO_LONG));
    }
    post_buf_t *buf = calloc(1, sizeof(*buf));
    if (buf == NULL) {
        return httpd_resp_send_500(req);
    }
    esp_err_t result = store_credentials(req, buf);
    network_secure_zero(buf, sizeof(*buf));
    free(buf);
    return result;
}

esp_err_t network_register_http(httpd_handle_t server)
{
    static const httpd_uri_t get_uri = {
        .uri = NETWORK_SETUP_PATH, .method = HTTP_GET, .handler = setup_get, .user_ctx = NULL};
    static const httpd_uri_t post_uri = {
        .uri = NETWORK_SETUP_PATH, .method = HTTP_POST, .handler = setup_post, .user_ctx = NULL};
    if (server == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = httpd_register_uri_handler(server, &get_uri);
    if (err == ESP_OK) {
        err = httpd_register_uri_handler(server, &post_uri);
    }
    return err;
}
