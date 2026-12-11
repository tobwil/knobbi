#pragma once

// The Knobbi as a Bluetooth keyboard (BLE HID over GATT, NimBLE): shortcuts and media keys without
// the USB cable. Several Macs can be paired; one is connected at a time, chosen by ble_target().

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLE_MAX_BONDS 4

void ble_init(void);

// Advertising on or off (SETTINGS.bt_on); off also drops the connection.
void ble_set_enabled(bool on);

bool ble_connected(void);

// Name of the connected Mac (as knobd reported it), or its address; "" when none.
void ble_peer_name(char *out, size_t size);

// Opens pairing for `seconds`: the Knobbi shows up in the Mac's Bluetooth settings.
void ble_pair_window(int seconds);
int ble_pair_seconds_left(void);  // 0 when pairing is closed

// The Mac keys should go to: matched by knobd's computer name, else its Bluetooth address.
// Drops a connection to any other Mac. "" / "" = any paired Mac.
void ble_target(const char *name, const char *bt_addr);

int ble_bond_count(void);
bool ble_advertising(void);
bool ble_ready(void);  // the stack is up
void ble_forget_all(void);

// One key press (with release). False when no Mac is connected.
bool ble_send_keyboard(uint8_t modifier, uint8_t keycode);
bool ble_send_consumer(uint16_t usage);
