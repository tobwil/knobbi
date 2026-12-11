// Wi-Fi for standalone use: setup hotspot + web form, SNTP, mDNS, knobd over TCP, ntfy on the board.
#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "lwip/sockets.h"
#include "lwip/netdb.h"

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "energy.h"
#include "mdns.h"
#include "settings.h"
#include "ui.h"
#include "usb.h"
#include "widget.h"
#include "display.h"
#include "proto.h"
#include "hosts.h"
#include "battery.h"
#include "ble.h"
#include "lvgl.h"
#include "esp_heap_caps.h"

static const char *TAG = "net";

#define BIT_ONLINE BIT0
#define PROTO_LINE_MAX 8192

static QueueHandle_t s_rx;
static EventGroupHandle_t s_events;
static volatile net_state_t s_state = NET_OFF;
static char s_ip[16];
static bool s_setup;
static char s_ap_ssid[24];
static char s_ap_pass[12];
static httpd_handle_t s_httpd;
static esp_timer_handle_t s_retry_timer;
static volatile int s_slot_fd[NET_SLOTS] = {-1, -1, -1};  // knobd connections, one per Mac
static bool s_sntp_started;
static volatile int s_reason;
static net_ap_t s_aps[NET_MAX_APS];
static volatile int s_n_aps;
static volatile bool s_scanning;
static esp_timer_handle_t s_scan_timer;
static int s_scan_tries;
static esp_timer_handle_t s_watch_timer;
static int s_stuck_s, s_kicks;

// A connect attempt can hang without any event (seen with a FRITZ!Box): after 45 s in
// "connecting" the attempt is restarted, after three of those Wi-Fi is restarted as a whole.
static void wifi_watch(void *arg)
{
    if (s_state != NET_CONNECTING || s_scanning || !SETTINGS.wifi_ssid[0]) {
        s_stuck_s = 0;
        if (s_state == NET_ONLINE) {
            s_kicks = 0;
        }
        return;
    }
    s_stuck_s += 15;
    if (s_stuck_s < 45) {
        return;
    }
    s_stuck_s = 0;
    if (++s_kicks % 4 == 0) {
        ESP_LOGW(TAG, "Wi-Fi stuck, restarting it");
        esp_wifi_stop();
        esp_wifi_start();  // STA_START connects again
    } else {
        ESP_LOGW(TAG, "Wi-Fi connect stuck, trying again");
        esp_wifi_disconnect();
        esp_wifi_connect();
    }
}

net_state_t net_state(void) { return s_state; }
const char *net_ip(void) { return s_ip; }
const char *net_ssid(void) { return SETTINGS.wifi_ssid; }
int net_last_reason(void) { return s_reason; }
bool net_setup_active(void) { return s_setup; }
const char *net_setup_ssid(void) { return s_ap_ssid; }
const char *net_setup_password(void) { return s_ap_pass; }
bool net_client_connected(void)
{
    for (int i = 0; i < NET_SLOTS; i++) {
        if (s_slot_fd[i] >= 0) {
            return true;
        }
    }
    return false;
}

static void push_from(int host, const char *line, uint8_t event)
{
    usb_rx_item_t item = {.line = line ? strdup(line) : NULL, .host = (int8_t)host, .event = event};
    if (line && !item.line) {
        return;
    }
    if (xQueueSend(s_rx, &item, 0) != pdTRUE) {
        free(item.line);
    }
}

static void push_line(const char *line) { push_from(HOST_SELF, line, RX_LINE); }  // the board's own messages

static void push_json(cJSON *msg)
{
    char *text = cJSON_PrintUnformatted(msg);
    if (text) {
        push_line(text);
        cJSON_free(text);
    }
    cJSON_Delete(msg);
}

// ---- Wi-Fi ------------------------------------------------------------------------

static void retry_connect(void *arg) { esp_wifi_connect(); }

// ---- scan (settings page) ---------------------------------------------------------

bool net_scan_running(void) { return s_scanning; }
int net_scan_count(void) { return s_n_aps; }
const net_ap_t *net_scan_ap(int i) { return i >= 0 && i < s_n_aps ? &s_aps[i] : NULL; }

static void scan_try(void *arg)
{
    wifi_scan_config_t cfg = {.show_hidden = false};
    if (esp_wifi_scan_start(&cfg, false) == ESP_OK) {
        return;  // WIFI_EVENT_SCAN_DONE follows
    }
    if (++s_scan_tries < 6) {  // the station may still be busy leaving a connect attempt
        esp_timer_start_once(s_scan_timer, 500 * 1000);
    } else {
        s_scanning = false;
        ui_changed();
    }
}

void net_scan_start(void)
{
    if (s_scanning) {
        return;
    }
    s_scanning = true;
    s_scan_tries = 0;
    esp_timer_stop(s_retry_timer);  // a connect attempt in progress blocks scanning
    if (s_state == NET_CONNECTING) {
        esp_wifi_disconnect();
    }
    esp_timer_start_once(s_scan_timer, 100 * 1000);
    ui_changed();
}

static void scan_done(void)
{
    uint16_t n = 32;
    wifi_ap_record_t *recs = calloc(n, sizeof *recs);
    int count = 0;
    if (recs && esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
        for (int i = 0; i < n && count < NET_MAX_APS; i++) {  // sorted by signal already
            const char *ssid = (const char *)recs[i].ssid;
            bool dup = !ssid[0];
            for (int k = 0; k < count && !dup; k++) {
                dup = strcmp(s_aps[k].ssid, ssid) == 0;
            }
            if (!dup) {
                snprintf(s_aps[count].ssid, sizeof s_aps[count].ssid, "%s", ssid);
                s_aps[count].rssi = recs[i].rssi;
                s_aps[count].open = recs[i].authmode == WIFI_AUTH_OPEN;
                count++;
            }
        }
    } else {
        esp_wifi_clear_ap_list();
    }
    free(recs);
    s_n_aps = count;
    s_scanning = false;
    if (SETTINGS.wifi_ssid[0] && s_state != NET_ONLINE) {
        s_state = NET_CONNECTING;
        esp_wifi_connect();
    }
    ui_changed();
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (SETTINGS.wifi_ssid[0]) {
            s_state = NET_CONNECTING;
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        scan_done();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *ev = data;
        if (ev->reason != WIFI_REASON_ASSOC_LEAVE) {  // ASSOC_LEAVE: we disconnected ourselves
            s_reason = ev->reason;
        }
        xEventGroupClearBits(s_events, BIT_ONLINE);
        if (SETTINGS.wifi_ssid[0] && !s_scanning) {  // a scan resumes connecting when done
            s_state = NET_CONNECTING;
            esp_timer_stop(s_retry_timer);
            esp_timer_start_once(s_retry_timer, 5 * 1000 * 1000);
        }
        s_ip[0] = '\0';
        push_line("{\"t\":\"wifi_status\"}");  // tell knobd from the protocol task
        ui_changed();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        snprintf(s_ip, sizeof s_ip, IPSTR, IP2STR(&ev->ip_info.ip));
        s_state = NET_ONLINE;
        s_reason = 0;
        xEventGroupSetBits(s_events, BIT_ONLINE);
        push_line("{\"t\":\"wifi_status\"}");
        ESP_LOGI(TAG, "online as %s", s_ip);
        if (!s_sntp_started) {
            esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_netif_sntp_init(&cfg);
            s_sntp_started = true;
        }
        ui_changed();
    }
}

