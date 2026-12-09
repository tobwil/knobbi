// See image.h. Uses the TJpgDec copy that ships with LVGL (CONFIG_LV_USE_TJPGD).
#include "image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libs/tjpgd/tjpgd.h"

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
static void *big_malloc(size_t n) { return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT); }
#else
static void *big_malloc(size_t n) { return malloc(n); }
#endif

#define POOL_SIZE 8192
#define MAX_SIDE 4096  // larger pictures take too long to decode

image_kind_t image_kind(const uint8_t *d, size_t len)
{
    if (len >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) {
        return IMAGE_JPEG;
    }
    if (len >= 13 && memcmp(d, "GIF8", 4) == 0 && (d[4] == '7' || d[4] == '9') && d[5] == 'a') {
        return IMAGE_GIF;
    }
    return IMAGE_NONE;
}

bool image_gif_size(const uint8_t *d, size_t len, int *w, int *h)
{
    if (image_kind(d, len) != IMAGE_GIF) {
        return false;
    }
    *w = d[6] | d[7] << 8;
    *h = d[8] | d[9] << 8;
    return *w > 0 && *h > 0;
}

typedef struct {
    const uint8_t *data;
    size_t len, pos;
    uint16_t *out;
    int size;
    uint16_t *map_x, *map_y;  // source column/row of each output column/row
} job_t;

static size_t input(JDEC *jd, uint8_t *buf, size_t n)
{
    job_t *j = jd->device;
    if (n > j->len - j->pos) {
        n = j->len - j->pos;
    }
    if (buf) {
        memcpy(buf, j->data + j->pos, n);
    }
    j->pos += n;
    return n;
}

// First index i with map[i] >= v (map is non-decreasing).
static int lower_bound(const uint16_t *map, int n, int v)
{
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (map[mid] < v) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static int output(JDEC *jd, void *bitmap, JRECT *r)
{
    job_t *j = jd->device;
    const uint8_t *rgb = bitmap;  // JD_FORMAT 0: RGB888
    int bw = r->right - r->left + 1;
    int x0 = lower_bound(j->map_x, j->size, r->left);
    for (int y = lower_bound(j->map_y, j->size, r->top); y < j->size && j->map_y[y] <= r->bottom; y++) {
        const uint8_t *row = rgb + (size_t)(j->map_y[y] - r->top) * bw * 3;
        uint16_t *o = j->out + (size_t)y * j->size;
        for (int x = x0; x < j->size && j->map_x[x] <= r->right; x++) {
            const uint8_t *p = row + (j->map_x[x] - r->left) * 3;
            o[x] = (uint16_t)((p[0] & 0xF8) << 8 | (p[1] & 0xFC) << 3 | p[2] >> 3);
        }
    }
    return 1;
}

// Nearest source pixel for each of size output pixels, the source cropped to `visible` pixels
// around its centre.
static void make_map(uint16_t *map, int size, int src, float visible)
{
    float start = (src - visible) / 2, step = visible / size;
    for (int i = 0; i < size; i++) {
        int v = (int)(start + (i + 0.5f) * step);
        map[i] = (uint16_t)(v < 0 ? 0 : v >= src ? src - 1 : v);
    }
}

uint16_t *image_jpeg_cover(const uint8_t *data, size_t len, int size, char *err, size_t err_size)
{
    static const char *const WHY[] = {
        [JDR_INP] = "Bild unvollständig",      [JDR_MEM1] = "Bild zu groß",
        [JDR_MEM2] = "Bild zu groß",           [JDR_PAR] = "Bild fehlerhaft",
        [JDR_FMT1] = "Bild fehlerhaft",        [JDR_FMT2] = "JPEG-Art nicht unterstützt",
        [JDR_FMT3] = "progressives JPEG geht nicht",
    };
    job_t j = {.data = data, .len = len, .size = size};
    JDEC jd;
    void *pool = malloc(POOL_SIZE);
    j.out = big_malloc((size_t)size * size * sizeof(uint16_t));
    j.map_x = malloc(size * sizeof(uint16_t));
    j.map_y = malloc(size * sizeof(uint16_t));
    JRESULT res = JDR_MEM1;
    if (pool && j.out && j.map_x && j.map_y) {
        res = jd_prepare(&jd, input, pool, POOL_SIZE, &j);
    }
    if (res == JDR_OK && (jd.width > MAX_SIDE || jd.height > MAX_SIDE)) {
        res = JDR_MEM1;
    }
    if (res == JDR_OK) {
        float s = (float)size / jd.width > (float)size / jd.height ? (float)size / jd.width : (float)size / jd.height;
        make_map(j.map_x, size, jd.width, size / s);
        make_map(j.map_y, size, jd.height, size / s);
        memset(j.out, 0, (size_t)size * size * sizeof(uint16_t));
        res = jd_decomp(&jd, output, 0);
    }
    free(pool);
    free(j.map_x);
    free(j.map_y);
    if (res != JDR_OK) {
        snprintf(err, err_size, "%s", res < sizeof WHY / sizeof WHY[0] && WHY[res] ? WHY[res] : "Bild fehlerhaft");
        free(j.out);
        return NULL;
    }
    return j.out;
}
