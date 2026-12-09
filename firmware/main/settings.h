// Settings stored in NVS, edited on the setup web page.
#pragma once

#include "esp_err.h"

typedef struct {
    char wifi_ssid[33];
    char wifi_pass[65];
    char ntfy_server[96];
    char ntfy_topic[65];
    char ntfy_token[96];
    char tz[64];       // POSIX TZ string, e.g. CET-1CEST,M3.5.0,M10.5.0/3
    char pair_code[12];  // knobd must send this before it may talk to the board over Wi-Fi
} settings_t;

extern settings_t SETTINGS;

esp_err_t settings_load(void);
esp_err_t settings_save(void);
