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
