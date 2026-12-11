file(GLOB FONT_SRCS "fonts/*.c")
idf_component_register(
    SRCS "main.c" "display.c" "input.c" "haptics.c" "usb.c" "model.c" "proto.c" "ui.c" "settings.c" "net.c" "widget.c" "widget_tpl.c" "feed.c" "image.c" "energy.c" "icons.c" "article.c" "ble.c" "hosts.c" "battery.c"
         ${FONT_SRCS}
    INCLUDE_DIRS "."
    REQUIRES json esp_adc esp_lcd esp_driver_spi esp_driver_i2c esp_driver_ledc esp_driver_gpio esp_timer nvs_flash
             esp_wifi esp_netif esp_event esp_http_server esp_http_client mbedtls esp_system esp_hw_support
             app_update bt
)
# Text is cut to fit the round screen on purpose.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)

# Web app and widget editor (http://knobbi.local), gzipped into the firmware by web/build.py.
idf_build_get_property(python PYTHON)
set(WEB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../web)
set(WIDGETS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../widgets)
file(GLOB WIDGET_SPECS ${WIDGETS_DIR}/*.json)
file(GLOB_RECURSE KNOBD_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../../knobd/src/*.py ${CMAKE_CURRENT_SOURCE_DIR}/../../knobd/scripts/*
     ${CMAKE_CURRENT_SOURCE_DIR}/../../knobd/*.json ${CMAKE_CURRENT_SOURCE_DIR}/../../knobd/*.toml)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/app.html.gz ${CMAKE_CURRENT_BINARY_DIR}/editor.html.gz
           ${CMAKE_CURRENT_BINARY_DIR}/knobd.tar.gz ${CMAKE_CURRENT_BINARY_DIR}/install.sh
    COMMAND ${python} ${WEB_DIR}/build.py ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS ${WEB_DIR}/build.py ${WEB_DIR}/app.html ${WIDGETS_DIR}/editor/index.html
            ${WIDGETS_DIR}/editor/editor.src.html ${WIDGET_SPECS} ${WEB_DIR}/install.sh ${KNOBD_SOURCES}
    VERBATIM)
add_custom_target(knobbi_web DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/app.html.gz ${CMAKE_CURRENT_BINARY_DIR}/editor.html.gz
                  ${CMAKE_CURRENT_BINARY_DIR}/knobd.tar.gz ${CMAKE_CURRENT_BINARY_DIR}/install.sh)
add_dependencies(${COMPONENT_LIB} knobbi_web)
target_add_binary_data(${COMPONENT_LIB} ${CMAKE_CURRENT_BINARY_DIR}/app.html.gz BINARY DEPENDS knobbi_web)
target_add_binary_data(${COMPONENT_LIB} ${CMAKE_CURRENT_BINARY_DIR}/editor.html.gz BINARY DEPENDS knobbi_web)
target_add_binary_data(${COMPONENT_LIB} ${CMAKE_CURRENT_BINARY_DIR}/knobd.tar.gz BINARY DEPENDS knobbi_web)
target_add_binary_data(${COMPONENT_LIB} ${CMAKE_CURRENT_BINARY_DIR}/install.sh BINARY DEPENDS knobbi_web)