// ---- setup hotspot and web form -----------------------------------------------------

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') {
            *o++ = ' ';
        } else if (*s == '%' && s[1] && s[2]) {
            char hex[3] = {s[1], s[2], 0};
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = '\0';
}

static void html_escape(httpd_req_t *req, const char *s)
{
    for (; *s; s++) {
        switch (*s) {
        case '<': httpd_resp_sendstr_chunk(req, "&lt;"); break;
        case '>': httpd_resp_sendstr_chunk(req, "&gt;"); break;
        case '&': httpd_resp_sendstr_chunk(req, "&amp;"); break;
        case '"': httpd_resp_sendstr_chunk(req, "&quot;"); break;
        default: {
            char c[2] = {*s, 0};
            httpd_resp_sendstr_chunk(req, c);
        }
        }
    }
}

static void field(httpd_req_t *req, const char *label, const char *name, const char *value, const char *type,
                  const char *hint)
{
    char buf[256];
    snprintf(buf, sizeof buf, "<label>%s<input name=\"%s\" type=\"%s\" value=\"", label, name, type);
    httpd_resp_sendstr_chunk(req, buf);
    html_escape(req, value);
    snprintf(buf, sizeof buf, "\" autocomplete=\"off\"></label><small>%s</small>", hint);
    httpd_resp_sendstr_chunk(req, buf);
}

static void restart_cb(void *arg) { esp_restart(); }

// ---- widgets page (any time the board is on a network; changes need the pairing code) ----

#define FORM_MAX (24 * 1024)

static const char *jstr(const cJSON *o, const char *k, const char *fallback);

#define PAGE_STYLE \
    "<!DOCTYPE html><html lang=de><meta name=viewport content='width=device-width,initial-scale=1'>" \
    "<title>Knobbi</title><style>body{font:16px system-ui;margin:0;background:#d5dbe0;color:#111}" \
    "main{max-width:520px;margin:auto;padding:20px}h1{font-size:30px;margin:8px 0}h2{font-size:19px;margin:22px 0 8px}" \
    ".card{background:#fff;border-radius:14px;padding:14px 16px;margin:8px 0}" \
    ".row{display:flex;align-items:center;gap:10px}.row b{flex:1}.err{color:#c00038}small{color:#4d565e}" \
    "textarea,input{font:14px ui-monospace,monospace;width:100%;box-sizing:border-box;padding:10px;" \
    "border:1px solid #9aa3ab;border-radius:8px}textarea{height:220px}label{display:grid;gap:4px;font-weight:600;margin-top:10px}" \
    "button{font:600 15px system-ui;padding:10px 14px;border:0;border-radius:10px;background:#111;color:#fff}" \
    "button.ghost{background:#e4e8eb;color:#111}</style><main>"
static const char *PAGE_HEAD = PAGE_STYLE "<h1>Knobbi</h1>";
static const char *ENERGY_HEAD = PAGE_STYLE "<h1>Energie</h1>";

static char *read_body(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > FORM_MAX) {
        return NULL;
    }
    char *body = heap_caps_malloc(req->content_len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) {
        return NULL;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) {
            free(body);
            return NULL;
        }
        got += (size_t)n;
    }
    body[got] = '\0';
    return body;
}

static bool form_value(const char *body, const char *key, char *out, size_t size)
{
    if (httpd_query_key_value(body, key, out, size) != ESP_OK) {
        out[0] = '\0';
        return false;
    }
    url_decode(out);
    return true;
}

static bool code_ok(const char *body)
{
    char code[16];
    form_value(body, "code", code, sizeof code);
    for (char *c = code; *c; c++) {  // allow "12345678" and spaces
        if (*c == ' ') {
            memmove(c, c + 1, strlen(c));
        }
    }
    char want[16], *o = want;
    for (const char *c = SETTINGS.pair_code; *c && o < want + sizeof want - 1; c++) {
        if (*c != '-') {
            *o++ = *c;
        }
    }
    *o = '\0';
    char given[16];
    o = given;
    for (const char *c = code; *c && o < given + sizeof given - 1; c++) {
        if (*c != '-') {
            *o++ = *c;
        }
    }
    *o = '\0';
    bool ok = want[0] && strcmp(want, given) == 0;
    if (!ok) {
        vTaskDelay(pdMS_TO_TICKS(1500));  // slows down guessing
    }
    return ok;
}

static esp_err_t result_page(httpd_req_t *req, bool ok, const char *msg)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, PAGE_HEAD);
    httpd_resp_sendstr_chunk(req, ok ? "<div class=card><b>" : "<div class='card err'><b>");
    html_escape(req, msg);
    httpd_resp_sendstr_chunk(req, "</b></div><p><a href=/widgets>Zurück zu den Widgets</a></p></main></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static void energy_value(httpd_req_t *req, const cJSON *j, const char *key, const char *label)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, key);
    char buf[96];
    if (cJSON_IsNumber(v)) {
        snprintf(buf, sizeof buf, "<div class=row><b>%s</b>%.0f W</div>", label, v->valuedouble);
    } else {
        snprintf(buf, sizeof buf, "<div class=row><b>%s</b>–</div>", label);
    }
    httpd_resp_sendstr_chunk(req, buf);
}

