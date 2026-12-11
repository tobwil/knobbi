#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// USB composite device: CDC-ACM serial (protocol lines) + HID keyboard/consumer keys.

// Items in the queue returned by usb_init(): a malloc'd line without '\n' (free it),
// or NULL when the host has just opened the port.
// A line from a Mac (or the board itself) for the proto task. line NULL: an event instead,
// RX_UP (knobd connected: say hello) or RX_DOWN.
typedef enum { RX_LINE, RX_UP, RX_DOWN } rx_event_t;

typedef struct {
    char *line;
    int8_t host;  // hosts.h: HOST_SELF, HOST_USB, HOST_NET + slot
    uint8_t event;
} usb_rx_item_t;

esp_err_t usb_init(QueueHandle_t *rx_queue);

bool usb_host_connected(void);  // knobd has the serial port open

bool usb_mounted(void);  // a computer is on the cable and awake: the USB keyboard works
bool usb_present(void);  // enumerated, perhaps asleep
void usb_power_lost(void); // the 5 V went away (battery measurement): the cable is out
void usb_power_back(void);

// Send one protocol line ('\n' is appended). Thread-safe; drops the line if nobody listens.
void usb_write_line(const char *line);

// Type a shortcut such as "cmd+shift+a". Returns false for an unknown spec.
bool usb_send_keys(const char *spec);

// Press a media key: play_pause, next, prev, vol_up, vol_down, mute.
bool usb_send_media(const char *name);
