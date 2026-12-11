#include "proto.h"
#include "display.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "soc/rtc_cntl_reg.h"
#include "energy.h"
#include "haptics.h"
#include "hosts.h"
#include "net.h"
#include "settings.h"
#include "ui.h"
#include "usb.h"
#include "widget.h"

static const char *TAG = "proto";

#define NOTE_MS 8000

static const char *str(const cJSON *obj, const char *key, const char *fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : fallback;
}

static double num(const cJSON *obj, const char *key, double fallback)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(v) ? v->valuedouble : fallback;
}

// To the Mac that has the knob (hosts.c).
static void send_json(cJSON *msg)
{
    char *text = cJSON_PrintUnformatted(msg);
    if (text) {
        hosts_write(text);
        cJSON_free(text);
    }
    cJSON_Delete(msg);
}

static void send_json_to(int host, cJSON *msg)
{
    char *text = cJSON_PrintUnformatted(msg);
    if (text) {
        hosts_write_to(host, text);
        cJSON_free(text);
    }
    cJSON_Delete(msg);
}

static cJSON *message(const char *type)
{
    cJSON *m = cJSON_CreateObject();
    cJSON_AddStringToObject(m, "t", type);
    return m;
}

void proto_send_hello_to(int host)
{
    cJSON *m = message("hello");
    cJSON_AddNumberToObject(m, "v", 1);
    cJSON_AddStringToObject(m, "fw", FIRMWARE_VERSION);
    cJSON_AddNumberToObject(m, "w", 360);
    cJSON_AddNumberToObject(m, "h", 360);
    cJSON_AddBoolToObject(m, "ntfy", SETTINGS.ntfy_topic[0] != '\0');  // board subscribes itself
    send_json_to(host, m);
}

void proto_send_wifi_status(void)
{
    static const char *const STATES[] = {[NET_OFF] = "off", [NET_CONNECTING] = "connecting", [NET_ONLINE] = "online"};
    cJSON *m = message("wifi_status");
    cJSON_AddStringToObject(m, "state", STATES[net_state()]);
    cJSON_AddStringToObject(m, "ssid", net_ssid());
    cJSON_AddStringToObject(m, "ip", net_ip());
    cJSON_AddNumberToObject(m, "reason", net_last_reason());
    send_json(m);
}

// Get ready for flashing over the cable without the BOOT button (knobctl bootloader, flash.sh):
// hand the USB pins back to the chip's built-in USB-Serial/JTAG and keep running. The board then
// looks like a fresh one to esptool, which resets it into the ROM download mode by itself (DTR/RTS)
// and afterwards into the new firmware. Nothing is stored, so a power cycle simply undoes it.
// Runs from a timer so the reply can leave first; the protocol task holds the UI lock.
static void bootloader_cb(void *arg)
{
    CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG, RTC_CNTL_SW_HW_USB_PHY_SEL);  // PHY: USB-Serial/JTAG
}

static void enter_bootloader(void)
{
    ESP_LOGW(TAG, "USB to USB-Serial/JTAG for flashing");
    static esp_timer_handle_t t;
    if (!t) {
        const esp_timer_create_args_t args = {.callback = bootloader_cb, .name = "bootloader"};
        esp_timer_create(&args, &t);
    }
    esp_timer_start_once(t, 300 * 1000);
}

static void on_wifi(const cJSON *j)
{
    const char *ssid = str(j, "ssid", "");
    const char *pass = str(j, "pass", "");
    size_t pl = strlen(pass);
    if (strlen(ssid) > 32 || pl > 64 || (pl > 0 && pl < 8)) {
        proto_send_log("warn", "WLAN: SSID höchstens 32 Zeichen, Passwort leer oder 8 bis 64 Zeichen");
        return;
    }
    net_set_wifi(ssid, pass);
    proto_send_wifi_status();
}