static esp_err_t energy_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, ENERGY_HEAD);
    energy_cfg_t c;
    energy_get_cfg(&c);
    cJSON *j = energy_status_json();
    httpd_resp_sendstr_chunk(req, "<h2>Energie, jetzt</h2><div class=card>");
    energy_value(req, j, "pv", "PV");
    energy_value(req, j, "haus", "Haus");
    energy_value(req, j, "netz", "Netz (+ Einspeisung, − Bezug)");
    energy_value(req, j, "akku", "Akku (+ entlädt, − lädt)");
    const cJSON *w = cJSON_GetObjectItemCaseSensitive(j, "wallbox");
    char buf[160];
    if (w) {
        snprintf(buf, sizeof buf, "<div class=row><b>Wallbox</b>%s · %.0f W · %d-phasig · %.0f A</div>",
                 jstr(w, "text", ""), cJSON_GetObjectItemCaseSensitive(w, "leistung")->valuedouble,
                 cJSON_GetObjectItemCaseSensitive(w, "phasen")->valueint,
                 cJSON_GetObjectItemCaseSensitive(w, "ampere")->valuedouble);
        httpd_resp_sendstr_chunk(req, buf);
    }
    const char *err = jstr(j, "fehler", "");
    if (err[0]) {
        httpd_resp_sendstr_chunk(req, "<small class=err>");
        html_escape(req, err);
        httpd_resp_sendstr_chunk(req, "</small>");
    }
    cJSON_Delete(j);
    httpd_resp_sendstr_chunk(req,
        "</div><small>Als JSON: <a href=/api/energie>/api/energie</a>. Die Widgets PV und Wallbox zeigen die Werte "
        "auf dem Knobbi. Der Knobbi liest nur, er schaltet und regelt nichts.</small>"
        "<h2>Geräte im Heimnetz</h2><form class=card method=post action=/energie/save>");
    field(req, "Wechselrichter 1 (mit Akku und Zähler)", "wr1", c.wr1, "text",
          "IP-Adresse des Sungrow-Wechselrichters, Modbus TCP Port 502 (anderer Port: 192.168.1.5:1502)");
    field(req, "Wechselrichter 2", "wr2", c.wr2, "text", "nur PV; leer lassen, wenn es keinen gibt");
    field(req, "go-e Wallbox", "goe", c.goe, "text", "IP-Adresse; die lokale HTTP-API v2 muss in der go-e App an sein");
    snprintf(buf, sizeof buf, "%d", c.unit);
    field(req, "Modbus Unit-ID", "unit", buf, "number", "meist 1");
    field(req, "Kopplungscode", "code", "", "text", "steht am Knobbi unter Einstellungen → Info");
    httpd_resp_sendstr_chunk(req, "<p><button>Speichern</button></p></form></main></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t energy_save(httpd_req_t *req)
{
    char *body = read_body(req);
    if (!body) {
        return result_page(req, false, "Das Formular ist leer oder zu groß.");
    }
    bool ok = code_ok(body);
    const char *msg = "Falscher Kopplungscode.";
    if (ok) {
        energy_cfg_t c = {0};
        char unit[8];
        form_value(body, "wr1", c.wr1, sizeof c.wr1);
        form_value(body, "wr2", c.wr2, sizeof c.wr2);
        form_value(body, "goe", c.goe, sizeof c.goe);
        form_value(body, "unit", unit, sizeof unit);
        c.unit = atoi(unit) >= 0 && atoi(unit) <= 247 && unit[0] ? atoi(unit) : 1;
        ok = energy_set_cfg(&c) == ESP_OK;
        msg = ok ? "Gespeichert. Die ersten Werte kommen in wenigen Sekunden." : "Speichern ging nicht.";
    }
    free(body);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, ENERGY_HEAD);
    httpd_resp_sendstr_chunk(req, ok ? "<div class=card><b>" : "<div class='card err'><b>");
    html_escape(req, msg);
    httpd_resp_sendstr_chunk(req, "</b></div><p><a href=/energie>Zurück</a></p></main></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t energy_api(httpd_req_t *req)
{
    cJSON *j = energy_status_json();
    char *text = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t err = httpd_resp_sendstr(req, text ? text : "{}");
    cJSON_free(text);
    return err;
}

// ---- web app and its JSON API (http://knobbi.local) -------------------------------------
// The app (firmware/web/app.html) and the widget editor are built into the firmware, gzipped.
// Everything but /api/info needs a login with the pairing code; the board then sets a session
// cookie that lasts until a new pairing code. POSTs need the header X-Knobbi (no cross-site forms).

extern const uint8_t app_html_gz_start[] asm("_binary_app_html_gz_start");
extern const uint8_t app_html_gz_end[] asm("_binary_app_html_gz_end");
extern const uint8_t editor_html_gz_start[] asm("_binary_editor_html_gz_start");
extern const uint8_t editor_html_gz_end[] asm("_binary_editor_html_gz_end");

static esp_err_t send_gz(httpd_req_t *req, const uint8_t *start, const uint8_t *end)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, (const char *)start, end - start);
}

extern const uint8_t knobd_tar_gz_start[] asm("_binary_knobd_tar_gz_start");
extern const uint8_t knobd_tar_gz_end[] asm("_binary_knobd_tar_gz_end");
extern const uint8_t install_sh_start[] asm("_binary_install_sh_start");
extern const uint8_t install_sh_end[] asm("_binary_install_sh_end");

// knobd for another Mac: curl -fsSL http://knobbi.local/install.sh | bash (no login: nothing secret)
static esp_err_t install_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/x-shellscript; charset=utf-8");
    return httpd_resp_send(req, (const char *)install_sh_start, install_sh_end - install_sh_start);
}

static esp_err_t knobd_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/gzip");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=knobd.tar.gz");
    return httpd_resp_send(req, (const char *)knobd_tar_gz_start, knobd_tar_gz_end - knobd_tar_gz_start);
}

static esp_err_t app_get(httpd_req_t *req) { return send_gz(req, app_html_gz_start, app_html_gz_end); }
static esp_err_t editor_get(httpd_req_t *req) { return send_gz(req, editor_html_gz_start, editor_html_gz_end); }

static esp_err_t send_json(httpd_req_t *req, int status, cJSON *j)
{
    char *text = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    httpd_resp_set_status(req, status == 200 ? "200 OK" : status == 400 ? "400 Bad Request" : status == 401 ? "401 Unauthorized"
                               : status == 403 ? "403 Forbidden" : status == 404 ? "404 Not Found" : "500 Internal Server Error");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, text ? text : "{}");
    cJSON_free(text);
    return err;
}

static esp_err_t json_msg(httpd_req_t *req, int status, const char *error)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", status == 200);
    if (error) {
        cJSON_AddStringToObject(j, "error", error);
    }
    return send_json(req, status, j);
}

static bool authed(httpd_req_t *req)
{
    char cookie[256], want[48];
    if (!SETTINGS.web_token[0] || httpd_req_get_hdr_value_str(req, "Cookie", cookie, sizeof cookie) != ESP_OK) {
        return false;
    }
    snprintf(want, sizeof want, "knobbi=%s", SETTINGS.web_token);
    for (const char *p = strstr(cookie, want); p; p = strstr(p + 1, want)) {
        char after = p[strlen(want)];
        if ((p == cookie || p[-1] == ' ' || p[-1] == ';') && (after == '\0' || after == ';')) {
            return true;
        }
    }
    return false;
}

