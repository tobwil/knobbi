#include "hosts.h"

#include <stdio.h>
#include <string.h>

#include "ble.h"
#include "cJSON.h"
#include "display.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "model.h"
#include "net.h"
#include "proto.h"
#include "settings.h"
#include "ui.h"
#include "usb.h"

static const char *TAG = "hosts";

typedef struct {
    bool up;
    char name[32];    // the Mac's computer name (knobd: "claim" / "host")
    char bt[18];      // its Bluetooth address, to find its pairing
    int64_t active_us;  // last claim or connect: the most recent one takes over when the owner leaves
} host_t;

static host_t H[HOSTS];
static volatile int s_owner = -1;

static void write_to(int host, const char *line)
{
    if (host == HOST_USB) {
        usb_write_line(line);
    } else if (host >= HOST_NET && host < HOSTS) {
        net_write_slot(host - HOST_NET, line);
    }
}

void hosts_write_to(int host, const char *line) { write_to(host, line); }

void hosts_write(const char *line)
{
    int o = s_owner;
    if (o >= 0) {
        write_to(o, line);
        return;
    }
    for (int h = 0; h < HOSTS; h++) {
        if (H[h].up) {
            write_to(h, line);
        }
    }
}

// Tell every Mac whether it has the knob, and point Bluetooth at the owner.
static void announce(void)
{
    for (int h = 0; h < HOSTS; h++) {
        if (H[h].up) {
            write_to(h, h == s_owner ? "{\"t\":\"owner\",\"you\":true}" : "{\"t\":\"owner\",\"you\":false}");
        }
    }
    if (s_owner >= 0) {
        ble_target(H[s_owner].name, H[s_owner].bt);
    }
    ui_changed();
}

static void set_owner(int host)
{
    if (host == s_owner) {
        return;
    }
    int old = s_owner;
    s_owner = host;
    ESP_LOGI(TAG, "knob now with %s (%s)", host < 0 ? "nobody" : H[host].name[0] ? H[host].name : "?",
             host == HOST_USB ? "USB" : host >= HOST_NET ? "Wi-Fi" : "-");
    if (old >= 0 && host >= 0) {  // what the last Mac showed is not this Mac's
        ui_lock();
        model_forget_host();
        ui_unlock();
    }
    announce();
}

void hosts_up(int host)
{
    if (host < 0 || host >= HOSTS) {
        return;
    }
    H[host].up = true;
    H[host].active_us = esp_timer_get_time();
    proto_send_hello_to(host);
    if (s_owner < 0 || !H[s_owner].up) {
        set_owner(host);
    } else {
        announce();  // the newcomer learns that another Mac has the knob
    }
}

void hosts_down(int host)
{
    if (host < 0 || host >= HOSTS || !H[host].up) {
        return;
    }
    H[host].up = false;
    if (host != s_owner) {
        ui_changed();
        return;
    }
    int next = -1;
    for (int h = 0; h < HOSTS; h++) {  // the Mac used most recently takes over
        if (H[h].up && (next < 0 || H[h].active_us > H[next].active_us)) {
            next = h;
        }
    }
    if (next >= 0) {
        set_owner(next);
    } else {
        s_owner = -1;  // keep showing the last Mac's data until another comes
        ui_changed();
    }
}

static void take_info(int host, const cJSON *j)
{
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(j, "name");
    const cJSON *bt = cJSON_GetObjectItemCaseSensitive(j, "bt");
    if (cJSON_IsString(name)) {
        snprintf(H[host].name, sizeof H[host].name, "%s", name->valuestring);
    }
    if (cJSON_IsString(bt)) {
        snprintf(H[host].bt, sizeof H[host].bt, "%s", bt->valuestring);
    }
}

bool hosts_accept(int host, const char *line)
{
    if (host < 0 || host >= HOSTS) {
        return true;  // the board's own messages
    }
    cJSON *j = cJSON_Parse(line);
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "t");
    const char *type = cJSON_IsString(t) ? t->valuestring : "";
    bool handle = false;
    if (!strcmp(type, "claim")) {  // its user is at this Mac now
        take_info(host, j);
        H[host].active_us = esp_timer_get_time();
        if (host == s_owner) {
            ble_target(H[host].name, H[host].bt);
        }
        set_owner(host);
    } else if (!strcmp(type, "net_key")) {
        // Over the cable only: the Mac learns how to reach the board over the Wi-Fi, so knobd
        // keeps working when the cable comes out. Anyone with the cable could flash it anyway.
        if (host == HOST_USB) {
            cJSON *m = cJSON_CreateObject();
            cJSON_AddStringToObject(m, "t", "net_key");
            cJSON_AddStringToObject(m, "host", "knobbi.local");
            cJSON_AddStringToObject(m, "ip", net_ip());
            cJSON_AddStringToObject(m, "code", SETTINGS.pair_code);
            char *text = cJSON_PrintUnformatted(m);
            if (text) {
                write_to(host, text);
                cJSON_free(text);
            }
            cJSON_Delete(m);
        }
    } else if (!strcmp(type, "host")) {
        take_info(host, j);
        if (host == s_owner) {
            ble_target(H[host].name, H[host].bt);
        }
        ui_changed();
    } else if (host == s_owner) {
        handle = true;
    } else if (s_owner < 0) {
        set_owner(host);
        handle = true;
    } else if (!strcmp(type, "ping")) {
        write_to(host, "{\"t\":\"pong\"}");
    }
    cJSON_Delete(j);
    return handle;
}

int hosts_owner(void) { return s_owner; }

bool hosts_is_up(int host) { return host >= 0 && host < HOSTS && H[host].up; }

int hosts_count(void)
{
    int n = 0;
    for (int h = 0; h < HOSTS; h++) {
        n += H[h].up;
    }
    return n;
}

const char *hosts_name(int host) { return host >= 0 && host < HOSTS ? H[host].name : ""; }

void hosts_choose(int host)
{
    if (hosts_is_up(host)) {
        H[host].active_us = esp_timer_get_time();
        set_owner(host);
    }
}

keys_route_t hosts_keys_route(void)
{
    bool cable = usb_mounted(), bt = ble_connected();
    int o = s_owner;
    if (o == HOST_USB) {  // a sleeping Mac on the cable wakes from a USB key (remote wakeup)
        return cable ? KEYS_USB : bt ? KEYS_BLE : usb_present() ? KEYS_USB : KEYS_NONE;
    }
    if (o >= HOST_NET) {
        if (bt) {
            return KEYS_BLE;
        }
        // not paired over Bluetooth: the cable is fine if no other Mac's knobd sits on it
        return cable && !H[HOST_USB].up ? KEYS_USB : KEYS_NONE;
    }
    return cable ? KEYS_USB : bt ? KEYS_BLE : usb_present() ? KEYS_USB : KEYS_NONE;
}
