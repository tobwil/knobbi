// See icons.h. Mirrors draw() in widgets/icons.js shape by shape; keep both in step.
#include "icons.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static const char *NAMES[] = {"sonne", "mond", "heiter", "heiter-nacht", "wolke", "nebel", "niesel", "regen", "schnee",
                              "gewitter", "sonnenaufgang", "sonnenuntergang", "pv", "laden", "akku-voll", "auto", "blitz"};
#define N_NAMES (sizeof NAMES / sizeof NAMES[0])

enum {
    YEL = 0xFFC21A, ORANGE = 0xFF8A1A, CLOUD = 0xD7DCE1, CLOUD2 = 0x8C949C, RAIN = 0xB8C0C8,
    DARK = 0x6E767E, BLUE = 0x4DA3FF, WHITE = 0xFFFFFF, MOON = 0xF3E6A8, GREEN = 0x3DDC84,
    BLACK = 0x000000, FOG = 0xAAB2BA,
};

static double frac(double x) { return x - floor(x); }

const char *icon_resolve(const char *name)
{
    if (!name) {
        return NULL;
    }
    while (*name == ' ' || *name == '\t' || *name == '\n') {
        name++;
    }
    char n[32];
    size_t len = strlen(name);
    while (len && (name[len - 1] == ' ' || name[len - 1] == '\t' || name[len - 1] == '\n')) {
        len--;
    }
    if (len >= sizeof n) {
        return NULL;
    }
    for (size_t i = 0; i < len; i++) {
        n[i] = name[i] >= 'A' && name[i] <= 'Z' ? (char)(name[i] + 32) : name[i];
    }
    n[len] = '\0';
    if (len > 6 && !strcmp(n + len - 6, "-nacht")) {
        n[len - 6] = '\0';
        if (!strcmp(n, "sonne")) {
            snprintf(n, sizeof n, "mond");
        } else if (!strcmp(n, "heiter")) {
            snprintf(n, sizeof n, "heiter-nacht");
        }
    }
    for (size_t i = 0; i < N_NAMES; i++) {
        if (!strcmp(n, NAMES[i])) {
            return NAMES[i];
        }
    }
    return NULL;
}

typedef struct {
    const icon_ops_t *o;
    void *c;
    double t;
} pen_t;

static void sun(const pen_t *p, double cx, double cy, double r, double ri, double ro, double w, uint32_t col)
{
    for (int i = 0; i < 8; i++) {
        double a = (i * 45 + p->t * 20) * M_PI / 180, ext = 2 * sin(p->t * 3 + (i % 2) * M_PI);
        p->o->line(p->c, cx + cos(a) * ri, cy + sin(a) * ri, cx + cos(a) * (ro + ext), cy + sin(a) * (ro + ext), w,
                   col, 1);
    }
    p->o->circle(p->c, cx, cy, r, col, 1);
}

static void moon(const pen_t *p, double cx, double cy, double r)
{
    p->o->circle(p->c, cx, cy, r, MOON, 1);
    p->o->circle(p->c, cx + r * 0.45, cy - r * 0.35, r * 0.82, BLACK, 1);
}

static void star(const pen_t *p, double x, double y, double ph)
{
    p->o->circle(p->c, x, y, 2.5, WHITE, 0.35 + 0.65 * (0.5 + 0.5 * sin(p->t * 1.7 + ph)));
}

static void cloud(const pen_t *p, double cx, double cy, double k, uint32_t col)
{
    p->o->circle(p->c, cx - 14 * k, cy + 4 * k, 12 * k, col, 1);
    p->o->circle(p->c, cx + 2 * k, cy - 6 * k, 16 * k, col, 1);
    p->o->circle(p->c, cx + 16 * k, cy + 4 * k, 12 * k, col, 1);
    p->o->box(p->c, cx - 14 * k, cy + 4 * k, cx + 16 * k, cy + 16 * k, 0, col, 1);
}

