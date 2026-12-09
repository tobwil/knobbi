// Animated icons for widget pages ("view.icon"): simple shapes in an 80×80 box that depend on the
// time. widgets/icons.js draws the same shapes in the editor; the host test compares both.
#pragma once

#include <stdint.h>

#define ICON_SIZE 80

typedef struct {
    void (*circle)(void *ctx, double cx, double cy, double r, uint32_t color, double opa);
    void (*line)(void *ctx, double x1, double y1, double x2, double y2, double w, uint32_t color, double opa);
    void (*box)(void *ctx, double x1, double y1, double x2, double y2, double radius, uint32_t color, double opa);
    void (*frame)(void *ctx, double x1, double y1, double x2, double y2, double radius, double w, uint32_t color,
                  double opa);
} icon_ops_t;

// Canonical name to draw, or NULL. "<name>-nacht" is the night variant (moon instead of sun).
const char *icon_resolve(const char *name);

// Draws icon name (already resolved or not) at time t (seconds).
void icon_draw(const char *name, double t, const icon_ops_t *o, void *ctx);
