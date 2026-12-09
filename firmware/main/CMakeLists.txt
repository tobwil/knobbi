file(GLOB FONT_SRCS "fonts/*.c")
idf_component_register(
    SRCS "main.c" "display.c" "input.c" "haptics.c" "usb.c" "model.c" "proto.c" "ui.c" "settings.c" "net.c" "widget.c" "widget_tpl.c" "feed.c" "image.c" "energy.c" "icons.c"
         ${FONT_SRCS}
    INCLUDE_DIRS "."
    REQUIRES json esp_lcd esp_driver_spi esp_driver_i2c esp_driver_ledc esp_driver_gpio esp_timer nvs_flash
             esp_wifi esp_netif esp_event esp_http_server esp_http_client mbedtls esp_system esp_hw_support
             app_update
)
# Text is cut to fit the round screen on purpose.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
