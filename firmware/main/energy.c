// See energy.h. One task: every 2 s read the inverters and the wallbox and hand the values to
// widgets with "source": {"local": "energie"}. Nothing is written to the devices.
#include "energy.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "display.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "model.h"
#include "net.h"
#include "nvs.h"
#include "proto.h"
#include "widget.h"

static const char *NS = "energie";

#define PERIOD_MS 2000
#define PUBLISH_MS 4000
#define STALE_S 60  // older inverter values are shown as missing

// Sungrow input registers, as the PV Controller reads them (count 2, the second word is the value)
#define REG_PV 5016
#define REG_LOAD 13007
#define REG_GRID 13009
#define REG_BATT 13021

static SemaphoreHandle_t s_lock;
static energy_cfg_t s_cfg;

typedef struct {
    double pv1, pv2, netz, batt, haus_wr1;
    bool mb_ok;
    int64_t mb_at;   // uptime s of the last good inverter read
    bool goe_ok;
    int car, amp, psm;
    double wb_w, wh;
    int64_t charging_since;  // epoch s, 0 = not charging or unknown
    char error[64];
} energy_state_t;
static energy_state_t S;

// ---- configuration --------------------------------------------------------------------

static void defaults(energy_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->unit = 1;
}

static void load_cfg(void)
{
    defaults(&s_cfg);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t n = sizeof s_cfg;
    energy_cfg_t c;
    if (nvs_get_blob(h, "cfg", &c, &n) == ESP_OK && n == sizeof c) {
        s_cfg = c;
    }
    nvs_close(h);
}

void energy_get_cfg(energy_cfg_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_lock);
}

esp_err_t energy_set_cfg(const energy_cfg_t *c)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, "cfg", c, sizeof *c);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *c;
    S.mb_at = 0;  // new addresses: old values no longer count
    xSemaphoreGive(s_lock);
    return err;
}

// ---- Modbus TCP -------------------------------------------------------------------------

static void split_host(const char *in, char *host, size_t size, int *port, int def_port)
{
    snprintf(host, size, "%s", in);
    *port = def_port;
    char *colon = strrchr(host, ':');
    if (colon) {
        *colon = '\0';
        *port = atoi(colon + 1) > 0 ? atoi(colon + 1) : def_port;
    }
}

static int tcp_connect(const char *target, int def_port)
{
    char host[64], port_s[8];
    int port;
    split_host(target, host, sizeof host, &port, def_port);
    snprintf(port_s, sizeof port_s, "%d", port);
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res = NULL;
    if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res) {
        return -1;
    }
    int s = socket(res->ai_family, res->ai_socktype, 0);
    if (s < 0) {
        freeaddrinfo(res);
        return -1;
    }
    int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(s, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0 && errno == EINPROGRESS) {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(s, &w);
        struct timeval tv = {.tv_sec = 3};
        int err = 0;
        socklen_t len = sizeof err;
        rc = select(s + 1, NULL, &w, NULL, &tv) == 1 && getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && !err
                 ? 0
                 : -1;
    }
    if (rc != 0) {
        close(s);
        return -1;
    }
    fcntl(s, F_SETFL, flags);
    struct timeval tv = {.tv_sec = 3};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    return s;
}

static bool recv_all(int s, uint8_t *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        int r = recv(s, buf + got, n - got, 0);
        if (r <= 0) {
            return false;
        }
        got += (size_t)r;
    }
    return true;
}

// Reads two input registers (function 4) starting at the register number reg (1-based).
static bool mb_read(int s, uint8_t unit, uint16_t reg, uint16_t out[2])
{
    static uint16_t tid;
    tid++;
    uint16_t addr = reg - 1;
    uint8_t req[12] = {tid >> 8, tid & 0xFF, 0, 0, 0, 6, unit, 4, addr >> 8, addr & 0xFF, 0, 2};
    if (send(s, req, sizeof req, 0) != sizeof req) {
        return false;
    }
    uint8_t mbap[7], pdu[260];
    if (!recv_all(s, mbap, sizeof mbap)) {
        return false;
    }
    size_t len = (size_t)(mbap[4] << 8 | mbap[5]);
    if (len < 2 || len - 1 > sizeof pdu || !recv_all(s, pdu, len - 1)) {
        return false;
    }
    if (pdu[0] != 4 || len - 1 < 6 || pdu[1] < 4) {  // exception or short answer
        return false;
    }
    out[0] = (uint16_t)(pdu[2] << 8 | pdu[3]);
    out[1] = (uint16_t)(pdu[4] << 8 | pdu[5]);
    return true;
}

