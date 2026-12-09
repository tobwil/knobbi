#pragma once

#include "esp_err.h"

// Brings up the ST77916 panel, the backlight and LVGL (display + touch input).
esp_err_t display_init(void);

// Runs lv_timer_handler forever; call from its own task.
void display_task(void *arg);

// One lock for LVGL and the shared UI model. Recursive, so nested use is fine.
void ui_lock(void);
void ui_unlock(void);

void display_set_backlight(uint8_t percent);
