// Wi-Fi, so the knob works without a computer: setup hotspot with a web form, internet
// time, ntfy subscription on the board itself, and knobd over the LAN instead of USB.
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define NET_TCP_PORT 7180

typedef enum {
    NET_OFF,         // no Wi-Fi configured
    NET_CONNECTING,  // trying the configured network
    NET_ONLINE,      // connected, has an IP address
} net_state_t;

// Lines for proto_handle_line() are pushed into rx_queue (same items as usb.h).
esp_err_t net_init(QueueHandle_t rx_queue);

net_state_t net_state(void);
const char *net_ip(void);
const char *net_ssid(void);

// Setup hotspot (also opened automatically when no Wi-Fi is configured).
void net_start_setup(void);
bool net_setup_active(void);
const char *net_setup_ssid(void);
const char *net_setup_password(void);

// knobd connected over the LAN (TCP, after the pairing code was checked).
bool net_client_connected(void);
void net_write_line(const char *line);