static double word_signed(uint16_t v) { return v >= 0x8000 ? (double)v - 0x10000 : (double)v; }

// WR1: PV, load, grid, battery. WR2: PV. Values as in controller.py: the second word, signed for
// load, grid and battery.
static bool read_inverters(const energy_cfg_t *c, double *pv1, double *pv2, double *load, double *grid,
                           double *batt, char *err, size_t err_size)
{
    uint16_t v[2];
    int s = tcp_connect(c->wr1, 502);
    if (s < 0) {
        snprintf(err, err_size, "WR 1 nicht erreichbar");
        return false;
    }
    bool ok = mb_read(s, c->unit, REG_PV, v);
    *pv1 = ok ? v[1] : 0;
    ok = ok && mb_read(s, c->unit, REG_LOAD, v);
    *load = ok ? word_signed(v[1]) : 0;
    ok = ok && mb_read(s, c->unit, REG_GRID, v);
    *grid = ok ? word_signed(v[1]) : 0;
    ok = ok && mb_read(s, c->unit, REG_BATT, v);
    *batt = ok ? word_signed(v[1]) : 0;
    close(s);
    if (!ok) {
        snprintf(err, err_size, "WR 1 antwortet nicht richtig");
        return false;
    }
    *pv2 = 0;
    if (c->wr2[0]) {
        s = tcp_connect(c->wr2, 502);
        if (s >= 0 && mb_read(s, c->unit, REG_PV, v)) {
            *pv2 = v[1];
        } else {
            snprintf(err, err_size, "WR 2 nicht erreichbar");  // keep going with WR1
        }
        if (s >= 0) {
            close(s);
        }
    }
    return true;
}

// ---- go-e HTTP API v2 -------------------------------------------------------------------

static int http_get(const char *url, char *buf, size_t size)
{
    esp_http_client_config_t cfg = {.url = url, .timeout_ms = 3000, .user_agent = "Knobbi/" FIRMWARE_VERSION};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return -1;
    }
    int status = -1;
    if (esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
        int len = 0, n;
        while (len < (int)size - 1 && (n = esp_http_client_read(c, buf + len, (int)size - 1 - len)) > 0) {
            len += n;
        }
        buf[len] = '\0';
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return status;
}

static double jnum(const cJSON *o, const char *k, double def)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : cJSON_IsBool(v) ? cJSON_IsTrue(v) : def;
}

static bool goe_read(const char *host, energy_state_t *st)
{
    char url[128], body[1024];
    snprintf(url, sizeof url, "http://%s/api/status?filter=car,amp,nrg,psm,wh,cdi", host);
    if (http_get(url, body, sizeof body) != 200) {
        return false;
    }
    cJSON *j = cJSON_Parse(body);
    if (!j) {
        return false;
    }
    st->car = (int)jnum(j, "car", 0);
    st->amp = (int)jnum(j, "amp", 0);
    st->psm = (int)jnum(j, "psm", 0);
    st->wh = jnum(j, "wh", 0);
    // cdi: charging duration {"type": 1, "value": ms} while a session counts
    const cJSON *cdi = cJSON_GetObjectItemCaseSensitive(j, "cdi");
    st->charging_since = 0;
    if (jnum(cdi, "type", 0) == 1 && jnum(cdi, "value", -1) >= 0 && model_now()) {
        st->charging_since = model_now() - (int64_t)(jnum(cdi, "value", 0) / 1000);
    }
    const cJSON *nrg = cJSON_GetObjectItemCaseSensitive(j, "nrg");
    const cJSON *p = cJSON_GetArrayItem(nrg, 11);
    st->wb_w = cJSON_IsNumber(p) ? p->valuedouble : 0;
    cJSON_Delete(j);
    return true;
}

// ---- task -------------------------------------------------------------------------------

cJSON *energy_status_json(void);

static void publish(void)
{
    cJSON *j = energy_status_json();
    ui_lock();
    widget_set_local("energie", j);
    ui_unlock();
    cJSON_Delete(j);
}

