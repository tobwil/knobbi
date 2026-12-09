#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// USB composite device: CDC-ACM serial (protocol lines) + HID keyboard/consumer keys.

// Items in the queue returned by usb_init(): a malloc'd line without '\n' (free it),
// or NULL when the host has just opened the port.
typedef struct {
    char *line;
} usb_rx_item_t;

esp_err_t usb_init(QueueHandle_t *rx_queue);

bool usb_host_connected(void);

// Send one protocol line ('\n' is appended). Thread-safe; drops the line if nobody listens.
void usb_write_line(const char *line);

// Type a shortcut such as "cmd+shift+a". Returns false for an unknown spec.
bool usb_send_keys(const char *spec);

// Press a media key: play_pause, next, prev, vol_up, vol_down, mute.
bool usb_send_media(const char *name);