static cJSON *info_json(httpd_req_t *req)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "fw", FIRMWARE_VERSION);
    cJSON_AddBoolToObject(j, "auth", authed(req));
    cJSON_AddStringToObject(j, "wifi", s_state == NET_ONLINE ? "online" : s_state == NET_CONNECTING ? "connecting" : "off");
    cJSON_AddStringToObject(j, "ssid", SETTINGS.wifi_ssid);
    cJSON_AddStringToObject(j, "ip", s_ip);
    cJSON_AddBoolToObject(j, "hotspot", s_setup);
    cJSON_AddBoolToObject(j, "usb", usb_host_connected());
    cJSON_AddNumberToObject(j, "heap_internal", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(j, "heap_internal_min", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cJSON *bat = cJSON_AddObjectToObject(j, "battery");
    cJSON_AddNumberToObject(bat, "mv", battery_mv());
    cJSON_AddNumberToObject(bat, "percent", battery_percent());
    cJSON_AddBoolToObject(bat, "external", battery_external());
    cJSON_AddNumberToObject(j, "macs", hosts_count());
    cJSON *bt = cJSON_AddObjectToObject(j, "bt");
    cJSON_AddBoolToObject(bt, "on", SETTINGS.bt_on);
    cJSON_AddBoolToObject(bt, "ready", ble_ready());
    cJSON_AddBoolToObject(bt, "advertising", ble_advertising());
    cJSON_AddBoolToObject(bt, "connected", ble_connected());
    cJSON_AddNumberToObject(bt, "paired", ble_bond_count());
    cJSON_AddNumberToObject(bt, "pairing_s", ble_pair_seconds_left());
    cJSON_AddNumberToObject(j, "max_widgets", MAX_WIDGETS);
    return j;
}

static esp_err_t api_login(httpd_req_t *req, const cJSON *body)
{
    char form[48];
    snprintf(form, sizeof form, "code=%s", jstr(body, "code", ""));
    if (!code_ok(form)) {
        return json_msg(req, 403, "Kopplungscode falsch");
    }
    if (!SETTINGS.web_token[0]) {
        uint8_t r[16];
        esp_fill_random(r, sizeof r);
        for (int i = 0; i < 16; i++) {
            snprintf(SETTINGS.web_token + 2 * i, 3, "%02x", r[i]);
        }
        settings_save();
    }
    char cookie[112];
    snprintf(cookie, sizeof cookie, "knobbi=%s; Path=/; Max-Age=31536000; SameSite=Strict; HttpOnly", SETTINGS.web_token);
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    return send_json(req, 200, info_json(req));
}

static cJSON *settings_json(void)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddNumberToObject(j, "brightness", SETTINGS.brightness);
    cJSON_AddNumberToObject(j, "standby_min", SETTINGS.standby_min);
    cJSON_AddBoolToObject(j, "haptics", SETTINGS.haptics);
    cJSON_AddStringToObject(j, "tz", SETTINGS.tz);
    cJSON_AddStringToObject(j, "ntfy_server", SETTINGS.ntfy_server);
    cJSON_AddStringToObject(j, "ntfy_topic", SETTINGS.ntfy_topic);
    cJSON_AddBoolToObject(j, "ntfy_token_set", SETTINGS.ntfy_token[0] != '\0');
    cJSON_AddStringToObject(j, "pair_code", SETTINGS.pair_code);
    return j;
}

static bool take_str(const cJSON *body, const char *key, char *dst, size_t size)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(body, key);
    if (!cJSON_IsString(v) || strlen(v->valuestring) >= size || strcmp(dst, v->valuestring) == 0) {
        return false;
    }
    snprintf(dst, size, "%s", v->valuestring);
    return true;
}

static esp_err_t api_settings_post(httpd_req_t *req, const cJSON *body)
{
    const cJSON *v;
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(body, "brightness"))) {
        SETTINGS.brightness = v->valueint < 5 ? 5 : v->valueint > 100 ? 100 : v->valueint;
        display_set_backlight(SETTINGS.brightness);
    }
    if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(body, "standby_min"))) {
        SETTINGS.standby_min = v->valueint < 0 ? 0 : v->valueint > 240 ? 240 : v->valueint;
    }
    if (cJSON_IsBool(v = cJSON_GetObjectItemCaseSensitive(body, "haptics"))) {
        SETTINGS.haptics = cJSON_IsTrue(v);
    }
    if (take_str(body, "tz", SETTINGS.tz, sizeof SETTINGS.tz)) {
        setenv("TZ", SETTINGS.tz, 1);
        tzset();
        ui_changed();
    }
    bool restart = take_str(body, "ntfy_server", SETTINGS.ntfy_server, sizeof SETTINGS.ntfy_server);
    restart |= take_str(body, "ntfy_topic", SETTINGS.ntfy_topic, sizeof SETTINGS.ntfy_topic);
    const cJSON *tok = cJSON_GetObjectItemCaseSensitive(body, "ntfy_token");
    if (cJSON_IsString(tok) && tok->valuestring[0]) {  // empty keeps the stored token
        restart |= take_str(body, "ntfy_token", SETTINGS.ntfy_token, sizeof SETTINGS.ntfy_token);
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "ntfy_token_clear")) && SETTINGS.ntfy_token[0]) {
        SETTINGS.ntfy_token[0] = '\0';
        restart = true;
    }
    settings_save();
    ui_changed();
    cJSON *j = settings_json();
    cJSON_AddBoolToObject(j, "restart", restart);
    if (restart) {  // the ntfy subscription starts with the new values
        const esp_timer_create_args_t args = {.callback = restart_cb, .name = "restart"};
        esp_timer_handle_t t;
        esp_timer_create(&args, &t);
        esp_timer_start_once(t, 1500 * 1000);
    }
    return send_json(req, 200, j);
}

// Joining another network from the web app: answer first, switch a moment later.
static char s_new_ssid[33], s_new_pass[65];
static void wifi_switch_cb(void *arg) { net_set_wifi(s_new_ssid, s_new_pass); }

static esp_err_t api_wifi_post(httpd_req_t *req, const cJSON *body)
{
    const char *ssid = jstr(body, "ssid", ""), *pass = jstr(body, "pass", "");
    size_t pl = strlen(pass);
    if (!ssid[0] || strlen(ssid) > 32 || pl > 64 || (pl > 0 && pl < 8)) {
        return json_msg(req, 400, "Netzname fehlt, oder das Passwort hat nicht 8 bis 64 Zeichen");
    }
    snprintf(s_new_ssid, sizeof s_new_ssid, "%s", ssid);
    snprintf(s_new_pass, sizeof s_new_pass, "%s", pass);
    static esp_timer_handle_t t;
    if (!t) {
        const esp_timer_create_args_t args = {.callback = wifi_switch_cb, .name = "wifi_switch"};
        esp_timer_create(&args, &t);
    }
    esp_timer_stop(t);
    esp_timer_start_once(t, 800 * 1000);
    return json_msg(req, 200, NULL);
}

static cJSON *scan_json(void)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "running", s_scanning);
    cJSON *arr = cJSON_AddArrayToObject(j, "aps");
    for (int i = 0; i < s_n_aps; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", s_aps[i].ssid);
        cJSON_AddNumberToObject(o, "rssi", s_aps[i].rssi);
        cJSON_AddBoolToObject(o, "open", s_aps[i].open);
        cJSON_AddItemToArray(arr, o);
    }
    return j;
}

// The display as a 24-bit BMP (knobctl screenshot), with a token from proto_send_shot_token.
static esp_err_t screenshot_get(httpd_req_t *req)
{
    char query[64] = "", token[24] = "";
    httpd_req_get_url_query_str(req, query, sizeof query);
    httpd_query_key_value(query, "token", token, sizeof token);
    if (!proto_shot_token_ok(token)) {
        return json_msg(req, 403, "Token fehlt oder ist abgelaufen (knobctl screenshot holt eins per USB)");
    }
    ui_lock();
    lv_draw_buf_t *snap = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    ui_unlock();
    if (!snap) {
        return json_msg(req, 500, "kein Speicher für den Screenshot");
    }
    int w = snap->header.w, h = snap->header.h, row_bytes = w * 3, pad = (4 - row_bytes % 4) % 4;
    uint32_t size = 54 + (uint32_t)(row_bytes + pad) * h;
    uint8_t hdr[54] = {'B', 'M'};
    hdr[2] = size, hdr[3] = size >> 8, hdr[4] = size >> 16, hdr[5] = size >> 24;
    hdr[10] = 54, hdr[14] = 40;
    hdr[18] = w, hdr[19] = w >> 8, hdr[22] = h, hdr[23] = h >> 8;
    hdr[26] = 1, hdr[28] = 24;
    httpd_resp_set_type(req, "image/bmp");
    httpd_resp_send_chunk(req, (const char *)hdr, sizeof hdr);
    uint8_t *line = malloc(row_bytes + pad);
    for (int y = h - 1; line && y >= 0; y--) {  // BMP rows go bottom up
        const uint16_t *src = (const uint16_t *)(snap->data + y * snap->header.stride);
        for (int x = 0; x < w; x++) {
            uint16_t p = src[x];
            line[x * 3] = (uint8_t)((p & 0x1F) << 3);
            line[x * 3 + 1] = (uint8_t)(((p >> 5) & 0x3F) << 2);
            line[x * 3 + 2] = (uint8_t)((p >> 11) << 3);
        }
        memset(line + row_bytes, 0, pad);
        httpd_resp_send_chunk(req, (const char *)line, row_bytes + pad);
    }
    free(line);
    lv_draw_buf_destroy(snap);
    return httpd_resp_send_chunk(req, NULL, 0);
}