static void energy_task(void *arg)
{
    int64_t last_publish = 0;
    int last_car = -1;
    bool told = false;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
        energy_cfg_t c;
        energy_get_cfg(&c);
        if (!c.wr1[0] && !c.goe[0]) {
            if (!told) {  // widgets say where to set it up
                told = true;
                xSemaphoreTake(s_lock, portMAX_DELAY);
                snprintf(S.error, sizeof S.error, "in der Web-App unter Gerät → Energie einrichten");
                xSemaphoreGive(s_lock);
                publish();
            }
            continue;
        }
        told = false;
        if (net_state() != NET_ONLINE) {
            continue;
        }
        int64_t up = esp_timer_get_time() / 1000000;
        char err[64] = "";
        double pv1 = 0, pv2 = 0, load = 0, grid = 0, batt = 0;
        bool mb = c.wr1[0] && read_inverters(&c, &pv1, &pv2, &load, &grid, &batt, err, sizeof err);
        energy_state_t g = {0};
        bool goe = c.goe[0] && goe_read(c.goe, &g);
        if (c.goe[0] && !goe && !err[0]) {
            snprintf(err, sizeof err, "Wallbox nicht erreichbar");
        }

        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (mb) {  // on a failed read the last values stay for STALE_S
            S.pv1 = pv1, S.pv2 = pv2, S.haus_wr1 = load, S.netz = grid, S.batt = batt;
            S.mb_at = up;
        }
        S.mb_ok = S.mb_at && up - S.mb_at <= STALE_S;
        S.goe_ok = goe;
        if (goe) {
            int64_t since = S.car == 2 ? S.charging_since : 0;
            S.car = g.car, S.amp = g.amp, S.psm = g.psm, S.wb_w = g.wb_w, S.wh = g.wh;
            if (g.charging_since) {
                S.charging_since = g.charging_since;
            } else if (g.car == 2) {  // no cdi: count from when the board saw charging start
                S.charging_since = since ? since : model_now();
            } else {
                S.charging_since = 0;
            }
        }
        snprintf(S.error, sizeof S.error, "%s", err);
        bool changed = S.car != last_car;
        last_car = S.car;
        xSemaphoreGive(s_lock);

        if (up * 1000 - last_publish >= PUBLISH_MS || changed) {
            last_publish = up * 1000;
            publish();
        }
    }
}

// ---- status -----------------------------------------------------------------------------

static const char *car_text(int car)
{
    switch (car) {
    case 1: return "Kein Auto";
    case 2: return "Lädt";
    case 3: return "Wartet aufs Auto";
    case 4: return "Fertig";
    case 5: return "Fehler";
    default: return "unbekannt";
    }
}

// House load without wallbox and battery, as the PV Controller computes it: the battery
// register has no sign; the battery charges when the load register (13007) is negative.
static double house(const energy_state_t *st)
{
    double batt_signed = st->haus_wr1 < 0 ? -st->batt : st->batt;
    double h = st->pv1 + st->pv2 + batt_signed - st->wb_w - st->netz;
    return h > 0 ? h : 0;
}

