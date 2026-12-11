// Settings stored in NVS, edited on the setup web page.
#pragma once

#include <stdint.h>

#include "esp_err.h"

typedef struct {
    char wifi_ssid[33];
    char wifi_pass[65];
    char ntfy_server[96];
    char ntfy_topic[65];
    char ntfy_token[96];
    char tz[64];       // POSIX TZ string, e.g. CET-1CEST,M3.5.0,M10.5.0/3
    char pair_code[12];  // knobd must send this before it may talk to the board over Wi-Fi
    uint8_t brightness;   // backlight in percent, 5-100
    uint8_t standby_min;  // minutes without input before standby, 0 = never
    uint8_t haptics;      // vibration on (1) or off (0)
    uint8_t bt_on;        // Bluetooth keyboard on (1) or off (0)
    char web_token[33];   // session cookie of the web app, set at the first login with the pairing code
} settings_t;

extern settings_t SETTINGS;

esp_err_t settings_load(void);
esp_err_t settings_save(void);