static void drop(const pen_t *p, int i, int n, double speed, double x0)
{
    double q = frac(p->t * speed + (double)i / n), x = x0 - q * 5, y = 48 + q * 22;
    p->o->line(p->c, x, y, x - 2, y + 8, 3, BLUE, 1 - q * 0.7);
}

// Polyline through n points (x, y pairs).
static void bolt(const pen_t *p, const double *pts, int n, double w, uint32_t col, double opa)
{
    for (int i = 0; i + 1 < n; i++) {
        p->o->line(p->c, pts[2 * i], pts[2 * i + 1], pts[2 * i + 2], pts[2 * i + 3], w, col, opa);
    }
}

static void battery(const pen_t *p)
{
    p->o->frame(p->c, 26, 18, 54, 70, 5, 3, CLOUD, 1);
    p->o->box(p->c, 34, 13, 46, 18, 2, CLOUD, 1);
}

static void horizon(const pen_t *p, uint32_t col, bool up)
{
    for (int i = 0; i < 5; i++) {
        double a = (180 + i * 45) * M_PI / 180, ext = 2 * sin(p->t * 3 + i);
        p->o->line(p->c, 40 + cos(a) * 19, 58 + sin(a) * 19, 40 + cos(a) * (25 + ext), 58 + sin(a) * (25 + ext), 3,
                   col, 1);
    }
    p->o->circle(p->c, 40, 58, 14, col, 1);
    p->o->box(p->c, 4, 58, 76, 80, 0, BLACK, 1);
    p->o->line(p->c, 8, 58, 72, 58, 3, col, 1);
    double q = frac(p->t * 0.6), y = up ? 18 - q * 8 : 10 + q * 8;
    if (up) {
        const double c[] = {34, y + 5, 40, y, 46, y + 5};
        bolt(p, c, 3, 3, WHITE, 1 - q);
    } else {
        const double c[] = {34, y, 40, y + 5, 46, y};
        bolt(p, c, 3, 3, WHITE, 1 - q);
    }
}

