#include "ble.h"
#include "battery.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "proto.h"

void ble_store_config_init(void);  // NimBLE's NVS bond store (no header for it)

static const char *TAG = "ble";

enum { REPORT_KEYBOARD = 1, REPORT_CONSUMER = 2 };

// Keyboard (modifiers, reserved, six keys) and consumer control (one 16-bit usage). No LED output
// report: the knob has no Caps Lock light.
static const uint8_t REPORT_MAP[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, REPORT_KEYBOARD,  // Usage Page Generic Desktop, Keyboard
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,  // modifiers
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,                          //
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,                          // reserved
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,              // six keys
    0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,              //
    0xC0,                                                        //
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, REPORT_CONSUMER,  // Consumer Control
    0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,  //
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00,                          //
    0xC0,
};

static const uint8_t HID_INFO[] = {0x11, 0x01, 0x00, 0x02};          // HID 1.11, no country, connectable
static const uint8_t PNP_ID[] = {0x02, 0x3A, 0x30, 0x03, 0x40, 0x00, 0x01};  // USB VID 0x303A, PID 0x4003
static uint8_t s_protocol_mode = 1;                                  // report mode
static uint8_t s_kbd_report[8], s_cc_report[2];
static const uint8_t REF_KBD[] = {REPORT_KEYBOARD, 0x01}, REF_CC[] = {REPORT_CONSUMER, 0x01};  // input reports

static uint16_t s_kbd_handle, s_cc_handle;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_encrypted;
static ble_addr_t s_peer;                  // identity address of the connected Mac
static bool s_enabled = true, s_synced;
static int64_t s_pair_until_us;            // pairing window open until then
static char s_target_name[32];
static ble_addr_t s_target;                // the Mac keys should go to; type 0xFF = any paired Mac
static uint8_t s_own_addr_type;

static void advertise(void);

// ---- names of the paired Macs (NVS "btnames": address → knobd's computer name) ------------------

static void addr_key(const ble_addr_t *a, char *key)
{
    snprintf(key, 16, "%02x%02x%02x%02x%02x%02x", a->val[5], a->val[4], a->val[3], a->val[2], a->val[1], a->val[0]);
}

static void addr_str(const ble_addr_t *a, char *out, size_t size)
{
    snprintf(out, size, "%02X:%02X:%02X:%02X:%02X:%02X", a->val[5], a->val[4], a->val[3], a->val[2], a->val[1],
             a->val[0]);
}