// A token that lets the web server hand out a screenshot for 10 minutes. It is asked for over
// USB only (the protocol over Wi-Fi needs the pairing code anyway), so only who holds the cable
// or the pairing code can see the screen.
static char s_shot_token[17];
static int64_t s_shot_until_us;

void proto_send_shot_token(void)
{
    uint8_t r[8];
    esp_fill_random(r, sizeof r);
    for (int i = 0; i < 8; i++) {
        snprintf(s_shot_token + 2 * i, 3, "%02x", r[i]);
    }
    s_shot_until_us = esp_timer_get_time() + 10 * 60 * 1000000LL;
    cJSON *m = message("shot_token");
    cJSON_AddStringToObject(m, "token", s_shot_token);
    send_json(m);
}

bool proto_shot_token_ok(const char *token)
{
    return s_shot_token[0] && token && !strcmp(token, s_shot_token) && esp_timer_get_time() < s_shot_until_us;
}

void proto_send_decision(const char *ask_id, bool allow)
{
    cJSON *m = message("decision");
    cJSON_AddStringToObject(m, "id", ask_id);
    cJSON_AddBoolToObject(m, "allow", allow);
    send_json(m);
}

void proto_send_action(const action_t *a)
{
    cJSON *m = message("action");
    cJSON_AddStringToObject(m, "app", M.app);
    cJSON_AddStringToObject(m, "id", a->id);
    cJSON_AddStringToObject(m, "kind", a->kind_name);
    send_json(m);
}

void proto_send_log(const char *level, const char *msg)
{
    cJSON *m = message("log");
    cJSON_AddStringToObject(m, "level", level);
    cJSON_AddStringToObject(m, "msg", msg);
    send_json(m);
}

// ---- incoming -------------------------------------------------------------------

static void on_session(const cJSON *j)
{
    const char *id = str(j, "id", NULL);
    if (!id) {
        return;
    }
    const char *state = str(j, "state", "");
    if (strcmp(state, "ended") == 0) {
        model_session_remove(id);
        return;
    }
    session_t *s = model_session_upsert(id);
    if (strcmp(state, "idle") == 0) {
        s->state = SESSION_IDLE;
    } else if (strcmp(state, "working") == 0) {
        s->state = SESSION_WORKING;
    } else if (strcmp(state, "waiting") == 0) {
        s->state = SESSION_WAITING;
    } else if (strcmp(state, "done") == 0) {
        s->state = SESSION_DONE;
    }
    model_copy(s->name, str(j, "name", s->name[0] ? s->name : id), sizeof s->name);
    s->cloud = strcmp(str(j, "where", s->cloud ? "cloud" : "local"), "cloud") == 0;
    s->since = (int64_t)num(j, "since", (double)s->since);
    const char *text = str(j, "text", NULL);
    if (text) {
        model_copy(s->text, text, sizeof s->text);
    }
}

void proto_show_notify(const cJSON *j)
{
    uint32_t color = model_color(str(j, "color", ""), COLOR_WHITE);
    const char *title = str(j, "title", "");
    const char *cap = str(j, "cap", "");
    model_timeline_add(model_now(), color, title, cap);
    if (M.overlay.kind != OVERLAY_ASK) {  // never hide an open approval request
        overlay_t *o = &M.overlay;
        memset(o, 0, sizeof *o);
        o->kind = OVERLAY_NOTE;
        o->color = color;
        model_copy(o->cap, cap, sizeof o->cap);
        model_copy(o->title, title, sizeof o->title);
        model_copy(o->body, str(j, "body", ""), sizeof o->body);
        model_copy(o->foot, str(j, "foot", ""), sizeof o->foot);
        o->until_ms = model_uptime_ms() + NOTE_MS;
        ui_overlay_opened();
    }
    haptics_play((uint8_t)num(j, "haptic", 1));
}

