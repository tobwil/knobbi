// Pictures for widget pages: JPEGs are decoded once and cropped to fill the round screen,
// GIFs are kept as file data and animated by LVGL (lv_gif).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { IMAGE_NONE, IMAGE_JPEG, IMAGE_GIF } image_kind_t;

image_kind_t image_kind(const uint8_t *data, size_t len);

// Logical screen size from the GIF header; false if the data is no GIF.
bool image_gif_size(const uint8_t *data, size_t len, int *w, int *h);

// Decodes a baseline JPEG scaled so that it covers size x size pixels, centred, and returns
// size * size RGB565 pixels (malloc, PSRAM). NULL on failure with a German reason in err.
uint16_t *image_jpeg_cover(const uint8_t *data, size_t len, int size, char *err, size_t err_size);