static bool name_of(const ble_addr_t *a, char *out, size_t size)
{
    char key[16];
    addr_key(a, key);
    nvs_handle_t h;
    if (nvs_open("btnames", NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = size;
    bool ok = nvs_get_str(h, key, out, &len) == ESP_OK;
    nvs_close(h);
    return ok;
}

static void remember_name(const ble_addr_t *a, const char *name)
{
    if (!name[0]) {
        return;
    }
    char key[16];
    addr_key(a, key);
    nvs_handle_t h;
    if (nvs_open("btnames", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, key, name);
        nvs_commit(h);
        nvs_close(h);
    }
}

static bool parse_addr(const char *s, ble_addr_t *out)
{
    unsigned v[6];
    if (!s || sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        return false;
    }
    out->type = BLE_ADDR_PUBLIC;
    for (int i = 0; i < 6; i++) {
        out->val[5 - i] = (uint8_t)v[i];
    }
    return true;
}

// ---- GATT: device information, battery, HID ---------------------------------------------------------

static int read_const(struct ble_gatt_access_ctxt *ctxt, const void *data, size_t len)
{
    return os_mbuf_append(ctxt->om, data, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int chr_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint16_t uuid = ble_uuid_u16(ctxt->chr ? ctxt->chr->uuid : ctxt->dsc->uuid);
    switch (uuid) {
    case 0x2A50: return read_const(ctxt, PNP_ID, sizeof PNP_ID);
    case 0x2A29: return read_const(ctxt, "Knobbi", 6);
    case 0x2A19: {  // the Mac shows it in the Bluetooth menu
        int pct = battery_percent();
        uint8_t level = pct < 0 ? 100 : (uint8_t)pct;
        return read_const(ctxt, &level, 1);
    }
    case 0x2A4A: return read_const(ctxt, HID_INFO, sizeof HID_INFO);
    case 0x2A4B: return read_const(ctxt, REPORT_MAP, sizeof REPORT_MAP);
    case 0x2A4C: return 0;  // control point: suspend / exit suspend, nothing to do
    case 0x2A4E:
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
            return ble_hs_mbuf_to_flat(ctxt->om, &s_protocol_mode, 1, NULL) == 0 ? 0 : BLE_ATT_ERR_UNLIKELY;
        }
        return read_const(ctxt, &s_protocol_mode, 1);
    case 0x2A4D:
        return arg == (void *)REF_KBD ? read_const(ctxt, s_kbd_report, sizeof s_kbd_report)
                                       : read_const(ctxt, s_cc_report, sizeof s_cc_report);
    case 0x2908: return read_const(ctxt, arg, 2);
    default: return BLE_ATT_ERR_UNLIKELY;
    }
}

#define ENC_READ (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC)

static const struct ble_gatt_svc_def SERVICES[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180A),
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2A50), .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ},
            {.uuid = BLE_UUID16_DECLARE(0x2A29), .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ},
            {0},
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180F),
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2A19), .access_cb = chr_access, .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY},
            {0},
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x1812),
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2A4A), .access_cb = chr_access, .flags = ENC_READ},
            {.uuid = BLE_UUID16_DECLARE(0x2A4B), .access_cb = chr_access, .flags = ENC_READ},
            {.uuid = BLE_UUID16_DECLARE(0x2A4C), .access_cb = chr_access, .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC},
            {.uuid = BLE_UUID16_DECLARE(0x2A4E), .access_cb = chr_access,
             .flags = ENC_READ | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC},
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4D),
                .access_cb = chr_access,
                .arg = (void *)REF_KBD,
                .flags = ENC_READ | BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_kbd_handle,
                .descriptors = (struct ble_gatt_dsc_def[]){
                    {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
                     .access_cb = chr_access, .arg = (void *)REF_KBD},
                    {0},
                },
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4D),
                .access_cb = chr_access,
                .arg = (void *)REF_CC,
                .flags = ENC_READ | BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_cc_handle,
                .descriptors = (struct ble_gatt_dsc_def[]){
                    {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
                     .access_cb = chr_access, .arg = (void *)REF_CC},
                    {0},
                },
            },
            {0},
        },
    },
    {0},
};

// ---- GAP ---------------------------------------------------------------------------------------

static bool pairing_open(void) { return esp_timer_get_time() < s_pair_until_us; }

static bool is_target(const ble_addr_t *peer)
{
    if (s_target.type == 0xFF) {
        return true;
    }
    return ble_addr_cmp(peer, &s_target) == 0;
}