static void on_ask(const cJSON *j)
{
    overlay_t *o = &M.overlay;
    memset(o, 0, sizeof *o);
    o->kind = OVERLAY_ASK;
    o->color = COLOR_BLUE;
    snprintf(o->cap, sizeof o->cap, "Freigabe · %s", str(j, "title", "Claude"));
    model_copy(o->ask_id, str(j, "id", ""), sizeof o->ask_id);
    model_copy(o->title, str(j, "tool", "Tool"), sizeof o->title);
    model_copy(o->detail, str(j, "detail", ""), sizeof o->detail);
    o->choice = 0;  // always start on "deny"
    o->until_ms = model_uptime_ms() + (int64_t)(num(j, "timeout_s", 45) * 1000);
    ui_overlay_opened();
    haptics_play((uint8_t)num(j, "haptic", 12));
}

static void on_timeline(const cJSON *j)
{
    model_timeline_clear_future();
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(j, "items");
    const cJSON *it;
    cJSON_ArrayForEach(it, items)
    {
        model_timeline_add((int64_t)num(it, "at", 0), model_color(str(it, "color", ""), COLOR_YELLOW),
                           str(it, "title", ""), str(it, "sub", ""));
    }
}

// widget_install / widget_remove / widget_list / widget_data (docs/protocol.md)
static void on_widget(const char *t, const cJSON *j)
{
    if (strcmp(t, "widget_data") == 0) {
        widget_set_data(str(j, "id", ""), cJSON_GetObjectItemCaseSensitive(j, "data"));
        return;
    }
    cJSON *reply = message(strcmp(t, "widget_list") == 0 ? "widget_list" : "widget_result");
    if (strcmp(t, "widget_install") == 0) {
        const cJSON *spec = cJSON_GetObjectItemCaseSensitive(j, "spec");
        char *text = spec ? cJSON_PrintUnformatted(spec) : NULL;
        char err[96] = "Feld \"spec\" fehlt.";
        bool ok = text && widget_install(text, err, sizeof err);
        cJSON_free(text);
        cJSON_AddStringToObject(reply, "id", str(spec, "id", ""));
        cJSON_AddBoolToObject(reply, "ok", ok);
        if (!ok) {
            cJSON_AddStringToObject(reply, "error", err);
        }
    } else if (strcmp(t, "widget_remove") == 0) {
        bool ok = widget_remove(str(j, "id", ""));
        cJSON_AddStringToObject(reply, "id", str(j, "id", ""));
        cJSON_AddBoolToObject(reply, "ok", ok);
        if (!ok) {
            cJSON_AddStringToObject(reply, "error", "Kein Widget mit dieser id.");
        }
    } else if (strcmp(t, "widget_list") == 0) {
        cJSON_AddItemToObject(reply, "widgets", widget_list_json());
    } else {
        cJSON_Delete(reply);
        return;
    }
    const cJSON *ref = cJSON_GetObjectItemCaseSensitive(j, "ref");
    if (cJSON_IsString(ref)) {
        cJSON_AddStringToObject(reply, "ref", ref->valuestring);
    }
    send_json(reply);
}

static bool media_name(const char *s)
{
    static const char *const MEDIA[] = {"play_pause", "next", "prev", "vol_up", "vol_down", "mute"};
    for (size_t i = 0; i < sizeof MEDIA / sizeof MEDIA[0]; i++) {
        if (!strcmp(s, MEDIA[i])) {
            return true;
        }
    }
    return false;
}

// One step of a dial or a "press" from knobd: a media key or a shortcut.
bool proto_press(const char *spec)
{
    return media_name(spec) ? usb_send_media(spec) : usb_send_keys(spec);
}

