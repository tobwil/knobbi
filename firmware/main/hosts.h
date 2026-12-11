#pragma once

// Several Macs at once: each runs knobd, over USB or Wi-Fi. One of them "owns" the knob: its deck,
// sessions and widget data are shown, the board talks only to it, and the keys go to it (USB if it
// is the Mac on the cable, else Bluetooth). A Mac whose user becomes active sends "claim" and takes
// over; the others stay connected and quiet.

#include <stdbool.h>
#include <stddef.h>

#define HOST_SELF (-1)  // the board itself (its own ntfy, energy readings)
#define HOST_USB 0
#define HOST_NET 1      // Wi-Fi slots HOST_NET .. HOST_NET + NET_SLOTS - 1
#define NET_SLOTS 3
#define HOSTS (HOST_NET + NET_SLOTS)

typedef enum { KEYS_NONE, KEYS_USB, KEYS_BLE } keys_route_t;

// Connection state (called by the proto task for the events usb.c and net.c queue).
void hosts_up(int host);
void hosts_down(int host);

// A line from `host`: true = handle it; false = consumed here ("claim", "host") or dropped
// because another Mac owns the knob.
bool hosts_accept(int host, const char *line);

// Board → Mac: to the owner (all hosts while none owns the knob), or to one host.
void hosts_write(const char *line);
void hosts_write_to(int host, const char *line);

int hosts_owner(void);
bool hosts_is_up(int host);
int hosts_count(void);
const char *hosts_name(int host);  // computer name, "" before knobd said it
void hosts_choose(int host);       // from the settings: make this Mac the owner

keys_route_t hosts_keys_route(void);