// Into knobd's log (the board has no console on the cable), for pairing trouble.
static void note(const char *fmt, ...)
{
    char buf[120];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    ESP_LOGI(TAG, "%s", buf);
    proto_send_log("info", buf);
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    struct ble_gap_conn_desc desc;
    switch (ev->type) {
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        note("bt: passkey action %d", ev->passkey.params.action);
        break;
    case BLE_GAP_EVENT_CONN_UPDATE:
    case BLE_GAP_EVENT_MTU:
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        note("bt: subscribe attr %d notify %d", ev->subscribe.attr_handle, ev->subscribe.cur_notify);
        break;
    case BLE_GAP_EVENT_CONNECT:
        note("bt: connect status %d", ev->connect.status);
        if (ev->connect.status == 0) {
            s_conn = ev->connect.conn_handle;
            s_encrypted = false;
            ble_gap_security_initiate(s_conn);  // a paired Mac encrypts right away, a new one pairs
        } else {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        note("bt: disconnected, reason 0x%x", ev->disconnect.reason);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_encrypted = false;
        advertise();
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        note("bt: encryption status %d", ev->enc_change.status);
        if (ev->enc_change.status != 0 || ble_gap_conn_find(ev->enc_change.conn_handle, &desc) != 0) {
            ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            break;
        }
        s_peer = desc.peer_id_addr;
        char a[20], n[32] = "";
        addr_str(&s_peer, a, sizeof a);
        if (!name_of(&s_peer, n, sizeof n) && pairing_open()) {
            remember_name(&s_peer, s_target_name);  // paired from the Mac that has the knob
            snprintf(n, sizeof n, "%s", s_target_name);
            s_pair_until_us = 0;
        }
        note("bt: connected to %s (%s)", n[0] ? n : "?", a);
        if (!is_target(&s_peer)) {
            ESP_LOGI(TAG, "not the Mac in use, letting go");
            ble_gap_terminate(ev->enc_change.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            break;
        }
        s_encrypted = true;
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING:  // the Mac forgot us and pairs again: drop the old bond
        note("bt: repeat pairing");
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (s_conn == BLE_HS_CONN_HANDLE_NONE) {
            advertise();  // the pairing window ended: advertise for the paired Macs only
        }
        break;
    default: break;
    }
    return 0;
}

// Connectable always; discoverable (shown in the Mac's Bluetooth list) only while pairing is open.
static void advertise(void)
{
    if (!s_synced || !s_enabled || s_conn != BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
    ble_gap_adv_stop();
    bool pairing = pairing_open();
    if (!pairing && ble_bond_count() == 0) {
        return;  // nothing to reconnect to
    }
    struct ble_hs_adv_fields f = {0};
    f.flags = (pairing ? BLE_HS_ADV_F_DISC_GEN : 0) | BLE_HS_ADV_F_BREDR_UNSUP;
    f.appearance = 0x03C1;  // keyboard
    f.appearance_is_present = 1;
    f.uuids16 = (ble_uuid16_t[]){BLE_UUID16_INIT(0x1812)};
    f.num_uuids16 = 1;
    f.uuids16_is_complete = 1;
    f.name = (uint8_t *)"Knobbi";
    f.name_len = 6;
    f.name_is_complete = 1;
    if (ble_gap_adv_set_fields(&f) != 0) {
        ESP_LOGW(TAG, "advertising data rejected");
        return;
    }
    struct ble_gap_adv_params p = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = pairing ? BLE_GAP_DISC_MODE_GEN : BLE_GAP_DISC_MODE_NON,
        .itvl_min = BLE_GAP_ADV_ITVL_MS(30),
        .itvl_max = BLE_GAP_ADV_ITVL_MS(60),
    };
    int32_t ms = pairing ? (int32_t)((s_pair_until_us - esp_timer_get_time()) / 1000) : BLE_HS_FOREVER;
    int rc = ble_gap_adv_start(s_own_addr_type, NULL, ms > 0 || ms == BLE_HS_FOREVER ? ms : 1000, &p, gap_event, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "advertising failed: %d", rc);
    }
}

static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    s_synced = true;
    advertise();
}

static void on_reset(int reason) { ESP_LOGW(TAG, "host reset: %d", reason); }

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void ble_init(void)
{
    s_target.type = 0xFF;
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE did not start");
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;  // "Just Works": nothing to type or compare
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("Knobbi");
    ble_svc_gap_device_appearance_set(0x03C1);
    if (ble_gatts_count_cfg(SERVICES) != 0 || ble_gatts_add_svcs(SERVICES) != 0) {
        ESP_LOGE(TAG, "HID service not registered");
        return;
    }
    ble_store_config_init();
    nimble_port_freertos_init(host_task);
}

// ---- API ------------------------------------------------------------------------------------------

void ble_set_enabled(bool on)
{
    s_enabled = on;
    if (!s_synced) {
        return;
    }
    if (on) {
        advertise();
    } else {
        ble_gap_adv_stop();
        if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        }
    }
}

