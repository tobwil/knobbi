#pragma once

#include <stdint.h>

#include "esp_err.h"

// DRV2605L driving the board's LRA motor.
esp_err_t haptics_init(void);

// Play one effect from the LRA library (1-123). 0 does nothing. Returns immediately.
void haptics_play(uint8_t effect);
