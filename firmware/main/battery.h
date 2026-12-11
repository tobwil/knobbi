#pragma once
#include <stdbool.h>

// The battery behind the 10k/10k divider on GPIO 1 (ADC1 channel 0).
void battery_init(void);
int battery_mv(void);        // battery voltage in mV, 0 = not measured yet
int battery_percent(void);   // 0–100, -1 = unknown
bool battery_external(void); // on outside power (cable or adapter): the charger lifts the voltage