bool ble_connected(void) { return s_conn != BLE_HS_CONN_HANDLE_NONE && s_encrypted; }

void ble_peer_name(char *out, size_t size)
{
    out[0] = '\0';
    if (!ble_connected()) {
        return;
    }
    if (!name_of(&s_peer, out, size)) {
        addr_str(&s_peer, out, size);
    }
}

void ble_pair_window(int seconds)
{
    s_pair_until_us = seconds > 0 ? esp_timer_get_time() + (int64_t)seconds * 1000000 : 0;
    if (s_synced && s_conn == BLE_HS_CONN_HANDLE_NONE) {
        advertise();
    } else if (s_synced && seconds > 0) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);  // free the one connection for the new Mac
    }
}

int ble_pair_seconds_left(void)
{
    int64_t left = s_pair_until_us - esp_timer_get_time();
    return left > 0 ? (int)((left + 999999) / 1000000) : 0;
}

void ble_target(const char *name, const char *bt_addr)
{
    snprintf(s_target_name, sizeof s_target_name, "%s", name ? name : "");
    ble_addr_t want = {.type = 0xFF};
    ble_addr_t bonds[BLE_MAX_BONDS];
    int n = 0;
    if (s_synced) {
        ble_store_util_bonded_peers(bonds, &n, BLE_MAX_BONDS);
    }
    char have[32];
    for (int i = 0; i < n && s_target_name[0]; i++) {  // the name knobd gave when this Mac paired
        if (name_of(&bonds[i], have, sizeof have) && strcmp(have, s_target_name) == 0) {
            want = bonds[i];
        }
    }
    ble_addr_t by_addr;
    if (want.type == 0xFF && parse_addr(bt_addr, &by_addr)) {
        for (int i = 0; i < n; i++) {
            if (memcmp(bonds[i].val, by_addr.val, 6) == 0) {
                want = bonds[i];
                remember_name(&want, s_target_name);
            }
        }
    }
    s_target = want;
    if (ble_connected() && !is_target(&s_peer)) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);  // the next connection may be the right Mac
    }
}

bool ble_advertising(void) { return s_synced && ble_gap_adv_active(); }

bool ble_ready(void) { return s_synced; }

int ble_bond_count(void)
{
    if (!s_synced) {
        return 0;
    }
    ble_addr_t bonds[BLE_MAX_BONDS];
    int n = 0;
    ble_store_util_bonded_peers(bonds, &n, BLE_MAX_BONDS);
    return n;
}

void ble_forget_all(void)
{
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    ble_store_clear();
    nvs_handle_t h;
    if (nvs_open("btnames", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    s_target.type = 0xFF;
    ble_gap_adv_stop();
}

static bool notify(uint16_t handle, const void *data, size_t len)
{
    if (!ble_connected()) {
        return false;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    return om && ble_gatts_notify_custom(s_conn, handle, om) == 0;
}

bool ble_send_keyboard(uint8_t modifier, uint8_t keycode)
{
    uint8_t r[8] = {modifier, 0, keycode};
    memcpy(s_kbd_report, r, sizeof r);
    bool ok = notify(s_kbd_handle, r, sizeof r);
    vTaskDelay(pdMS_TO_TICKS(20));
    memset(s_kbd_report, 0, sizeof s_kbd_report);
    notify(s_kbd_handle, s_kbd_report, sizeof s_kbd_report);
    return ok;
}

bool ble_send_consumer(uint16_t usage)
{
    uint8_t r[2] = {(uint8_t)(usage & 0xFF), (uint8_t)(usage >> 8)};
    memcpy(s_cc_report, r, sizeof r);
    bool ok = notify(s_cc_handle, r, sizeof r);
    vTaskDelay(pdMS_TO_TICKS(20));
    memset(s_cc_report, 0, sizeof s_cc_report);
    notify(s_cc_handle, s_cc_report, sizeof s_cc_report);
    return ok;
}