cJSON *energy_status_json(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    energy_state_t st = S;
    xSemaphoreGive(s_lock);
    bool charging = st.goe_ok && st.car == 2;
    cJSON *j = cJSON_CreateObject();
    if (st.mb_ok) {  // fields are missing without values, so widgets show "–"
        cJSON_AddNumberToObject(j, "pv", st.pv1 + st.pv2);
        cJSON_AddNumberToObject(j, "pv_wr1", st.pv1);
        cJSON_AddNumberToObject(j, "pv_wr2", st.pv2);
        cJSON_AddNumberToObject(j, "netz", st.netz);
        cJSON_AddNumberToObject(j, "netz_betrag", fabs(st.netz));
        cJSON_AddStringToObject(j, "netz_richtung", st.netz < -40 ? "Bezug" : st.netz > 40 ? "Einspeisung" : "Netz");
        cJSON_AddNumberToObject(j, "bezug", st.netz < 0 ? -st.netz : 0);
        cJSON_AddNumberToObject(j, "einspeisung", st.netz > 0 ? st.netz : 0);
        double akku = st.haus_wr1 < 0 ? -st.batt : st.batt;  // + entlädt, − lädt
        cJSON_AddNumberToObject(j, "akku", akku);
        cJSON_AddBoolToObject(j, "akku_laedt", akku < -40);
        // in words, as the widget shows it: the sign alone reads like an error
        char akku_text[40];
        int tenths = (int)lround(fabs(akku) / 100.0);
        if (akku < -40) {
            snprintf(akku_text, sizeof akku_text, "Akku lädt %d,%d kW", tenths / 10, tenths % 10);
        } else if (akku > 40) {
            snprintf(akku_text, sizeof akku_text, "Akku liefert %d,%d kW", tenths / 10, tenths % 10);
        } else {
            snprintf(akku_text, sizeof akku_text, "Akku ruht");
        }
        cJSON_AddStringToObject(j, "akku_text", akku_text);
        cJSON_AddNumberToObject(j, "haus", round(house(&st)));
        // what the PV makes against what the house and the car use: green with a surplus, red when
        // the battery or the grid have to help
        double use = house(&st) + (charging ? st.wb_w : 0), bal = st.pv1 + st.pv2 - use;
        cJSON_AddNumberToObject(j, "verbrauch", round(use));
        cJSON_AddNumberToObject(j, "bilanz", round(bal));
        cJSON_AddNumberToObject(j, "bilanz_betrag", round(fabs(bal)));
        cJSON_AddStringToObject(j, "bilanz_text", bal >= 0 ? "Überschuss" : "Verbrauch");
        cJSON_AddStringToObject(j, "farbe", bal > 50 ? "green" : bal < -50 ? "red" : "yellow");
    }
    if (st.goe_ok) {
        cJSON *w = cJSON_AddObjectToObject(j, "wallbox");
        cJSON_AddNumberToObject(w, "status", st.car);
        char text[40];
        snprintf(text, sizeof text, "%s", car_text(st.car));
        if (charging && st.charging_since) {  // "Lädt seit 14:05"
            time_t since = (time_t)st.charging_since;
            struct tm tm;
            localtime_r(&since, &tm);
            snprintf(text, sizeof text, "Lädt seit %02d:%02d", tm.tm_hour, tm.tm_min);
        }
        cJSON_AddStringToObject(w, "text", text);
        cJSON_AddBoolToObject(w, "laedt", charging);
        cJSON_AddNumberToObject(w, "leistung", charging ? st.wb_w : 0);
        cJSON_AddNumberToObject(w, "ampere", st.amp);
        cJSON_AddNumberToObject(w, "phasen", st.psm == 1 ? 1 : st.psm == 2 ? 3 : 0);
        // ready for the widget's line: nothing when the box does not say (no "0-phasig")
        cJSON_AddStringToObject(w, "phasen_text", st.psm == 1 ? "1-phasig · " : st.psm == 2 ? "3-phasig · " : "");
        cJSON_AddNumberToObject(w, "kwh", round(st.wh / 100) / 10);
        if (charging && st.charging_since) {
            cJSON_AddNumberToObject(w, "seit", (double)st.charging_since);
        }
    }
    cJSON_AddStringToObject(j, "fehler", st.error);
    cJSON_AddNumberToObject(j, "zeit", (double)model_now());
    return j;
}

// ---- setup help: find the devices on the network, test one ------------------------------

#define SCAN_MAX 8
#define SCAN_BATCH 6  // hosts at a time, two sockets each (502 and 80)

typedef struct {
    char ip[16];
    char kind[8];
    char text[48];
} found_t;

static found_t s_found[SCAN_MAX];
static int s_n_found;
static volatile bool s_scanning;
static volatile int s_scan_done;

static void add_found(const char *ip, const char *kind, const char *text)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_n_found < SCAN_MAX) {
        found_t *f = &s_found[s_n_found++];
        snprintf(f->ip, sizeof f->ip, "%s", ip);
        snprintf(f->kind, sizeof f->kind, "%s", kind);
        snprintf(f->text, sizeof f->text, "%s", text);
    }
    xSemaphoreGive(s_lock);
}

// Starts a non-blocking connect; -1 if the socket could not be made.
static int connect_start(uint32_t ip_be, int port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        return -1;
    }
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = ip_be};
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0 && errno != EINPROGRESS) {
        close(s);
        return -1;
    }
    return s;
}

static bool probe_sungrow(const char *ip, int unit, char *text, size_t size)
{
    int s = tcp_connect(ip, 502);
    uint16_t v[2];
    bool ok = s >= 0 && mb_read(s, unit, REG_PV, v);
    if (s >= 0) {
        close(s);
    }
    if (ok) {
        snprintf(text, size, "Wechselrichter, PV %u W", v[1]);
    }
    return ok;
}

static bool probe_goe(const char *ip, char *text, size_t size)
{
    energy_state_t st = {0};
    if (!goe_read(ip, &st)) {
        return false;
    }
    snprintf(text, size, "go-e Wallbox, %s", car_text(st.car));
    return true;
}

