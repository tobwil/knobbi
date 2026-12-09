// Energy: reads the Sungrow inverters (Modbus TCP) and the go-e wallbox (HTTP API v2) on the home
// network, read-only. Widgets get the values with "source": {"local": "energie"}; the board also
// serves them as JSON at /api/energie.
#pragma once

#include "cJSON.h"
#include "esp_err.h"

typedef struct {
    char wr1[64];  // inverter with battery and meter, "192.168.178.151" or "host:port"
    char wr2[64];  // second inverter (PV only), may be empty
    char goe[64];  // go-e wallbox, may be empty
    int unit;      // Modbus unit id
} energy_cfg_t;

void energy_init(void);  // loads the configuration and starts the task

void energy_get_cfg(energy_cfg_t *out);
esp_err_t energy_set_cfg(const energy_cfg_t *cfg);

// Current values (caller deletes).
cJSON *energy_status_json(void);

// Setup help for the web app. The scan looks through the board's /24 network for Sungrow inverters
// (Modbus TCP, port 502) and go-e wallboxes (HTTP API v2) in a task of its own.
void energy_scan_start(void);
cJSON *energy_scan_json(void);  // {"running","done","total","found":[{"ip","kind":"sungrow"|"goe","text"}]}
// Reads a device once: kind "wr" (Sungrow) or "goe". {"ok": bool, "text": what it read or why not}.
cJSON *energy_test_json(const char *kind, const char *host, int unit);