static void uri_path(httpd_req_t *req, char *out, size_t size)
{
    snprintf(out, size, "%s", req->uri);
    char *q = strchr(out, '?');
    if (q) {
        *q = '\0';
    }
}

static esp_err_t api_get(httpd_req_t *req)
{
    char path[48];
    uri_path(req, path, sizeof path);
    if (!strcmp(path, "/api/info")) {
        return send_json(req, 200, info_json(req));
    }
    if (!strcmp(path, "/api/energie")) {
        return energy_api(req);
    }
    if (!strcmp(path, "/api/screenshot")) {
        return screenshot_get(req);
    }
    if (!authed(req)) {
        return json_msg(req, 401, "Bitte mit dem Kopplungscode anmelden");
    }
    if (!strcmp(path, "/api/widgets")) {
        cJSON *j = cJSON_CreateObject();
        ui_lock();
        cJSON_AddItemToObject(j, "widgets", widget_list_json());
        ui_unlock();
        cJSON_AddNumberToObject(j, "max", MAX_WIDGETS);
        return send_json(req, 200, j);
    }
    if (!strcmp(path, "/api/widget")) {
        char query[64] = "", id[24] = "";
        httpd_req_get_url_query_str(req, query, sizeof query);
        httpd_query_key_value(query, "id", id, sizeof id);
        ui_lock();
        cJSON *spec = widget_spec_json(id);
        ui_unlock();
        return spec ? send_json(req, 200, spec) : json_msg(req, 404, "Kein Widget mit dieser id");
    }
    if (!strcmp(path, "/api/settings")) {
        return send_json(req, 200, settings_json());
    }
    if (!strcmp(path, "/api/energie/scan")) {
        char query[32] = "";
        httpd_req_get_url_query_str(req, query, sizeof query);
        if (strstr(query, "start=1")) {
            energy_scan_start();
        }
        return send_json(req, 200, energy_scan_json());
    }
    if (!strcmp(path, "/api/energie/config")) {
        energy_cfg_t c;
        energy_get_cfg(&c);
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "wr1", c.wr1);
        cJSON_AddStringToObject(j, "wr2", c.wr2);
        cJSON_AddStringToObject(j, "goe", c.goe);
        cJSON_AddNumberToObject(j, "unit", c.unit);
        return send_json(req, 200, j);
    }
    if (!strcmp(path, "/api/scan")) {
        char query[32] = "";
        httpd_req_get_url_query_str(req, query, sizeof query);
        if (strstr(query, "start=1") && !s_scanning) {
            net_scan_start();
        }
        return send_json(req, 200, scan_json());
    }
    return json_msg(req, 404, "Unbekannte Adresse");
}

static esp_err_t api_post(httpd_req_t *req)
{
    char hdr[8], path[48];
    if (httpd_req_get_hdr_value_str(req, "X-Knobbi", hdr, sizeof hdr) != ESP_OK) {
        return json_msg(req, 403, "Header X-Knobbi fehlt");
    }
    uri_path(req, path, sizeof path);
    char *text = read_body(req);
    cJSON *body = text ? cJSON_Parse(text) : NULL;
    esp_err_t err;
    if (!strcmp(path, "/api/login")) {
        err = api_login(req, body);
    } else if (!authed(req)) {
        err = json_msg(req, 401, "Bitte mit dem Kopplungscode anmelden");
    } else if (!strcmp(path, "/api/logout")) {
        httpd_resp_set_hdr(req, "Set-Cookie", "knobbi=; Path=/; Max-Age=0; SameSite=Strict; HttpOnly");
        err = json_msg(req, 200, NULL);
    } else if (!body) {
        err = json_msg(req, 400, "Kein gültiges JSON");
    } else if (!strcmp(path, "/api/widget")) {
        char why[96] = "";
        ui_lock();
        bool ok = widget_install(text, why, sizeof why);
        ui_unlock();
        err = json_msg(req, ok ? 200 : 400, ok ? NULL : why);
    } else if (!strcmp(path, "/api/widget/remove")) {
        ui_lock();
        bool ok = widget_remove(jstr(body, "id", ""));
        ui_unlock();
        err = json_msg(req, ok ? 200 : 404, ok ? NULL : "Kein Widget mit dieser id");
    } else if (!strcmp(path, "/api/widget/enable")) {
        ui_lock();
        bool ok = widget_set_enabled(jstr(body, "id", ""), cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "on")));
        ui_unlock();
        err = json_msg(req, ok ? 200 : 404, ok ? NULL : "Kein Widget mit dieser id");
    } else if (!strcmp(path, "/api/widget/order")) {
        ui_lock();
        widget_reorder(cJSON_GetObjectItemCaseSensitive(body, "ids"));
        ui_unlock();
        err = json_msg(req, 200, NULL);
    } else if (!strcmp(path, "/api/deck")) {  // deck editor: the profiles live in knobd on the Mac
        char *reply = proto_knobd_request(text, 4000);
        if (reply) {
            err = send_json(req, 200, cJSON_Parse(reply));
            cJSON_free(reply);
        } else {
            err = json_msg(req, 500, "knobd antwortet nicht. Läuft knobd auf dem Mac und ist der Knopf verbunden?");
        }
    } else if (!strcmp(path, "/api/settings")) {
        err = api_settings_post(req, body);
    } else if (!strcmp(path, "/api/energie/test")) {
        const cJSON *u = cJSON_GetObjectItemCaseSensitive(body, "unit");
        err = send_json(req, 200, energy_test_json(jstr(body, "kind", "wr"), jstr(body, "host", ""),
                                                   cJSON_IsNumber(u) ? u->valueint : 1));
    } else if (!strcmp(path, "/api/energie/config")) {
        energy_cfg_t c = {0};
        snprintf(c.wr1, sizeof c.wr1, "%s", jstr(body, "wr1", ""));
        snprintf(c.wr2, sizeof c.wr2, "%s", jstr(body, "wr2", ""));
        snprintf(c.goe, sizeof c.goe, "%s", jstr(body, "goe", ""));
        const cJSON *u = cJSON_GetObjectItemCaseSensitive(body, "unit");
        c.unit = cJSON_IsNumber(u) && u->valueint >= 0 && u->valueint <= 247 ? u->valueint : 1;
        err = energy_set_cfg(&c) == ESP_OK ? json_msg(req, 200, NULL) : json_msg(req, 500, "Speichern ging nicht");
    } else if (!strcmp(path, "/api/wifi")) {
        err = api_wifi_post(req, body);
    } else {
        err = json_msg(req, 404, "Unbekannte Adresse");
    }
    cJSON_Delete(body);
    free(text);
    return err;
}