static void scan_task(void *arg)
{
    energy_cfg_t cfg;
    energy_get_cfg(&cfg);
    uint32_t own = inet_addr(net_ip());  // network byte order
    uint32_t base = ntohl(own) & 0xFFFFFF00u;
    for (int host = 1; host <= 254; host += SCAN_BATCH) {
        int socks[SCAN_BATCH][2];
        uint32_t ips[SCAN_BATCH];
        int n = 0;
        for (int h = host; h < host + SCAN_BATCH && h <= 254; h++, n++) {
            ips[n] = htonl(base | (uint32_t)h);
            bool self = ips[n] == own;
            socks[n][0] = self ? -1 : connect_start(ips[n], 502);
            socks[n][1] = self ? -1 : connect_start(ips[n], 80);
        }
        vTaskDelay(pdMS_TO_TICKS(400));  // the LAN answers in a few ms; whoever is silent now is not there
        for (int i = 0; i < n; i++) {
            for (int p = 0; p < 2; p++) {
                int s = socks[i][p];
                if (s < 0) {
                    continue;
                }
                int err = 1;
                socklen_t len = sizeof err;
                fd_set w;
                FD_ZERO(&w);
                FD_SET(s, &w);
                struct timeval tv = {0};
                bool open = select(s + 1, NULL, &w, NULL, &tv) == 1 &&
                            getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
                close(s);
                if (!open) {
                    continue;
                }
                char ip[16], text[48];
                struct in_addr in = {.s_addr = ips[i]};
                snprintf(ip, sizeof ip, "%s", inet_ntoa(in));
                if (p == 0 && probe_sungrow(ip, cfg.unit, text, sizeof text)) {
                    add_found(ip, "sungrow", text);
                } else if (p == 1 && probe_goe(ip, text, sizeof text)) {
                    add_found(ip, "goe", text);
                }
            }
        }
        s_scan_done = host + n - 1;
    }
    s_scanning = false;
    vTaskDelete(NULL);
}

void energy_scan_start(void)
{
    if (s_scanning || net_state() != NET_ONLINE) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_n_found = 0;
    xSemaphoreGive(s_lock);
    s_scan_done = 0;
    s_scanning = true;
    if (xTaskCreate(scan_task, "energy_scan", 6144, NULL, 2, NULL) != pdPASS) {
        s_scanning = false;
    }
}

cJSON *energy_scan_json(void)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "running", s_scanning);
    cJSON_AddNumberToObject(j, "done", s_scan_done);
    cJSON_AddNumberToObject(j, "total", 254);
    cJSON_AddBoolToObject(j, "online", net_state() == NET_ONLINE);
    cJSON *arr = cJSON_AddArrayToObject(j, "found");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_n_found; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ip", s_found[i].ip);
        cJSON_AddStringToObject(o, "kind", s_found[i].kind);
        cJSON_AddStringToObject(o, "text", s_found[i].text);
        cJSON_AddItemToArray(arr, o);
    }
    xSemaphoreGive(s_lock);
    return j;
}

cJSON *energy_test_json(const char *kind, const char *host, int unit)
{
    char text[64] = "";
    bool ok = false;
    if (!host || !host[0]) {
        snprintf(text, sizeof text, "Keine Adresse eingetragen");
    } else if (!strcmp(kind, "goe")) {
        energy_state_t st = {0};
        ok = goe_read(host, &st);
        if (ok) {
            snprintf(text, sizeof text, "%s · %.0f W · %d A", car_text(st.car), st.wb_w, st.amp);
        } else {
            snprintf(text, sizeof text, "Keine Antwort. Ist die lokale HTTP-API v2 an?");
        }
    } else {
        int s = tcp_connect(host, 502);
        uint16_t v[2];
        if (s < 0) {
            snprintf(text, sizeof text, "Port 502 nicht erreichbar");
        } else if (!(ok = mb_read(s, unit > 0 ? unit : 1, REG_PV, v))) {
            snprintf(text, sizeof text, "Erreichbar, aber keine Modbus-Antwort (Unit-ID?)");
        } else {
            snprintf(text, sizeof text, "PV %u W", v[1]);
        }
        if (s >= 0) {
            close(s);
        }
    }
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "ok", ok);
    cJSON_AddStringToObject(j, "text", text);
    return j;
}

void energy_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    load_cfg();
    xTaskCreate(energy_task, "energy", 6144, NULL, 3, NULL);
}
