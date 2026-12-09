// Knobbi firmware entry point: hardware, UI, USB link to knobd and Wi-Fi for standalone use.
#include <stdlib.h>
#include <time.h>

#include "display.h"
#include "energy.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "haptics.h"
#include "input.h"
#include "net.h"
#include "proto.h"
#include "esp_ota_ops.h"
#include "settings.h"
#include "ui.h"
#include "usb.h"
#include "widget.h"

static const char *TAG = "main";

// Lines from USB and TCP arrive here; a NULL line means "a host just connected, say hello".
static void proto_task(void *arg)
{
    QueueHandle_t rx = arg;
    usb_rx_item_t item;
    while (true) {
        if (xQueueReceive(rx, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (!item.line) {
            proto_send_hello();
            continue;
        }
        ui_lock();
        proto_handle_line(item.line);
        ui_unlock();
        free(item.line);
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(settings_load());
    setenv("TZ", SETTINGS.tz, 1);
    tzset();

    ESP_ERROR_CHECK(input_init());  // I2C bus first: touch and haptics share it
    if (haptics_init() != ESP_OK) {
        ESP_LOGW(TAG, "no haptics driver found");
    }
    ESP_ERROR_CHECK(display_init());
    ui_lock();
    ui_init();
    ui_unlock();
    widget_init();  // before USB and Wi-Fi: their messages may install widgets
    xTaskCreatePinnedToCore(display_task, "lvgl", 8192, NULL, 4, NULL, 1);

    QueueHandle_t rx = NULL;
    ESP_ERROR_CHECK(usb_init(&rx));
    xTaskCreatePinnedToCore(proto_task, "proto", 6144, rx, 5, NULL, 0);
    if (net_init(rx) != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi failed to start");
    }
    energy_init();  // reads the inverters and the wallbox once configured at /energie
    // Everything started: confirm this firmware, so the bootloader keeps it after an update.
    esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "Knobbi up, pair code %s", SETTINGS.pair_code);
}