// ---- firmware update over Wi-Fi (knobctl ota) -------------------------------------------

static void ota_card(const char *color, const char *title, const char *body)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "t", "notify");
    cJSON_AddStringToObject(m, "kind", "ota");
    cJSON_AddStringToObject(m, "color", color);
    cJSON_AddStringToObject(m, "cap", "Knobbi");
    cJSON_AddStringToObject(m, "title", title);
    cJSON_AddStringToObject(m, "body", body);
    cJSON_AddNumberToObject(m, "haptic", 1);
    push_json(m);
}

// POST /ota with the app image (build/knobbi.bin) as body and the pairing code in X-Knobbi-Code.
// Writes the other app slot, switches to it and restarts. The new firmware confirms itself once
// it is up (main.c); otherwise the bootloader starts the old one again.
static esp_err_t ota_post(httpd_req_t *req)
{
    char code[24] = "", form[40];
    httpd_req_get_hdr_value_str(req, "X-Knobbi-Code", code, sizeof code);
    snprintf(form, sizeof form, "code=%s", code);
    if (!code_ok(form)) {
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Kopplungscode falsch");
    }
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part || req->content_len <= 0 || req->content_len > part->size) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Firmware fehlt oder ist zu groß");
    }
    esp_ota_handle_t ota;
    if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &ota) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Update startet nicht");
    }
    ESP_LOGI(TAG, "OTA: %d bytes into %s", req->content_len, part->label);
    ota_card("blue", "Update läuft", "Neue Firmware wird geladen …");
    char *buf = malloc(4096);
    int left = req->content_len;
    bool ok = buf != NULL;
    while (ok && left > 0) {
        int n = httpd_req_recv(req, buf, left < 4096 ? left : 4096);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        ok = n > 0 && esp_ota_write(ota, buf, n) == ESP_OK;
        left -= n > 0 ? n : 0;
    }
    free(buf);
    if (!ok) {
        esp_ota_abort(ota);
        ota_card("red", "Update abgebrochen", "Die Übertragung ist abgerissen. Alte Firmware läuft weiter.");
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Übertragung abgebrochen");
    }
    if (esp_ota_end(ota) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK) {
        ota_card("red", "Update abgelehnt", "Das ist keine gültige Knobbi-Firmware.");
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Keine gültige Firmware");
    }
    httpd_resp_sendstr(req, "OK: Firmware installiert, der Knobbi startet neu.\n");
    ota_card("green", "Update installiert", "Der Knobbi startet neu.");
    const esp_timer_create_args_t args = {.callback = restart_cb, .name = "restart"};
    esp_timer_handle_t t;
    esp_timer_create(&args, &t);
    esp_timer_start_once(t, 1500 * 1000);
    return ESP_OK;
}

static void start_http(void)
{
    if (s_httpd) {
        return;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true;  // phones keep idle connections open
    cfg.max_uri_handlers = 12;
    if (httpd_start(&s_httpd, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "web server did not start");
        return;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = app_get},
        {.uri = "/widgets", .method = HTTP_GET, .handler = app_get},  // old address
        {.uri = "/editor", .method = HTTP_GET, .handler = editor_get},
        {.uri = "/install.sh", .method = HTTP_GET, .handler = install_get},
        {.uri = "/knobd.tar.gz", .method = HTTP_GET, .handler = knobd_get},
        {.uri = "/api/*", .method = HTTP_GET, .handler = api_get},
        {.uri = "/api/*", .method = HTTP_POST, .handler = api_post},
        {.uri = "/energie", .method = HTTP_GET, .handler = energy_get},
        {.uri = "/energie/save", .method = HTTP_POST, .handler = energy_save},
        {.uri = "/ota", .method = HTTP_POST, .handler = ota_post},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }
}

void net_start_setup(void)
{
    if (s_setup) {
        return;
    }
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ap_ssid, sizeof s_ap_ssid, "Knobbi-%02X%02X", mac[4], mac[5]);
    snprintf(s_ap_pass, sizeof s_ap_pass, "%08lu", (unsigned long)(esp_random() % 100000000));
    wifi_config_t ap = {.ap = {.channel = 1, .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK}};
    snprintf((char *)ap.ap.ssid, sizeof ap.ap.ssid, "%s", s_ap_ssid);
    ap.ap.ssid_len = strlen(s_ap_ssid);
    snprintf((char *)ap.ap.password, sizeof ap.ap.password, "%s", s_ap_pass);
    esp_wifi_set_mode(SETTINGS.wifi_ssid[0] ? WIFI_MODE_APSTA : WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    start_http();
    s_setup = true;
    ESP_LOGI(TAG, "setup hotspot %s", s_ap_ssid);
    ui_changed();
}

void net_set_wifi(const char *ssid, const char *pass)
{
    snprintf(SETTINGS.wifi_ssid, sizeof SETTINGS.wifi_ssid, "%s", ssid);
    snprintf(SETTINGS.wifi_pass, sizeof SETTINGS.wifi_pass, "%s", pass);
    settings_save();
    ESP_LOGI(TAG, "Wi-Fi set to \"%s\"", SETTINGS.wifi_ssid);

    esp_timer_stop(s_retry_timer);
    esp_wifi_disconnect();
    wifi_config_t sta = {0};
    snprintf((char *)sta.sta.ssid, sizeof sta.sta.ssid, "%s", SETTINGS.wifi_ssid);
    snprintf((char *)sta.sta.password, sizeof sta.sta.password, "%s", SETTINGS.wifi_pass);
    esp_wifi_set_mode(s_setup ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &sta);
    s_reason = 0;
    s_ip[0] = '\0';
    if (SETTINGS.wifi_ssid[0]) {
        s_state = NET_CONNECTING;
        esp_wifi_connect();
    } else {
        s_state = NET_OFF;
    }
    ui_changed();
}

// ---- knobd over TCP ---------------------------------------------------------------

// Up to NET_SLOTS Macs at once (hosts.c decides which one has the knob). A Mac that connects again
// (wake from sleep) gets a free slot; when all are taken, the oldest connection makes room.
static SemaphoreHandle_t s_slot_lock[NET_SLOTS];

static void close_slot(int i)
{
    xSemaphoreTake(s_slot_lock[i], portMAX_DELAY);
    int fd = s_slot_fd[i];
    s_slot_fd[i] = -1;
    xSemaphoreGive(s_slot_lock[i]);
    if (fd >= 0) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
        push_from(HOST_NET + i, NULL, RX_DOWN);
        ui_changed();
    }
}

void net_write_slot(int i, const char *line)
{
    if (i < 0 || i >= NET_SLOTS || s_slot_fd[i] < 0) {
        return;
    }
    xSemaphoreTake(s_slot_lock[i], portMAX_DELAY);
    int fd = s_slot_fd[i];
    bool failed = fd >= 0 && (send(fd, line, strlen(line), 0) < 0 || send(fd, "\n", 1, 0) < 0);
    xSemaphoreGive(s_slot_lock[i]);
    if (failed) {
        shutdown(fd, SHUT_RDWR);  // the reader notices and frees the slot
    }
}

