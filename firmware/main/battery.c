// Battery level: GPIO 1 sees the battery through a 10k/10k divider (Waveshare schematic, BATT_ADC).
// Measured every 2 s, 16 samples averaged, then smoothed; the LiPo curve turns volts into percent.
#include "battery.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb.h"

static const char *TAG = "battery";
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static volatile int s_mv;
static volatile int s_raw;
static volatile int s_now;  // the latest sample, unsmoothed: outside power comes and goes at once

// Resting LiPo voltage → percent (a common single-cell curve).
static const struct {
    int mv, pct;
} CURVE[] = {{4200, 100}, {4100, 90}, {4000, 80}, {3920, 70}, {3850, 60}, {3800, 50},
             {3750, 40}, {3700, 30}, {3650, 20}, {3550, 10}, {3400, 5}, {3300, 0}};

int battery_mv(void) { return s_mv; }

int battery_percent(void)
{
    int mv = s_mv;
    if (!mv) {
        return -1;
    }
    if (mv >= CURVE[0].mv) {
        return 100;
    }
    for (size_t i = 1; i < sizeof CURVE / sizeof CURVE[0]; i++) {
        if (mv >= CURVE[i].mv) {
            int dv = CURVE[i - 1].mv - CURVE[i].mv, dp = CURVE[i - 1].pct - CURVE[i].pct;
            return CURVE[i].pct + (mv - CURVE[i].mv) * dp / dv;
        }
    }
    return 0;
}

#define EXTERNAL_MV 4350  // on outside power the node sits near 4.6 V; a full cell reaches 4.2 V

bool battery_external(void) { return s_now > EXTERNAL_MV; }

static int sample(void)
{
    int sum = 0, n = 0;
    for (int i = 0; i < 16; i++) {
        int raw, mv;
        if (adc_oneshot_read(s_adc, ADC_CHANNEL_0, &raw) == ESP_OK &&
            adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
            s_raw = raw;
            sum += mv;
            n++;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return n ? 2 * sum / n : 0;  // the divider halves the battery voltage
}

static void battery_task(void *arg)
{
    bool was_external = false;
    for (int tick = 0;; tick++) {
        int mv = sample();
        if (mv) {
            s_now = mv;
            bool external = mv > EXTERNAL_MV;
            if (external != was_external) {
                s_mv = mv;  // a jump, not a slow drift: start the average afresh
                if (!external) {
                    usb_power_lost();
                } else {
                    usb_power_back();
                }
                was_external = external;
            } else {
                s_mv = s_mv ? (s_mv * 7 + mv) / 8 : mv;  // smooth out load steps (backlight, Wi-Fi)
            }
        }
        if (tick % 5 == 0) {
            ESP_LOGD(TAG, "raw %d, %d mV, %d %%", s_raw, s_mv, battery_percent());
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}

void battery_init(void)
{
    adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    adc_oneshot_chan_cfg_t chan = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    adc_cali_curve_fitting_config_t cali = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_0, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_oneshot_new_unit(&unit, &s_adc) != ESP_OK || adc_oneshot_config_channel(s_adc, ADC_CHANNEL_0, &chan) != ESP_OK ||
        adc_cali_create_scheme_curve_fitting(&cali, &s_cali) != ESP_OK) {
        ESP_LOGW(TAG, "no battery measurement");
        return;
    }
    xTaskCreate(battery_task, "battery", 3072, NULL, 2, NULL);
}
