#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// I2C bus, CST816S touch controller and the knob.
esp_err_t input_init(void);

// Current touch point; false when not touched.
bool touch_read(uint16_t *x, uint16_t *y);

// Knob steps since the last call: positive = clockwise.
int knob_take_steps(void);