static bool check_auth(const char *line)
{
    cJSON *j = cJSON_Parse(line);
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "t");
    const cJSON *token = cJSON_GetObjectItemCaseSensitive(j, "token");
    bool ok = cJSON_IsString(t) && strcmp(t->valuestring, "auth") == 0 && cJSON_IsString(token) &&
              strcmp(token->valuestring, SETTINGS.pair_code) == 0;
    cJSON_Delete(j);
    return ok;
}

static void keepalive(int fd)
{
    int yes = 1, idle = 20, intvl = 5, cnt = 3;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof yes);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof intvl);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof cnt);
}

typedef struct {
    char *buf;  // PROTO_LINE_MAX, in PSRAM
    size_t len;
    int64_t since;  // pending: when it connected
} reader_t;

// Bytes from fd: complete lines go to on_line. False when the peer closed.
static bool read_lines(int fd, reader_t *r, bool (*on_line)(int ctx, const char *line), int ctx)
{
    char buf[256];
    int n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        if (buf[i] != '\n') {
            if (r->len < PROTO_LINE_MAX - 1) {
                r->buf[r->len++] = buf[i];
            }
            continue;
        }
        r->buf[r->len] = '\0';
        r->len = 0;
        if (!on_line(ctx, r->buf)) {
            return true;  // the line handler took over the socket (auth done or refused)
        }
    }
    return true;
}

static bool slot_line(int slot, const char *line)
{
    push_from(HOST_NET + slot, line, RX_LINE);
    return true;
}

static int s_pending = -1;  // connected, not yet authenticated
static reader_t s_pending_r;

static bool pending_line(int unused, const char *line)
{
    int fd = s_pending;
    s_pending = -1;
    if (!check_auth(line)) {
        send(fd, "{\"t\":\"auth_failed\"}\n", 20, 0);
        close(fd);
        return false;
    }
    int slot = -1;
    for (int i = 0; i < NET_SLOTS && slot < 0; i++) {
        if (s_slot_fd[i] < 0) {
            slot = i;
        }
    }
    if (slot < 0) {  // all taken: the oldest makes room (a Mac woken from sleep may hold a dead one)
        slot = 0;
        close_slot(0);
    }
    xSemaphoreTake(s_slot_lock[slot], portMAX_DELAY);
    s_slot_fd[slot] = fd;
    xSemaphoreGive(s_slot_lock[slot]);
    ESP_LOGI(TAG, "knobd connected over Wi-Fi (slot %d)", slot);
    push_from(HOST_NET + slot, NULL, RX_UP);  // hello, and who has the knob
    ui_changed();
    return false;
}

static void tcp_task(void *arg)
{
    int srv = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(NET_TCP_PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(srv, 2) != 0) {
        ESP_LOGE(TAG, "cannot listen on %d", NET_TCP_PORT);
        vTaskDelete(NULL);
    }
    static reader_t readers[NET_SLOTS];
    for (int i = 0; i < NET_SLOTS; i++) {
        readers[i].buf = heap_caps_malloc(PROTO_LINE_MAX, MALLOC_CAP_SPIRAM);
    }
    s_pending_r.buf = heap_caps_malloc(PROTO_LINE_MAX, MALLOC_CAP_SPIRAM);
    int known[NET_SLOTS] = {-1, -1, -1};  // fds the readers belong to, to reset them for a new one
    while (true) {
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(srv, &rd);
        int maxfd = srv;
        for (int i = 0; i < NET_SLOTS; i++) {
            int fd = s_slot_fd[i];
            if (fd != known[i]) {
                known[i] = fd;
                readers[i].len = 0;
            }
            if (fd >= 0) {
                FD_SET(fd, &rd);
                maxfd = fd > maxfd ? fd : maxfd;
            }
        }
        if (s_pending >= 0) {
            FD_SET(s_pending, &rd);
            maxfd = s_pending > maxfd ? s_pending : maxfd;
        }
        struct timeval tv = {.tv_sec = 1};
        if (select(maxfd + 1, &rd, NULL, NULL, &tv) < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (s_pending >= 0 && esp_timer_get_time() - s_pending_r.since > 10 * 1000 * 1000) {
            close(s_pending);  // never sent auth
            s_pending = -1;
            continue;
        }
        if (FD_ISSET(srv, &rd)) {
            int fd = accept(srv, NULL, NULL);
            if (fd >= 0) {
                if (s_pending >= 0) {
                    close(s_pending);
                }
                keepalive(fd);
                s_pending = fd;
                s_pending_r.len = 0;
                s_pending_r.since = esp_timer_get_time();
            }
            continue;
        }
        if (s_pending >= 0 && FD_ISSET(s_pending, &rd)) {
            int fd = s_pending;
            if (!read_lines(fd, &s_pending_r, pending_line, 0) && s_pending == fd) {
                close(fd);
                s_pending = -1;
            }
        }
        for (int i = 0; i < NET_SLOTS; i++) {
            int fd = s_slot_fd[i];
            if (fd >= 0 && fd == known[i] && FD_ISSET(fd, &rd) && !read_lines(fd, &readers[i], slot_line, i)) {
                close_slot(i);
            }
        }
    }
}

// ---- ntfy on the board --------------------------------------------------------------

static cJSON *proto_msg(const char *t)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "t", t);
    return m;
}

static void cloud_session(const char *id, const char *name, const char *state, const char *text)
{
    cJSON *m = proto_msg("session");
    cJSON_AddStringToObject(m, "id", id);
    cJSON_AddStringToObject(m, "name", name);
    cJSON_AddStringToObject(m, "where", "cloud");
    cJSON_AddStringToObject(m, "state", state);
    cJSON_AddNumberToObject(m, "since", (double)time(NULL));
    if (text) {
        cJSON_AddStringToObject(m, "text", text);
    }
    push_json(m);
}

static void notify(const char *color, const char *cap, const char *title, const char *body, int haptic)
{
    cJSON *m = proto_msg("notify");
    cJSON_AddStringToObject(m, "color", color);
    cJSON_AddStringToObject(m, "cap", cap);
    cJSON_AddStringToObject(m, "title", title);
    cJSON_AddStringToObject(m, "body", body);
    cJSON_AddNumberToObject(m, "haptic", haptic);
    push_json(m);
}

static const char *jstr(const cJSON *o, const char *k, const char *fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : fallback;
}