static void on_context(const cJSON *j)
{
    model_copy(M.app, str(j, "app", ""), sizeof M.app);
    M.n_actions = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItemCaseSensitive(j, "actions"))
    {
        if (M.n_actions >= MAX_ACTIONS) {
            break;
        }
        action_t *a = &M.actions[M.n_actions];
        memset(a, 0, sizeof *a);
        const char *kind = str(it, "kind", "");
        if (strcmp(kind, "keys") == 0) {
            a->kind = ACTION_KEYS;
            model_copy(a->arg, str(it, "keys", ""), sizeof a->arg);
        } else if (strcmp(kind, "media") == 0) {
            a->kind = ACTION_MEDIA;
            model_copy(a->arg, str(it, "media", ""), sizeof a->arg);
        } else if (strcmp(kind, "dial") == 0) {
            a->kind = ACTION_DIAL;
            model_copy(a->left, str(it, "left", ""), sizeof a->left);
            model_copy(a->right, str(it, "right", ""), sizeof a->right);
        } else if (kind[0]) {
            a->kind = ACTION_MAC;  // run, open, shortcut, mic, multi, http and whatever comes later
        } else {
            continue;
        }
        model_copy(a->kind_name, kind, sizeof a->kind_name);
        model_copy(a->id, str(it, "id", ""), sizeof a->id);
        model_copy(a->label, str(it, "label", a->id), sizeof a->label);
        model_copy(a->icon, str(it, "icon", ""), sizeof a->icon);
        a->color = model_color(str(it, "color", "orange"), COLOR_ORANGE);
        M.n_actions++;
    }
}

static void on_deck_state(const cJSON *j)
{
    const cJSON *states = cJSON_GetObjectItemCaseSensitive(j, "states");
    for (int i = 0; i < M.n_actions; i++) {
        action_t *a = &M.actions[i];
        const cJSON *st = cJSON_GetObjectItemCaseSensitive(states, a->id);
        a->has_state = cJSON_IsObject(st);
        if (!a->has_state) {
            continue;
        }
        a->on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(st, "on"));
        model_copy(a->st_icon, str(st, "icon", ""), sizeof a->st_icon);
        model_copy(a->st_label, str(st, "label", ""), sizeof a->st_label);
        const char *c = str(st, "color", "");
        a->st_color = c[0] ? model_color(c, a->color) : 0;
    }
}

// ---- deck editor relay: the web app asks knobd through the board ----------------------------

static SemaphoreHandle_t s_req_lock, s_req_done;
static char *s_req_reply;  // knobd's answer ("res" as JSON), owned by the waiting request
static int s_req_ref;