void icon_draw(const char *name, double t, const icon_ops_t *o, void *ctx)
{
    const char *n = icon_resolve(name);
    if (!n) {
        return;
    }
    pen_t pen = {o, ctx, t}, *p = &pen;
    if (!strcmp(n, "sonne")) {
        sun(p, 40, 40, 15, 21, 29, 4, YEL);
    } else if (!strcmp(n, "mond")) {
        moon(p, 40, 42, 20);
        star(p, 14, 18, 0);
        star(p, 66, 60, 2);
        star(p, 64, 14, 4);
    } else if (!strcmp(n, "heiter")) {
        sun(p, 30, 30, 11, 15, 21, 3, YEL);
        cloud(p, 46 + 3 * sin(t * 0.8), 50, 1, CLOUD);
    } else if (!strcmp(n, "heiter-nacht")) {
        moon(p, 30, 30, 14);
        star(p, 66, 14, 1);
        cloud(p, 46 + 3 * sin(t * 0.8), 50, 1, CLOUD);
    } else if (!strcmp(n, "wolke")) {
        cloud(p, 30 + 4 * sin(t * 0.6), 34, 0.75, CLOUD2);
        cloud(p, 46 + 4 * sin(t * 0.6 + 2.2), 50, 1, CLOUD);
    } else if (!strcmp(n, "nebel")) {
        for (int i = 0; i < 4; i++) {
            double y = 20 + i * 14, len = i % 2 ? 44 : 56, x = 40 - len / 2 + 6 * sin(t * 0.9 + i * 1.3);
            o->line(ctx, x, y, x + len, y, 5, FOG, 1);
        }
    } else if (!strcmp(n, "niesel")) {
        cloud(p, 40, 30, 1, CLOUD);
        for (int i = 0; i < 3; i++) {
            double q = frac(t * 0.7 + i / 3.0), x = 28 + i * 12, y = 52 + q * 20;
            o->line(ctx, x, y, x, y + 3, 3, BLUE, 1 - q);
        }
    } else if (!strcmp(n, "regen")) {
        cloud(p, 40, 28, 1, RAIN);
        for (int i = 0; i < 4; i++) {
            drop(p, i, 4, 1.4, 26 + i * 11);
        }
    } else if (!strcmp(n, "schnee")) {
        cloud(p, 40, 28, 1, CLOUD);
        for (int i = 0; i < 4; i++) {
            double q = frac(t * 0.5 + i / 4.0);
            o->circle(ctx, 24 + i * 11 + 3 * sin(t * 2 + i * 1.7), 50 + q * 24, 3, WHITE, 1 - q * 0.6);
        }
    } else if (!strcmp(n, "gewitter")) {
        cloud(p, 40, 28, 1, DARK);
        double m = fmod(t, 2.6);
        bool on = m < 0.1 || (m > 0.2 && m < 0.32);
        const double b[] = {44, 44, 35, 58, 45, 58, 36, 74};
        bolt(p, b, 4, 4, YEL, on ? 1 : 0.3);
        drop(p, 0, 2, 1.4, 26);
        drop(p, 1, 2, 1.4, 62);
    } else if (!strcmp(n, "sonnenaufgang")) {
        horizon(p, YEL, true);
    } else if (!strcmp(n, "sonnenuntergang")) {
        horizon(p, ORANGE, false);
    } else if (!strcmp(n, "pv")) {
        sun(p, 16, 18, 7, 10, 14, 3, YEL);
        for (int i = 0; i < 3; i++) {
            double q = frac(t * 0.8 + i / 3.0);
            o->circle(ctx, 24 + 20 * q, 26 + 28 * q, 2.5, YEL, sin(q * M_PI));
        }
        const double panel[] = {22, 44, 66, 44, 74, 70, 14, 70, 22, 44};
        bolt(p, panel, 5, 2.5, BLUE, 1);
        const double f[] = {1 / 3.0, 2 / 3.0};
        for (int i = 0; i < 2; i++) {
            o->line(ctx, 22 + 44 * f[i], 44, 14 + 60 * f[i], 70, 2.5, BLUE, 1);
        }
        o->line(ctx, 18, 57, 70, 57, 2.5, BLUE, 1);
    } else if (!strcmp(n, "laden")) {
        battery(p);
        double q = frac(t / 2.4) * 1.15, h = 44 * (q < 1 ? q : 1);
        if (h > 1) {
            o->box(ctx, 31, 65 - h, 49, 65, 2, GREEN, 1);
        }
        const double b[] = {43, 30, 36, 45, 44, 45, 37, 60};
        bolt(p, b, 4, 3, WHITE, 1);
    } else if (!strcmp(n, "akku-voll")) {
        battery(p);
        o->box(ctx, 31, 23, 49, 65, 2, GREEN, 0.75 + 0.25 * sin(t * 2));
        const double c[] = {34, 44, 39, 50, 47, 37};
        bolt(p, c, 3, 3, WHITE, 1);
    } else if (!strcmp(n, "auto")) {
        o->box(ctx, 20, 27, 56, 44, 9, CLOUD, 1);
        o->box(ctx, 8, 40, 72, 58, 7, CLOUD, 1);
        o->box(ctx, 25, 31, 37, 40, 3, BLACK, 1);
        o->box(ctx, 40, 31, 51, 40, 3, BLACK, 1);
        const double wheels[] = {24, 56};
        for (int i = 0; i < 2; i++) {
            o->circle(ctx, wheels[i], 58, 8, BLACK, 1);
            o->circle(ctx, wheels[i], 58, 6, DARK, 1);
        }
        o->circle(ctx, 69, 46, 2.5, YEL, 0.4 + 0.6 * (0.5 + 0.5 * sin(t * 2)));
    } else if (!strcmp(n, "blitz")) {
        const double b[] = {46, 10, 30, 42, 48, 42, 34, 72};
        bolt(p, b, 4, 6, YEL, 0.6 + 0.4 * (0.5 + 0.5 * sin(t * 4)));
    }
}