// Same mapping as knobd's hooks.py for where="cloud" (knobbi-cloud-hook.py publishes these).
static void cloud_event(const cJSON *d)
{
    const char *ev = jstr(d, "event", "");
    const char *id = jstr(d, "session", "cloud");
    const char *name = jstr(d, "name", "Claude");
    const char *cap = "Claude Code · Cloud";
    char title[96], text[240];
    if (strcmp(ev, "SessionStart") == 0) {
        cloud_session(id, name, "idle", "Bereit.");
    } else if (strcmp(ev, "UserPromptSubmit") == 0) {
        cloud_session(id, name, "working", NULL);
    } else if (strcmp(ev, "PermissionRequest") == 0 || strcmp(ev, "Notification") == 0) {
        if (strcmp(jstr(d, "ntype", ""), "idle_prompt") == 0) {
            return;
        }
        const char *tool = jstr(d, "tool", "");
        if (tool[0]) {
            snprintf(text, sizeof text, "%s: %s", tool, jstr(d, "detail", ""));
        } else {
            snprintf(text, sizeof text, "%s", jstr(d, "message", "Antworten in der Claude-App."));
        }
        cloud_session(id, name, "waiting", text);
        snprintf(title, sizeof title, "%s wartet", name);
        notify("blue", cap, title, text, 12);
    } else if (strcmp(ev, "Stop") == 0) {
        snprintf(text, sizeof text, "%s", jstr(d, "text", ""));
        if (!text[0]) {
            snprintf(text, sizeof text, "Fertig.");
        }
        cloud_session(id, name, "done", text);
        snprintf(title, sizeof title, "%s ist fertig", name);
        notify("orange", cap, title, text, 10);
    } else if (strcmp(ev, "StopFailure") == 0) {
        cloud_session(id, name, "done", "Abgebrochen: API-Fehler.");
        snprintf(title, sizeof title, "%s: Fehler", name);
        notify("red", cap, title, "Der Durchlauf ist wegen eines API-Fehlers abgebrochen.", 14);
    } else if (strcmp(ev, "SessionEnd") == 0) {
        cJSON *m = proto_msg("session");
        cJSON_AddStringToObject(m, "id", id);
        cJSON_AddStringToObject(m, "state", "ended");
        push_json(m);
    }
}

static void ntfy_line(const char *line, char *last_id, size_t last_id_size)
{
    cJSON *j = cJSON_Parse(line);
    if (!j || strcmp(jstr(j, "event", ""), "message") != 0) {
        cJSON_Delete(j);
        return;
    }
    snprintf(last_id, last_id_size, "%s", jstr(j, "id", last_id));
    const char *message = jstr(j, "message", "");
    bool claude = false;
    const cJSON *tag;
    cJSON_ArrayForEach(tag, cJSON_GetObjectItemCaseSensitive(j, "tags"))
    {
        claude |= cJSON_IsString(tag) && strcmp(tag->valuestring, "knobbi") == 0;
    }
    cJSON *d = claude ? cJSON_Parse(message) : NULL;
    const cJSON *ver = cJSON_GetObjectItemCaseSensitive(d, "knobbi");
    if (cJSON_IsNumber(ver) && ver->valueint == 1) {
        cloud_event(d);
    } else {
        const cJSON *prio = cJSON_GetObjectItemCaseSensitive(j, "priority");
        bool urgent = cJSON_IsNumber(prio) && prio->valueint >= 4;
        char cap[80];
        snprintf(cap, sizeof cap, "ntfy · %s", SETTINGS.ntfy_topic);
        notify(urgent ? "red" : "white", cap, jstr(j, "title", SETTINGS.ntfy_topic), message, urgent ? 14 : 1);
    }
    cJSON_Delete(d);
    cJSON_Delete(j);
}

static void ntfy_task(void *arg)
{
    static char line[PROTO_LINE_MAX];
    char last_id[32] = "";
    int backoff = 2;
    while (true) {
        xEventGroupWaitBits(s_events, BIT_ONLINE, pdFALSE, pdTRUE, portMAX_DELAY);
        if (!SETTINGS.ntfy_topic[0]) {
            vTaskDelay(pdMS_TO_TICKS(60000));
            continue;
        }
        char url[256];
        snprintf(url, sizeof url, "%s/%s/json%s%s", SETTINGS.ntfy_server, SETTINGS.ntfy_topic,
                 last_id[0] ? "?since=" : "", last_id);
        esp_http_client_config_t cfg = {
            .url = url,
            .timeout_ms = 90000,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .buffer_size = 2048,
        };
        esp_http_client_handle_t c = esp_http_client_init(&cfg);
        if (SETTINGS.ntfy_token[0]) {
            char auth[128];
            snprintf(auth, sizeof auth, "Bearer %s", SETTINGS.ntfy_token);
            esp_http_client_set_header(c, "Authorization", auth);
        }
        if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0 &&
            esp_http_client_get_status_code(c) == 200) {
            ESP_LOGI(TAG, "ntfy: subscribed to %s", SETTINGS.ntfy_topic);
            backoff = 2;
            size_t len = 0;
            char buf[512];
            int n;
            while ((n = esp_http_client_read(c, buf, sizeof buf)) > 0) {
                for (int i = 0; i < n; i++) {
                    if (buf[i] == '\n') {
                        line[len] = '\0';
                        ntfy_line(line, last_id, sizeof last_id);
                        len = 0;
                    } else if (len < PROTO_LINE_MAX - 1) {
                        line[len++] = buf[i];
                    }
                }
            }
        } else {
            ESP_LOGW(TAG, "ntfy: connection failed (HTTP %d)", esp_http_client_get_status_code(c));
        }
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        vTaskDelay(pdMS_TO_TICKS(backoff * 1000));
        backoff = backoff < 60 ? backoff * 2 : 60;
    }
}

// ---- init -------------------------------------------------------------------------

esp_err_t net_init(QueueHandle_t rx_queue)
{
    s_rx = rx_queue;
    s_events = xEventGroupCreate();
    for (int i = 0; i < NET_SLOTS; i++) {
        s_slot_lock[i] = xSemaphoreCreateMutex();
    }
    const esp_timer_create_args_t retry = {.callback = retry_connect, .name = "wifi_retry"};
    esp_timer_create(&retry, &s_retry_timer);
    const esp_timer_create_args_t scan = {.callback = scan_try, .name = "wifi_scan"};
    esp_timer_create(&scan, &s_scan_timer);
    const esp_timer_create_args_t watch = {.callback = wifi_watch, .name = "wifi_watch"};
    esp_timer_create(&watch, &s_watch_timer);
    esp_timer_start_periodic(s_watch_timer, 15 * 1000 * 1000);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL);

    // Station mode even without a network, so knobd can hand one over USB at any time
    // (net_set_wifi). The setup hotspot opens only when asked for on the connection page.
    esp_wifi_set_mode(WIFI_MODE_STA);
    if (SETTINGS.wifi_ssid[0]) {
        wifi_config_t sta = {0};
        snprintf((char *)sta.sta.ssid, sizeof sta.sta.ssid, "%s", SETTINGS.wifi_ssid);
        snprintf((char *)sta.sta.password, sizeof sta.sta.password, "%s", SETTINGS.wifi_pass);
        esp_wifi_set_config(WIFI_IF_STA, &sta);
        s_state = NET_CONNECTING;
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    start_http();

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set("knobbi");
        mdns_instance_name_set("Knobbi");
        mdns_service_add(NULL, "_knobbi", "_tcp", NET_TCP_PORT, NULL, 0);
    }
    xTaskCreate(tcp_task, "knobd_tcp", 4096, NULL, 5, NULL);
    xTaskCreate(ntfy_task, "ntfy", 8192, NULL, 4, NULL);
    return ESP_OK;
}
