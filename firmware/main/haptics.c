// DRV2605L haptic driver. The board has an LRA motor, so we select LRA mode and the
// LRA effect library (Waveshare's demo configures ERM, which makes an LRA feel weak).
#include "haptics.h"

#include "board.h"
#include "esp_check.h"
#include "esp_log.h"
#include "settings.h"

static const char *TAG = "haptics";

enum {
    REG_STATUS = 0x00,
    REG_MODE = 0x01,
    REG_LIBRARY = 0x03,
    REG_WAVESEQ1 = 0x04,
    REG_WAVESEQ2 = 0x05,
    REG_GO = 0x0C,
    REG_FEEDBACK = 0x1A,
    REG_CONTROL3 = 0x1D,
};

static i2c_master_dev_handle_t s_dev;

static esp_err_t wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_dev, b, sizeof b, 20);
}

static esp_err_t rd(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, 20);
}

esp_err_t haptics_init(void)
{
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_HAPTIC_ADDR,
        .scl_speed_hz = BOARD_I2C_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(board_i2c(), &dev, &s_dev), TAG, "device");
    uint8_t status = 0;
    if (rd(REG_STATUS, &status) != ESP_OK) {
        ESP_LOGW(TAG, "DRV2605 not found");
        s_dev = NULL;
        return ESP_ERR_NOT_FOUND;
    }
    ESP_RETURN_ON_ERROR(wr(REG_MODE, 0x00), TAG, "leave standby, internal trigger");
    // RATED_VOLTAGE (0x16) and OD_CLAMP (0x17) stay at their reset values (0x3E / 0x8C). Tune them
    // for the exact motor once its datasheet is known; auto-calibration would be the next step.
    uint8_t fb = 0;
    rd(REG_FEEDBACK, &fb);
    wr(REG_FEEDBACK, fb | 0x80);       // N_ERM_LRA = 1: LRA mode
    uint8_t c3 = 0;
    rd(REG_CONTROL3, &c3);
    wr(REG_CONTROL3, c3 & ~0x01);      // LRA closed loop (auto resonance)
    wr(REG_LIBRARY, 6);                // LRA library
    ESP_LOGI(TAG, "DRV2605 ready (LRA)");
    return ESP_OK;
}

void haptics_play(uint8_t effect)
{
    if (!s_dev || effect == 0 || !SETTINGS.haptics) {
        return;
    }
    if (effect > 123) {
        effect = 1;
    }
    wr(REG_WAVESEQ1, effect);
    wr(REG_WAVESEQ2, 0);
    wr(REG_GO, 1);
}
