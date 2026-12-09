// Touch (CST816S over I2C) and the knob (two pulse lines, polled every 3 ms).
#include "input.h"

#include <stdatomic.h>

#include "board.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "input";

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_touch;
static atomic_int s_steps;

i2c_master_bus_handle_t board_i2c(void) { return s_bus; }

bool touch_read(uint16_t *x, uint16_t *y)
{
    if (!s_touch) {
        return false;
    }
    uint8_t reg = 0x00;
    uint8_t d[7];
    if (i2c_master_transmit_receive(s_touch, &reg, 1, d, sizeof d, 20) != ESP_OK) {
        return false;
    }
    if ((d[2] & 0x0F) == 0) {  // number of fingers
        return false;
    }
    *x = ((d[3] & 0x0F) << 8) | d[4];
    *y = ((d[5] & 0x0F) << 8) | d[6];
    if (*x >= BOARD_LCD_W) {
        *x = BOARD_LCD_W - 1;
    }
    if (*y >= BOARD_LCD_H) {
        *y = BOARD_LCD_H - 1;
    }
    return true;
}

// The knob pulls line A or line B low and back high once per detent. A step counts on the
// rising edge after the level has been stable for DEBOUNCE polls (same as Waveshare's demo).
#define POLL_US 3000
#define DEBOUNCE 2

typedef struct {
    gpio_num_t pin;
    int level;
    int count;
    int dir;
} knob_line_t;

static knob_line_t s_lines[2] = {
    {.pin = BOARD_KNOB_A, .level = 1, .dir = +1},
    {.pin = BOARD_KNOB_B, .level = 1, .dir = -1},
};

static void knob_poll(void *arg)
{
    for (int i = 0; i < 2; i++) {
        knob_line_t *l = &s_lines[i];
        int now = gpio_get_level(l->pin);
        if (now == l->level) {
            l->count = 0;
            continue;
        }
        if (++l->count < DEBOUNCE) {
            continue;
        }
        l->count = 0;
        l->level = now;
        if (now == 1) {
            atomic_fetch_add(&s_steps, BOARD_KNOB_INVERT ? -l->dir : l->dir);
        }
    }
}

int knob_take_steps(void) { return atomic_exchange(&s_steps, 0); }

static esp_err_t knob_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << BOARD_KNOB_A) | (1ULL << BOARD_KNOB_B),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "knob gpio");
    for (int i = 0; i < 2; i++) {
        s_lines[i].level = gpio_get_level(s_lines[i].pin);
    }
    const esp_timer_create_args_t args = {.callback = knob_poll, .name = "knob"};
    esp_timer_handle_t timer;
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &timer), TAG, "knob timer");
    return esp_timer_start_periodic(timer, POLL_US);
}

static esp_err_t touch_init(void)
{
    gpio_config_t rst = {.pin_bit_mask = 1ULL << BOARD_TOUCH_RST, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&rst);
    gpio_set_level(BOARD_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(BOARD_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(60));

    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_TOUCH_ADDR,
        .scl_speed_hz = BOARD_I2C_HZ,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_bus, &dev, &s_touch), TAG, "touch device");
    uint8_t wake[2] = {0x00, 0x00};  // normal operating mode, as Waveshare's demo does
    if (i2c_master_transmit(s_touch, wake, sizeof wake, 50) != ESP_OK) {
        ESP_LOGW(TAG, "touch controller did not answer");
    }
    return ESP_OK;
}

esp_err_t input_init(void)
{
    i2c_master_bus_config_t bus = {
        .i2c_port = BOARD_I2C_PORT,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus, &s_bus), TAG, "i2c bus");
    ESP_RETURN_ON_ERROR(touch_init(), TAG, "touch");
    return knob_init();
}