char *proto_knobd_request(const char *req_json, int timeout_ms)
{
    if (!s_req_lock) {
        s_req_lock = xSemaphoreCreateMutex();
        s_req_done = xSemaphoreCreateBinary();
    }
    cJSON *req = cJSON_Parse(req_json);
    if (!cJSON_IsObject(req)) {
        cJSON_Delete(req);
        return NULL;
    }
    if (xSemaphoreTake(s_req_lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        cJSON_Delete(req);
        return NULL;
    }
    xSemaphoreTake(s_req_done, 0);  // a late answer to an earlier request
    char ref[12];
    snprintf(ref, sizeof ref, "%d", ++s_req_ref);
    cJSON *m = message("knobd_req");
    cJSON_AddStringToObject(m, "ref", ref);
    cJSON_AddItemToObject(m, "req", req);
    send_json(m);
    char *reply = NULL;
    if (xSemaphoreTake(s_req_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
        reply = s_req_reply;
        s_req_reply = NULL;
    }
    xSemaphoreGive(s_req_lock);
    return reply;  // caller frees with cJSON_free
}

static void on_knobd_res(const cJSON *j)
{
    char ref[12];
    snprintf(ref, sizeof ref, "%d", s_req_ref);
    if (!s_req_done || strcmp(str(j, "ref", ""), ref) != 0) {
        return;
    }
    cJSON_free(s_req_reply);
    s_req_reply = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(j, "res"));
    xSemaphoreGive(s_req_done);
}

void proto_handle_line(const char *line)
{
    cJSON *j = cJSON_Parse(line);
    if (!cJSON_IsObject(j)) {
        ESP_LOGW(TAG, "ignoring line: %.40s", line);
        cJSON_Delete(j);
        return;
    }
    const char *t = str(j, "t", "");
    if (strcmp(t, "sync") == 0) {
        model_set_time((int64_t)num(j, "epoch", 0), (int)num(j, "tz_min", 0));
    } else if (strcmp(t, "session") == 0) {
        on_session(j);
    } else if (strcmp(t, "status") == 0) {
        model_status_set(str(j, "key", ""), str(j, "label", ""), model_color(str(j, "color", ""), 0));
    } else if (strcmp(t, "notify") == 0) {
        proto_show_notify(j);
    } else if (strcmp(t, "ask") == 0) {
        on_ask(j);
    } else if (strcmp(t, "ask_cancel") == 0) {
        if (M.overlay.kind == OVERLAY_ASK && strcmp(M.overlay.ask_id, str(j, "id", "")) == 0) {
            M.overlay.kind = OVERLAY_NONE;
        }
    } else if (strcmp(t, "timeline") == 0) {
        on_timeline(j);
    } else if (strcmp(t, "context") == 0) {
        on_context(j);
    } else if (strcmp(t, "deck_state") == 0) {
        on_deck_state(j);
    } else if (strcmp(t, "press") == 0) {  // a step of a knobd action: knobd cannot type itself
        const char *k = str(j, "keys", str(j, "media", ""));
        if (k[0]) {
            proto_press(k);
        }
    } else if (strcmp(t, "knobd_res") == 0) {
        on_knobd_res(j);
    } else if (strcmp(t, "haptic") == 0) {
        haptics_play((uint8_t)num(j, "effect", 1));
    } else if (strcmp(t, "ping") == 0) {
        cJSON_Delete(j);
        send_json(message("pong"));
        return;
    } else if (strncmp(t, "widget", 6) == 0) {
        on_widget(t, j);
    } else if (strcmp(t, "wifi") == 0) {
        on_wifi(j);
    } else if (strcmp(t, "input") == 0) {  // knobctl input: simulated knob and touch
        ui_debug_input(str(j, "what", ""), (int)num(j, "n", 1), (int)num(j, "x", 180), (int)num(j, "y", 180));
    } else if (strcmp(t, "settings") == 0) {  // knobctl einstellung: what the device menu sets too
        const cJSON *v;
        if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(j, "standby_min"))) {
            SETTINGS.standby_min = v->valueint < 0 ? 0 : v->valueint > 240 ? 240 : v->valueint;
        }
        if (cJSON_IsNumber(v = cJSON_GetObjectItemCaseSensitive(j, "brightness"))) {
            SETTINGS.brightness = v->valueint < 5 ? 5 : v->valueint > 100 ? 100 : v->valueint;
            display_set_backlight(SETTINGS.brightness);
        }
        settings_save();
        ui_changed();
    } else if (strcmp(t, "shot_token") == 0) {  // knobctl screenshot: a token for /api/screenshot
        proto_send_shot_token();
    } else if (strcmp(t, "volume") == 0) {  // the Mac's real output volume
        ui_set_volume((int)num(j, "level", 50), cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "muted")));
    } else if (strcmp(t, "energy_cfg") == 0) {  // knobctl energie: inverters and wallbox
        energy_cfg_t c = {0};
        snprintf(c.wr1, sizeof c.wr1, "%s", str(j, "wr1", ""));
        snprintf(c.wr2, sizeof c.wr2, "%s", str(j, "wr2", ""));
        snprintf(c.goe, sizeof c.goe, "%s", str(j, "goe", ""));
        int unit = (int)num(j, "unit", 1);
        c.unit = unit >= 0 && unit <= 247 ? unit : 1;
        proto_send_log("info", energy_set_cfg(&c) == ESP_OK ? "Energie eingerichtet" : "Energie: Speichern ging nicht");
    } else if (strcmp(t, "wifi_status") == 0) {
        proto_send_wifi_status();
    } else if (strcmp(t, "bootloader") == 0 && usb_host_connected()) {
        enter_bootloader();
    }
    cJSON_Delete(j);
    ui_changed();
}
