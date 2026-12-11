#include "settings.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "settings";
static const char *NS = "knobbi";

settings_t SETTINGS;

static void get(nvs_handle_t h, const char *key, char *dst, size_t size, const char *fallback)
{
    size_t len = size;
    if (nvs_get_str(h, key, dst, &len) != ESP_OK) {
        snprintf(dst, size, "%s", fallback);
    }
}

esp_err_t settings_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    bool opened = nvs_open(NS, NVS_READONLY, &h) == ESP_OK;
    if (!opened) {
        h = 0;
    }
    get(h, "ssid", SETTINGS.wifi_ssid, sizeof SETTINGS.wifi_ssid, "");
    get(h, "pass", SETTINGS.wifi_pass, sizeof SETTINGS.wifi_pass, "");
    get(h, "ntfy_srv", SETTINGS.ntfy_server, sizeof SETTINGS.ntfy_server, "https://ntfy.sh");
    get(h, "ntfy_topic", SETTINGS.ntfy_topic, sizeof SETTINGS.ntfy_topic, "");
    get(h, "ntfy_token", SETTINGS.ntfy_token, sizeof SETTINGS.ntfy_token, "");
    get(h, "tz", SETTINGS.tz, sizeof SETTINGS.tz, "CET-1CEST,M3.5.0,M10.5.0/3");
    get(h, "pair", SETTINGS.pair_code, sizeof SETTINGS.pair_code, "");
    get(h, "web", SETTINGS.web_token, sizeof SETTINGS.web_token, "");
    SETTINGS.brightness = 90;
    SETTINGS.standby_min = 5;  // eyes after five quiet minutes; 1-2 came too early at the desk
    SETTINGS.haptics = 1;
    SETTINGS.bt_on = 1;
    if (opened) {
        nvs_get_u8(h, "bright", &SETTINGS.brightness);
        nvs_get_u8(h, "standby", &SETTINGS.standby_min);
        nvs_get_u8(h, "haptics", &SETTINGS.haptics);
        nvs_get_u8(h, "bt_on", &SETTINGS.bt_on);
    }
    if (SETTINGS.brightness < 5 || SETTINGS.brightness > 100) {
        SETTINGS.brightness = 90;
    }
    if (opened) {
        nvs_close(h);
    }
    if (!SETTINGS.pair_code[0]) {  // first boot: make a pairing code for knobd over Wi-Fi
        uint32_t r = esp_random() % 100000000;
        snprintf(SETTINGS.pair_code, sizeof SETTINGS.pair_code, "%04lu-%04lu", (unsigned long)(r / 10000),
                 (unsigned long)(r % 10000));
        settings_save();
    }
    ESP_LOGI(TAG, "loaded (wifi %s)", SETTINGS.wifi_ssid[0] ? SETTINGS.wifi_ssid : "not set");
    return ESP_OK;
}

esp_err_t settings_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    nvs_set_str(h, "ssid", SETTINGS.wifi_ssid);
    nvs_set_str(h, "pass", SETTINGS.wifi_pass);
    nvs_set_str(h, "ntfy_srv", SETTINGS.ntfy_server);
    nvs_set_str(h, "ntfy_topic", SETTINGS.ntfy_topic);
    nvs_set_str(h, "ntfy_token", SETTINGS.ntfy_token);
    nvs_set_str(h, "tz", SETTINGS.tz);
    nvs_set_str(h, "pair", SETTINGS.pair_code);
    nvs_set_str(h, "web", SETTINGS.web_token);
    nvs_set_u8(h, "bright", SETTINGS.brightness);
    nvs_set_u8(h, "standby", SETTINGS.standby_min);
    nvs_set_u8(h, "haptics", SETTINGS.haptics);
    nvs_set_u8(h, "bt_on", SETTINGS.bt_on);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}
