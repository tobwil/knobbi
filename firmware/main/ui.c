// The round UI. Layout follows the browser simulator (simulator/index.html) at 2x scale:
// the screen is rebuilt from the model whenever something changes, which is cheap at this rate.
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"

#include "display.h"
#include "haptics.h"
#include "icons.h"
#include "article.h"
#include "image.h"
#include "input.h"
#include "lvgl.h"
#include "model.h"
#include "net.h"
#include "proto.h"
#include "settings.h"
#include "usb.h"
#include "battery.h"
#include "ble.h"
#include "hosts.h"
#include "widget.h"

LV_FONT_DECLARE(font_time_104);
LV_FONT_DECLARE(font_bold_36);
LV_FONT_DECLARE(font_bold_30);
LV_FONT_DECLARE(font_bold_26);
LV_FONT_DECLARE(font_med_26);
LV_FONT_DECLARE(font_med_20);
LV_FONT_DECLARE(font_mono_18);

#define C_BLACK 0x000000
#define C_WHITE 0xFFFFFF
#define C_G1 0xAAAAAA
#define C_G2 0x555555

// PebbleOS look: light pages with black text, one colour per app for its status bar and the
// selected row (black or white text on it, whichever reads better), Pebble 64-colour palette.
#define C_BG 0xFFFFFF
#define C_INK 0x000000
#define C_INK2 0x555555
#define C_INK3 0xAAAAAA
#define C_TRACK 0xDDDDDD
#define APP_CLAUDE 0xFF5500
#define APP_TIMELINE 0x0055AA
#define APP_DECK 0xFFAA00
#define APP_VOLUME 0x00AAAA
#define APP_CONNECTION 0x555555

// Page kinds. Widget pages sit between the timeline and the deck, so the page *position* s_page
// maps to a kind with kind_at(); positions 0..2 are always watch, Claude and timeline.
enum { PAGE_WATCH, PAGE_CLAUDE, PAGE_TIMELINE, PAGE_WIDGET, PAGE_DECK, PAGE_VOLUME, PAGE_CONNECTION };
#define FIXED_PAGES 6

static lv_obj_t *s_root;
static bool s_dirty = true;
static int s_page, s_sel;
static bool s_focus;
static int s_volume = 50;
static bool s_muted;
static int64_t s_flash_ms;
static lv_point_t s_press;
static int64_t s_last_second = -1;
static int64_t s_last_minute = -1;
static int s_read_off, s_read_max;  // reader: scrolled by, and as far as it goes (px)
#define READ_TEXT_SIZE 8192
static char *s_read_text;   // the reader's long text (PSRAM): a feed's whole text, then the article
static int s_read_gen;      // which reader an article belongs to
static char s_read_foot[48];  // the footer once the article is there (or did not come)
static bool s_standby;      // dimmed after SETTINGS.standby_min without input
static bool s_face_night;   // the watch face is in its night colours
static int64_t s_input_ms;  // last turn or touch

static int page_count(void) { return FIXED_PAGES + widget_count(); }

static int kind_at(int pos, int *widget)
{
    int n = widget_count();
    if (pos < PAGE_WIDGET) {
        return pos;
    }
    if (pos < PAGE_WIDGET + n) {
        if (widget) {
            *widget = pos - PAGE_WIDGET;
        }
        return PAGE_WIDGET;
    }
    return pos - n + 1;
}

static int kind(void) { return kind_at(s_page, NULL); }

static int cur_widget(void)
{
    int w = -1;
    kind_at(s_page, &w);
    return w;
}

static const char *WEEKDAYS[] = {"So", "Mo", "Di", "Mi", "Do", "Fr", "Sa"};
static const char *MONTHS[] = {"Jan", "Feb", "Mär", "Apr", "Mai", "Jun", "Jul", "Aug", "Sep", "Okt", "Nov", "Dez"};

void ui_changed(void) { s_dirty = true; }

void ui_widget_changed(const char *id)
{
    if ((kind() == PAGE_WIDGET && strcmp(widget_id(cur_widget()), id) == 0) ||
        (kind() == PAGE_WATCH && strcmp(id, "wetter") == 0)) {
        s_dirty = true;
    }
}

void ui_set_volume(int level, bool muted)
{
    s_volume = level < 0 ? 0 : level > 100 ? 100 : level;
    s_muted = muted;
    s_dirty = true;
}
void ui_overlay_opened(void)
{
    s_read_off = 0;
    s_dirty = true;
}

// ---- drawing helpers --------------------------------------------------------------

static int chord(int y)
{
    float d = (float)(y - 180);
    float c = 180.0f * 180.0f - d * d;
    return c > 0 ? (int)(2.0f * sqrtf(c)) : 0;
}

// Single line label. align CENTER: centred on cx; LEFT: starts at cx; RIGHT: ends at cx.
static lv_obj_t *text(const lv_font_t *font, uint32_t color, const char *s, int cx, int cy, int w,
                      lv_text_align_t align)
{
    lv_obj_t *l = lv_label_create(s_root);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    int h = lv_font_get_line_height(font);
    lv_obj_set_size(l, w, h);
    int x = align == LV_TEXT_ALIGN_LEFT ? cx : align == LV_TEXT_ALIGN_RIGHT ? cx - w : cx - w / 2;
    lv_obj_set_pos(l, x, cy - h / 2);
    lv_label_set_text(l, s);
    return l;
}

// Wrapped block centred vertically on cy (as in the widget editor's preview).
static void block_centered(const lv_font_t *font, uint32_t color, const char *s, int cy, int w, int lines)
{
    lv_obj_t *l = lv_label_create(s_root);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, w);
    lv_label_set_text(l, s);
    lv_obj_update_layout(l);
    int lh = lv_font_get_line_height(font);
    int h = lv_obj_get_height(l);
    if (h > lh * lines) {
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_height(l, lh * lines);
        h = lh * lines;
    }
    lv_obj_set_pos(l, 180 - w / 2, cy - h / 2);
}

static lv_obj_t *rect(int x, int y, int w, int h, int radius, int32_t fill, int32_t border)
{
    lv_obj_t *o = lv_obj_create(s_root);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_opa(o, fill >= 0 ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    if (fill >= 0) {
        lv_obj_set_style_bg_color(o, lv_color_hex(fill), 0);
    }
    if (border >= 0) {
        lv_obj_set_style_border_color(o, lv_color_hex(border), 0);
        lv_obj_set_style_border_width(o, 3, 0);
    }
    return o;
}

static void dot(int cx, int cy, int r, uint32_t color) { rect(cx - r, cy - r, 2 * r, 2 * r, r, color, -1); }

// Arc segment, angles in degrees clockwise from 3 o'clock.
static void arc_ex(int r, int width, int start, int end, uint32_t color, bool rounded)
{
    lv_obj_t *a = lv_arc_create(s_root);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(a, 2 * r, 2 * r);
    lv_obj_set_pos(a, 180 - r, 180 - r);
    lv_arc_set_bg_angles(a, ((start % 360) + 360) % 360, ((end % 360) + 360) % 360);
    lv_obj_set_style_arc_color(a, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, width, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, rounded, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
}

static void arc(int r, int width, int start, int end, uint32_t color) { arc_ex(r, width, start, end, color, false); }

static int luminance(uint32_t c) { return (((c >> 16) & 0xFF) * 299 + ((c >> 8) & 0xFF) * 587 + (c & 0xFF) * 114) / 1000; }

// Text colour that reads on background bg.
static uint32_t fg_on(uint32_t bg) { return luminance(bg) > 140 ? C_INK : C_WHITE; }

// A colour for text on the light pages: too light colours (yellow, white) become black.
static uint32_t ink(uint32_t c) { return luminance(c) > 170 ? C_INK : c; }

static const char *clock_text(char *buf, size_t size)
{
    int64_t now = model_now();
    if (!now) {
        snprintf(buf, size, "--:--");
        return buf;
    }
    time_t t = (time_t)now;
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(buf, size, "%02d:%02d", tm.tm_hour, tm.tm_min);
    return buf;
}

// Status bar of an app page: app colour, the time small on top, the title below.
static void header(const char *title, uint32_t color)
{
    char hm[8];
    rect(0, 0, 360, 86, 0, color, -1);
    text(&font_med_20, fg_on(color), clock_text(hm, sizeof hm), 180, 24, 120, LV_TEXT_ALIGN_CENTER);
    text(&font_bold_30, fg_on(color), title, 180, 58, 250, LV_TEXT_ALIGN_CENTER);
}

static void page_dots(void)
{
    // along the bottom edge of the round screen, like the Pebble Round: a straight row did not fit
    int n = page_count();
    float step = n > 1 ? (56.0f / (n - 1) < 7.0f ? 56.0f / (n - 1) : 7.0f) : 0;  // at most 56 degrees wide
    for (int i = 0; i < n; i++) {
        float a = (90 + ((n - 1) / 2.0f - i) * step) * (float)M_PI / 180.0f;
        int x = 180 + (int)lroundf(168 * cosf(a)), y = 180 + (int)lroundf(168 * sinf(a));
        bool dark = kind() == PAGE_WATCH && s_face_night;  // the face's plane is black at night
        dot(x, y, i == s_page ? 5 : 3, i == s_page ? (dark ? C_WHITE : C_INK) : (dark ? 0x555555 : C_INK3));
    }
}

static void duration(char *buf, size_t size, int64_t since)
{
    int64_t now = model_now();
    if (!now || !since || since > now) {
        buf[0] = '\0';
        return;
    }
    int m = (int)((now - since) / 60);
    if (m < 60) {
        snprintf(buf, size, "%d Min", m);
    } else {
        snprintf(buf, size, "%d h %02d", m / 60, m % 60);
    }
}

static const char *state_word(const session_t *s)
{
    switch (s->state) {
    case SESSION_WORKING: return "arbeitet";
    case SESSION_WAITING: return "wartet";
    case SESSION_DONE: return "fertig";
    default: return "bereit";
    }
}

static bool host_connected(void) { return usb_host_connected() || net_client_connected(); }

// Shortcuts and media keys can reach a Mac: on the cable or over Bluetooth (hosts.c).
static bool keys_ok(void) { return hosts_keys_route() != KEYS_NONE; }

// ---- pages -------------------------------------------------------------------------

static const timeline_item_t *next_meeting(int *minutes)
{
    int64_t now = model_now();
    for (int i = 0; i < M.n_timeline; i++) {
        const timeline_item_t *t = &M.timeline[i];
        if (t->at > now && t->color == COLOR_YELLOW) {
            *minutes = (int)((t->at - now + 59) / 60);
            return t;
        }
    }
    return NULL;
}

// Pebble-style watch face: light face, thick teal ring with black outlines and hour ticks, a
// marker on the ring for the minute, one block on the ring per session, status source and an
// upcoming meeting (like the day/night blocks on the Pebble Round), bold dark text in capitals.
#define FACE_BG 0xC3C7C3
#define FACE_RING 0x00AAAA
#define FACE_INK 0x000000
#define FACE_INK2 0x3A3A3A
#define FACE_MARK 0xFFFFAA
#define FACE_MAX_BLOCKS 8

// Upper-case ASCII and the German umlauts (UTF-8) in place.
static void upper(char *s)
{
    for (unsigned char *p = (unsigned char *)s; *p; p++) {
        if (*p >= 'a' && *p <= 'z') {
            *p -= 32;
        } else if (p[0] == 0xC3 && (p[1] == 0xA4 || p[1] == 0xB6 || p[1] == 0xBC)) {
            p[1] -= 0x20;  // ä ö ü -> Ä Ö Ü
            p++;
        }
    }
}

static void caps(const lv_font_t *font, uint32_t color, const char *s, int cy, int w)
{
    char buf[96];
    snprintf(buf, sizeof buf, "%s", s);
    upper(buf);
    text(font, color, buf, 180, cy, w, LV_TEXT_ALIGN_CENTER);
}

static bool scene_show(const char *name, bool face);
static uint32_t scene_text_on(void);

LV_FONT_DECLARE(font_anton_132);
static int text_width(const lv_font_t *font, const char *s);
static void scene_sun(void);

// "Fenster": the upper half is a window onto the live weather (the sky of the "wetter" widget,
// with sun or moon where they really are), the lower half a calm plane, light by day and black at
// night, and the time sits big on the horizon, outlined in the colour of the plane. The time is
// drawn into an image once a minute, so the weather animation behind it stays smooth.
#define WIN_HORIZON 190

typedef struct {
    uint32_t plane, ink, ink2, accent, accent_text;
} face_colors_t;

static face_colors_t face_colors(bool night)
{
    return night ? (face_colors_t){0x0B0B0B, C_WHITE, 0xAAAAAA, 0xFF5500, 0xFF5500}
                 : (face_colors_t){0xF4F3EE, C_INK, 0x444444, 0x00AAAA, 0x008888};
}

static lv_draw_buf_t *s_time_buf;
static char s_time_key[16];

// The time with an outline: eight offset copies in the plane's colour, the time on top.
static void time_render(const char *hhmm, bool night)
{
    char key[16];
    snprintf(key, sizeof key, "%s%c", hhmm, night ? 'n' : 'd');
    if (s_time_buf && !strcmp(key, s_time_key)) {
        return;
    }
    if (!s_time_buf && !(s_time_buf = lv_draw_buf_create(360, 160, LV_COLOR_FORMAT_ARGB8888, 0))) {
        return;
    }
    snprintf(s_time_key, sizeof s_time_key, "%s", key);
    lv_draw_buf_clear(s_time_buf, NULL);
    lv_obj_t *c = lv_canvas_create(lv_screen_active());
    lv_canvas_set_draw_buf(c, s_time_buf);
    lv_layer_t layer;
    lv_canvas_init_layer(c, &layer);
    face_colors_t fc = face_colors(night);
    int lh = lv_font_get_line_height(&font_anton_132);
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = &font_anton_132;
    d.align = LV_TEXT_ALIGN_CENTER;
    d.text = hhmm;
    static const int8_t OFF[8][2] = {{-5, 0}, {5, 0}, {0, -5}, {0, 5}, {-4, -4}, {4, -4}, {-4, 4}, {4, 4}};
    for (int i = 0; i <= 8; i++) {
        int dx = i < 8 ? OFF[i][0] : 0, dy = i < 8 ? OFF[i][1] : 0;
        d.color = lv_color_hex(i < 8 ? fc.plane : fc.ink);
        lv_area_t area = {dx, (160 - lh) / 2 + dy, 359 + dx, (160 - lh) / 2 + lh + dy};
        lv_draw_label(&layer, &d, &area);
    }
    lv_canvas_finish_layer(c, &layer);
    lv_obj_delete(c);
}

// The battery: a small symbol with its level; red when low, green while it charges.
static void battery_badge(int cx, int cy, uint32_t ink)
{
    int pct = battery_percent();
    bool ext = battery_external();
    uint32_t c = ext ? 0x00AA55 : pct <= 20 ? 0xFF0055 : ink;
    lv_obj_t *o = rect(cx - 13, cy - 7, 24, 14, 3, -1, c);
    lv_obj_set_style_border_width(o, 2, 0);
    rect(cx + 11, cy - 3, 3, 6, 1, c, -1);
    int w = ext ? 18 : (pct * 18 + 50) / 100;
    if (w > 0) {
        rect(cx - 10, cy - 4, w, 8, 1, c, -1);
    }
}

static void page_watch(void)
{
    char buf[96];
    int64_t now = model_now();
    struct tm tm = {0};
    if (now) {
        time_t t = (time_t)now;
        localtime_r(&t, &tm);
    }
    // the weather of the "wetter" widget; without it a clear sky that follows the clock
    static widget_view_t wx;
    bool weather = widget_view_of("wetter", &wx) && wx.value[0];
    const char *scene = weather ? (wx.scene[0] ? wx.scene : wx.icon) : NULL;
    bool night = scene ? strstr(scene, "nacht") != NULL : (now && (tm.tm_hour < 7 || tm.tm_hour >= 18));
    if (!scene || !scene[0]) {
        scene = night ? "sonne-nacht" : "sonne";
    }
    s_face_night = night;
    face_colors_t fc = face_colors(night);
    if (!scene_show(scene, true)) {
        rect(0, 0, 360, 360, 0, fc.plane, -1);
    }
    scene_sun();

    // Claude, status sources and an upcoming meeting: a small pill in the sky
    int waiting = 0, working = 0;
    for (int i = 0; i < model_session_count(); i++) {
        session_t *ss = model_session_at(i);
        waiting += ss->state == SESSION_WAITING;
        working += ss->state == SESSION_WORKING;
    }
    int minutes = 0;
    const timeline_item_t *meet = next_meeting(&minutes);
    buf[0] = '\0';
    uint32_t dot_color = 0;
    if (waiting) {
        snprintf(buf, sizeof buf, waiting == 1 ? "Claude wartet" : "%d warten", waiting);
        dot_color = COLOR_BLUE;
    } else if (working) {
        snprintf(buf, sizeof buf, working == 1 ? "Claude arbeitet" : "%d arbeiten", working);
        dot_color = COLOR_ORANGE;
    } else if (meet && minutes < 60) {
        snprintf(buf, sizeof buf, "%s in %d Min", meet->title, minutes);
        dot_color = COLOR_YELLOW;
    } else if (battery_percent() >= 0 && battery_percent() <= 15 && !battery_external()) {
        snprintf(buf, sizeof buf, "Akku laden");
        dot_color = 0xFF0055;
    } else if (!host_connected() && net_state() != NET_ONLINE) {
        snprintf(buf, sizeof buf, "Nicht verbunden");
    }
    upper(buf);
    int n_status = M.n_status > 5 ? 5 : M.n_status;
    if (buf[0] || n_status) {
        int tw = buf[0] ? text_width(&font_bold_26, buf) : 0;
        if (tw > 200) {
            tw = 200;
        }
        int dots = (dot_color ? 1 : 0) + n_status;
        int w = 28 + tw + dots * 16 + (buf[0] && dots ? 6 : 0);
        int x = 180 - w / 2;
        lv_obj_t *pill = rect(x, 44, w, 34, 17, C_BLACK, -1);
        lv_obj_set_style_bg_opa(pill, LV_OPA_50, 0);
        int cx = x + 14;
        if (dot_color) {
            dot(cx + 5, 61, 5, dot_color);
            cx += 16;
        }
        for (int i = 0; i < n_status; i++) {
            dot(cx + 5, 61, 5, M.status[i].color);
            cx += 16;
        }
        if (buf[0]) {
            text(&font_bold_26, C_WHITE, buf, cx + (dots ? 6 : 0), 61, tw + 2, LV_TEXT_ALIGN_LEFT);
        }
    }

    // the battery, small at the top edge
    if (battery_percent() >= 0) {
        char pct[16];
        snprintf(pct, sizeof pct, battery_external() ? "lädt" : "%d %%", battery_percent());
        int tw = text_width(&font_med_20, pct), w = 26 + 6 + tw + 20;
        lv_obj_t *bp = rect(180 - w / 2, 12, w, 26, 13, C_BLACK, -1);
        lv_obj_set_style_bg_opa(bp, LV_OPA_50, 0);
        battery_badge(180 - w / 2 + 10 + 13, 25, C_WHITE);
        text(&font_med_20, C_WHITE, pct, 180 - w / 2 + 10 + 26 + 6, 25, tw + 2, LV_TEXT_ALIGN_LEFT);
    }

    // the time on the horizon
    if (now) {
        snprintf(buf, sizeof buf, "%02d:%02d", tm.tm_hour, tm.tm_min);
    } else {
        snprintf(buf, sizeof buf, "--:--");
    }
    time_render(buf, night);
    if (s_time_buf) {
        lv_obj_t *img = lv_image_create(s_root);
        lv_image_set_src(img, s_time_buf);
        lv_obj_set_pos(img, 0, WIN_HORIZON - 80);
    }
    if (now) {
        snprintf(buf, sizeof buf, "%s, %d. %s", WEEKDAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon]);
        caps(&font_bold_26, fc.ink2, buf, 278, 240);
    }
    if (weather) {
        char cond[64];
        snprintf(cond, sizeof cond, "%s", wx.sub);
        char *sep = strstr(cond, " · ");
        if (sep) {
            *sep = '\0';
        }
        snprintf(buf, sizeof buf, "%s%s %s", wx.value, wx.unit, cond);
        caps(&font_bold_26, fc.accent_text, buf, 312, 220);
    }
}

static void page_claude(void)
{
    header("Claude", APP_CLAUDE);
    int n = model_session_count();
    if (!n) {
        text(&font_med_26, C_INK2, "Keine Sitzungen", 180, 190, 260, LV_TEXT_ALIGN_CENTER);
        return;
    }
    int first = s_focus ? s_sel - 1 : 0;
    if (first > n - 3) {
        first = n - 3;
    }
    if (first < 0) {
        first = 0;
    }
    for (int row = 0; row < 3 && first + row < n; row++) {
        int i = first + row, cy = 128 + row * 60;
        session_t *s = model_session_at(i);
        int w = chord(cy) - 24, x0 = 180 - w / 2;
        bool sel = s_focus && s_sel == i;
        if (sel) {
            rect(x0, cy - 28, w, 56, 8, APP_CLAUDE, -1);
        }
        rect(x0 + 18, cy - 8, 16, 16, 8, model_session_color(s), C_INK);
        text(&font_bold_26, sel ? fg_on(APP_CLAUDE) : C_INK, s->name, x0 + 44, cy - 11, w - 64, LV_TEXT_ALIGN_LEFT);
        char sub[64], dur[16];
        duration(dur, sizeof dur, s->since);
        snprintf(sub, sizeof sub, "%s · %s%s%s", s->cloud ? "Cloud" : "lokal", state_word(s), dur[0] ? " · " : "", dur);
        text(&font_med_20, sel ? fg_on(APP_CLAUDE) : C_INK2, sub, x0 + 44, cy + 15, w - 64, LV_TEXT_ALIGN_LEFT);
    }
    text(&font_med_20, C_INK2, s_focus ? "Tippen öffnet" : "Tippen zum Auswählen", 180, 312, 220, LV_TEXT_ALIGN_CENTER);
}

static void page_timeline(void)
{
    header("Timeline", APP_TIMELINE);
    if (!M.n_timeline) {
        text(&font_med_26, C_INK2, "Noch nichts los", 180, 190, 260, LV_TEXT_ALIGN_CENTER);
        return;
    }
    int64_t now = model_now();
    int base = s_focus ? s_sel : model_timeline_now_index();
    rect(103, 96, 3, 196, 0, C_INK3, -1);
    for (int o = -1; o <= 1; o++) {
        int i = base + o;
        if (i < 0 || i >= M.n_timeline) {
            continue;
        }
        const timeline_item_t *e = &M.timeline[i];
        int cy = 192 + o * 66, hw = chord(cy) / 2 - 16;
        bool past = e->at <= now;
        bool sel = s_focus && o == 0;
        if (sel) {
            rect(180 - hw, cy - 30, 2 * hw, 60, 8, APP_TIMELINE, -1);
        }
        uint32_t fg = fg_on(APP_TIMELINE);
        char hm[8] = "";
        if (e->at) {
            time_t t = (time_t)e->at;
            struct tm tm;
            localtime_r(&t, &tm);
            snprintf(hm, sizeof hm, "%02d:%02d", tm.tm_hour, tm.tm_min);
        }
        text(&font_med_20, sel ? fg : past ? C_INK3 : C_INK2, hm, 90, cy + 6, 60, LV_TEXT_ALIGN_RIGHT);
        rect(96, cy - 8, 16, 16, 8, past ? C_INK3 : e->color, C_INK);
        int w = 180 + hw - 10 - 122;
        text(&font_bold_26, sel ? fg : past ? C_INK2 : C_INK, e->title, 122, cy - 11, w, LV_TEXT_ALIGN_LEFT);
        text(&font_med_20, sel ? fg : C_INK2, e->sub, 122, cy + 15, w, LV_TEXT_ALIGN_LEFT);
    }
    text(&font_med_20, C_INK2, s_focus ? "Tippen öffnet" : "Tippen zum Scrollen", 180, 312, 220, LV_TEXT_ALIGN_CENTER);
}

// ---- deck: keys in a ring, like a Stream Deck on a round screen --------------------------------
// Turning picks a key, tapping the middle presses it, tapping a key presses it straight away.
// A dial key ("Lautstärke", "Tabs wechseln") hands the knob to the app until the next tap.

#define DECK_R 144     // ring radius of the small keys on the rim
#define DECK_KEY_R 20  // their radius
#define DECK_MID_Y 148 // the big key in the middle
static int s_dial = -1;    // index of the dial key being turned, -1 = none
static int s_dial_pos;     // steps turned since the dial started (moves the marker on the rim)

static void deck_key_pos(int i, int n, int *x, int *y)
{
    // an even count turns by half a step, so no key sits at the bottom under the page dots
    float a = (-90.0f + 360.0f * ((float)i + (n % 2 ? 0.0f : 0.5f)) / (float)n) * (float)M_PI / 180.0f;
    *x = 180 + (int)lroundf(DECK_R * cosf(a));
    *y = 180 + (int)lroundf(DECK_R * sinf(a));
}

static void arc_at(int cx, int cy, int r, int width, int start, int end, uint32_t color)
{
    lv_obj_t *a = lv_arc_create(s_root);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(a, 2 * r, 2 * r);
    lv_obj_set_pos(a, cx - r, cy - r);
    lv_arc_set_bg_angles(a, ((start % 360) + 360) % 360, ((end % 360) + 360) % 360);
    lv_obj_set_style_arc_color(a, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, width, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(a, 0, 0);
}

// A bar of w × h centred on cx, cy, turned by deg degrees.
static void bar(int cx, int cy, int w, int h, int deg, uint32_t color)
{
    lv_obj_t *o = rect(cx - w / 2, cy - h / 2, w, h, w < h ? w / 2 : h / 2, color, -1);
    if (deg) {
        lv_obj_set_style_transform_pivot_x(o, w / 2, 0);
        lv_obj_set_style_transform_pivot_y(o, h / 2, 0);
        lv_obj_set_style_transform_rotation(o, deg * 10, 0);
    }
}

static void icon_mic(int cx, int cy, uint32_t c)
{
    rect(cx - 6, cy - 16, 12, 20, 6, c, -1);
    arc_at(cx, cy - 6, 11, 3, 0, 180, c);
    bar(cx, cy + 9, 3, 7, 0, c);
    bar(cx, cy + 13, 14, 3, 0, c);
}

// Draws deck symbol `name` (protocol.ICONS) at cx, cy; unknown names show the label's first letters.
static void deck_icon(const char *name, const char *label, int cx, int cy, uint32_t c, uint32_t bg)
{
    static const struct {
        const char *name, *sym;
    } SYM[] = {
        {"play", LV_SYMBOL_PLAY}, {"pause", LV_SYMBOL_PAUSE}, {"next", LV_SYMBOL_NEXT}, {"prev", LV_SYMBOL_PREV},
        {"stop", LV_SYMBOL_STOP}, {"mute", LV_SYMBOL_MUTE}, {"volume", LV_SYMBOL_VOLUME_MAX},
        {"music", LV_SYMBOL_AUDIO}, {"camera", LV_SYMBOL_VIDEO}, {"phone", LV_SYMBOL_CALL},
        {"share", LV_SYMBOL_UPLOAD}, {"plus", LV_SYMBOL_PLUS}, {"minus", LV_SYMBOL_MINUS},
        {"close", LV_SYMBOL_CLOSE}, {"reload", LV_SYMBOL_REFRESH}, {"back", LV_SYMBOL_LEFT},
        {"forward", LV_SYMBOL_RIGHT}, {"up", LV_SYMBOL_UP}, {"down", LV_SYMBOL_DOWN}, {"reopen", LV_SYMBOL_LOOP},
        {"shuffle", LV_SYMBOL_SHUFFLE}, {"save", LV_SYMBOL_SAVE}, {"sidebar", LV_SYMBOL_BARS},
        {"list", LV_SYMBOL_LIST}, {"ok", LV_SYMBOL_OK}, {"send", LV_SYMBOL_UPLOAD}, {"enter", LV_SYMBOL_NEW_LINE},
        {"terminal", LV_SYMBOL_KEYBOARD}, {"trash", LV_SYMBOL_TRASH}, {"home", LV_SYMBOL_HOME},
        {"bolt", LV_SYMBOL_CHARGE}, {"settings", LV_SYMBOL_SETTINGS}, {"bell", LV_SYMBOL_BELL},
        {"eye", LV_SYMBOL_EYE_OPEN}, {"power", LV_SYMBOL_POWER}, {"image", LV_SYMBOL_IMAGE},
        {"file", LV_SYMBOL_FILE}, {"folder", LV_SYMBOL_DIRECTORY}, {"download", LV_SYMBOL_DOWNLOAD},
        {"upload", LV_SYMBOL_UPLOAD}, {"edit", LV_SYMBOL_EDIT}, {"chat", LV_SYMBOL_EDIT},
        {"mail", LV_SYMBOL_ENVELOPE}, {"copy", LV_SYMBOL_COPY}, {"paste", LV_SYMBOL_PASTE}, {"cut", LV_SYMBOL_CUT},
        {"warning", LV_SYMBOL_WARNING}, {"wifi", LV_SYMBOL_WIFI}, {"eject", LV_SYMBOL_EJECT},
    };
    for (size_t i = 0; i < sizeof SYM / sizeof SYM[0]; i++) {
        if (!strcmp(name, SYM[i].name)) {
            text(&lv_font_montserrat_28, c, SYM[i].sym, cx, cy, 48, LV_TEXT_ALIGN_CENTER);
            return;
        }
    }
    if (!strcmp(name, "mic") || !strcmp(name, "mic-off")) {
        icon_mic(cx, cy, c);
        if (name[3]) {
            bar(cx, cy - 1, 4, 36, -45, bg);  // a gap, then the stroke
            bar(cx, cy - 1, 3, 34, -45, c);
        }
    } else if (!strcmp(name, "lock")) {
        arc_at(cx, cy - 6, 9, 4, 180, 360, c);
        bar(cx - 7, cy - 4, 4, 8, 0, c);
        bar(cx + 7, cy - 4, 4, 8, 0, c);
        rect(cx - 12, cy - 2, 24, 18, 4, c, -1);
    } else if (!strcmp(name, "search")) {
        lv_obj_t *o = rect(cx - 13, cy - 13, 20, 20, 10, -1, c);
        lv_obj_set_style_border_color(o, lv_color_hex(c), 0);
        bar(cx + 7, cy + 7, 5, 13, -45, c);
    } else if (!strcmp(name, "hand")) {
        rect(cx - 9, cy - 1, 18, 17, 6, c, -1);
        for (int f = 0; f < 4; f++) {
            bar(cx - 7 + f * 5 - (f == 3), cy - 7 - (f == 1 || f == 2) * 2, 4, 14, 0, c);
        }
        bar(cx - 11, cy + 4, 4, 11, 35, c);
    } else if (!strcmp(name, "tabs")) {
        rect(cx - 9, cy - 13, 22, 16, 3, -1, c);
        rect(cx - 14, cy - 6, 22, 16, 3, c, -1);
    } else if (!strcmp(name, "bookmark")) {
        rect(cx - 9, cy - 13, 18, 26, 2, c, -1);
        bar(cx, cy + 14, 12, 12, 45, bg);
    } else if (!strcmp(name, "dial")) {  // a knob: ring and marker
        arc_at(cx, cy, 14, 4, 135, 405, c);
        bar(cx, cy - 9, 4, 9, 0, c);
    } else {
        char two[8] = "";
        int n = 0;
        for (const char *p = label; *p && n < 2; p++) {
            if (*p != ' ') {  // first two characters, UTF-8 whole
                int len = (*p & 0xE0) == 0xC0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : 1;
                if ((size_t)(strlen(two) + len) < sizeof two) {
                    strncat(two, p, len);
                }
                p += len - 1;
                n++;
            }
        }
        text(&font_bold_26, c, two, cx, cy, 56, LV_TEXT_ALIGN_CENTER);
    }
}

static uint32_t deck_fill(const action_t *a)
{
    if (a->has_state && a->st_color) {
        return a->st_color;
    }
    return a->has_state && !a->on && a->kind == ACTION_MAC ? C_TRACK : a->color;  // generic off: grey
}

// Draws the icon scaled by scale/256 (layer transform), for the big key in the middle.
static void deck_icon_scaled(const char *name, const char *label, int cx, int cy, uint32_t c, uint32_t bg, int scale)
{
    lv_obj_t *box = lv_obj_create(s_root);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(box, 64, 64);
    lv_obj_set_pos(box, cx - 32, cy - 32);
    lv_obj_set_style_transform_pivot_x(box, 32, 0);
    lv_obj_set_style_transform_pivot_y(box, 32, 0);
    lv_obj_set_style_transform_scale(box, scale, 0);
    lv_obj_t *root = s_root;
    s_root = box;
    deck_icon(name, label, 32, 32, c, bg);
    s_root = root;
}

static const char *deck_icon_name(const action_t *a) { return a->has_state && a->st_icon[0] ? a->st_icon : a->icon; }

// A small key on the rim: grey and quiet; the chosen one in its colour.
static void deck_key(const action_t *a, int cx, int cy, bool sel, bool dim)
{
    bool off = a->has_state && !a->on && !a->st_color;
    uint32_t fill = sel && !dim ? deck_fill(a) : 0xF0F0F0;
    dot(cx, cy, DECK_KEY_R, fill);
    uint32_t fg = sel && !dim ? fg_on(fill) : dim || off ? C_INK3 : C_INK2;
    deck_icon_scaled(deck_icon_name(a), a->label, cx, cy, fg, fill, 180);
}

static void page_deck(void)
{
    if (!M.n_actions) {
        text(&font_bold_30, C_INK, M.app[0] ? M.app : "Deck", 180, 150, 260, LV_TEXT_ALIGN_CENTER);
        text(&font_med_26, C_INK2, "Keine Aktionen", 180, 194, 260, LV_TEXT_ALIGN_CENTER);
        text(&font_med_20, C_INK3, "knobd verbinden", 180, 226, 260, LV_TEXT_ALIGN_CENTER);
        return;
    }
    if (s_dial >= M.n_actions || (s_dial >= 0 && M.actions[s_dial].kind != ACTION_DIAL)) {
        s_dial = -1;  // a new profile came in
    }
    int n = M.n_actions;
    if (s_sel >= n) {
        s_sel = 0;
    }
    bool flash = model_uptime_ms() - s_flash_ms < 500;
    int sel = s_dial >= 0 ? s_dial : s_focus ? s_sel : -1;
    if (s_dial >= 0) {  // the rim becomes the dial: a marker moves with every step
        const action_t *d = &M.actions[s_dial];
        arc_ex(176, 6, 0, 359, C_TRACK, false);
        int at = -90 + s_dial_pos * 15;
        arc_ex(176, 6, at - 8, at + 8, d->color, true);
    }
    for (int i = 0; i < n; i++) {
        int x, y;
        deck_key_pos(i, n, &x, &y);
        deck_key(&M.actions[i], x, y, i == sel, s_dial >= 0 && i != s_dial);
    }
    char hint[48];
    if (sel < 0) {  // not chosen yet: the profile, and how to start
        text(&font_bold_30, C_INK, M.app[0] ? M.app : "Deck", 180, 160, 200, LV_TEXT_ALIGN_CENTER);
        text(&font_med_20, C_INK2, "Tippen wählt Tasten", 180, 198, 190, LV_TEXT_ALIGN_CENTER);
        return;
    }
    // the middle: the chosen key, big, with its name and what a tap does
    const action_t *a = &M.actions[sel];
    const char *label = a->has_state && a->st_label[0] ? a->st_label : a->label;
    uint32_t fill = flash && s_dial < 0 ? C_INK : deck_fill(a);
    text(&font_med_20, C_INK3, M.app, 180, 74, 150, LV_TEXT_ALIGN_CENTER);
    dot(180, DECK_MID_Y, 50, fill);
    deck_icon_scaled(deck_icon_name(a), a->label, 180, DECK_MID_Y, fg_on(fill), fill, 400);
    text(&font_bold_26, C_INK, label[0] ? label : "Taste", 180, 224, 190, LV_TEXT_ALIGN_CENTER);
    if (s_dial >= 0) {
        snprintf(hint, sizeof hint, "Tippen: fertig");
    } else if (flash) {
        snprintf(hint, sizeof hint, "Ausgeführt");
    } else if (a->kind != ACTION_MAC && !keys_ok()) {
        snprintf(hint, sizeof hint, "Kabel oder Bluetooth");
    } else if (a->kind == ACTION_DIAL) {
        snprintf(hint, sizeof hint, "Tippen: Drehrad");
    } else {
        snprintf(hint, sizeof hint, "Tippen führt aus");
    }
    text(&font_med_20, flash && s_dial < 0 ? C_INK : C_INK3, hint, 180, 256, 150, LV_TEXT_ALIGN_CENTER);
}

// Index of the deck key under x, y, or -1.
static int deck_hit(int x, int y)
{
    int n = M.n_actions, r = DECK_KEY_R + 8;
    for (int i = 0; i < n; i++) {
        int kx, ky;
        deck_key_pos(i, n, &kx, &ky);
        if ((x - kx) * (x - kx) + (y - ky) * (y - ky) <= r * r) {
            return i;
        }
    }
    return -1;
}

static void deck_fire(int i)
{
    const action_t *a = &M.actions[i];
    s_sel = i;
    if (a->kind == ACTION_DIAL) {
        s_dial = i;
        s_dial_pos = 0;
        haptics_play(1);
        return;
    }
    bool ok = a->kind == ACTION_KEYS ? usb_send_keys(a->arg) : a->kind == ACTION_MEDIA ? usb_send_media(a->arg) : true;
    if (ok) {
        proto_send_action(a);
        s_flash_ms = model_uptime_ms();
        haptics_play(1);
    }
}

static void deck_tap(int x, int y)
{
    if (s_dial >= 0) {  // any tap ends the dial
        s_dial = -1;
        haptics_play(1);
        return;
    }
    int hit = deck_hit(x, y);
    if (hit >= 0) {
        s_focus = true;
        deck_fire(hit);
    } else if (!s_focus) {
        s_focus = true;
        s_sel = 0;
    } else if (s_sel < M.n_actions) {
        deck_fire(s_sel);
    }
}

static void page_volume(void)
{
    arc(132, 18, 135, 45, C_TRACK);
    if (s_volume > 0) {
        arc(132, 18, 135, 135 + 270 * s_volume / 100, s_muted ? C_INK3 : APP_VOLUME);
    }
    char buf[16];
    if (s_muted) {
        text(&font_bold_36, C_INK, "stumm", 180, 186, 200, LV_TEXT_ALIGN_CENTER);
    } else {
        snprintf(buf, sizeof buf, "%d", s_volume);
        text(&font_time_104, C_INK, buf, 180, 182, 200, LV_TEXT_ALIGN_CENTER);
    }
    text(&font_bold_26, C_INK2, "Lautstärke", 180, 254, 200, LV_TEXT_ALIGN_CENTER);
    if (!keys_ok()) {
        text(&font_med_20, C_INK3, "Kabel oder Bluetooth", 180, 318, 220, LV_TEXT_ALIGN_CENTER);
        return;
    }
    if (s_focus) {
        text(&font_med_20, C_INK, "Drehen regelt", 180, 286, 180, LV_TEXT_ALIGN_CENTER);
    }
    text(&font_med_20, C_INK2, s_focus ? "Tippen: stumm" : "Tippen zum Regeln", 180, 318, 200, LV_TEXT_ALIGN_CENTER);
}

// ---- settings page --------------------------------------------------------------------
// Not focused: the list of settings. A tap focuses it, turning picks a row, a tap opens the row's
// screen, a swipe to the right goes back one step. Wi-Fi: scan, pick a network with the knob, enter
// the password on a character wheel (turn picks, tap takes), join and show the result.

typedef enum {
    SET_MENU, SET_SCAN, SET_PASS, SET_JOIN, SET_BRIGHT, SET_STANDBY, SET_INFO, SET_HOTSPOT, SET_WEB, SET_BT, SET_PAIR, SET_MACS
} set_screen_t;
enum { ROW_WIFI, ROW_BT, ROW_MAC, ROW_WEB, ROW_BRIGHT, ROW_STANDBY, ROW_HAPTICS, ROW_INFO, ROW_HOTSPOT, SET_ROWS };
static const char *const SET_LABELS[SET_ROWS] = {"WLAN", "Bluetooth", "Mac", "Web-App", "Helligkeit", "Standby",
                                                 "Vibration", "Info", "Hotspot"};
enum { BT_ROW_ON, BT_ROW_PAIR, BT_ROW_FORGET, BT_ROWS };
static bool s_forget_armed;  // "Vergessen" wants a second tap
static const uint8_t STANDBY_STEPS[] = {0, 1, 2, 5, 10, 30};
static const char *const PW_GROUPS[] = {"abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "0123456789",
                                        " .-_@!?#$%&*+=/:;,'\"()[]{}<>~^|\\`"};
static const char *const PW_GROUP_NAMES[] = {"abc", "ABC", "123", "#+="};
#define PW_N_GROUPS 4

static set_screen_t s_set;
static int s_set_sel;  // highlighted row of the settings or the network list
static char s_join_ssid[33];
static char s_pw[65];
static int s_pw_group, s_pw_pos;
static int64_t s_join_ms;

static void set_value(int row, char *buf, size_t size)
{
    switch (row) {
    case ROW_WIFI:
        snprintf(buf, size, "%s", net_state() == NET_ONLINE ? net_ssid()
                                  : net_state() == NET_CONNECTING ? "verbindet …" : "nicht eingerichtet");
        break;
    case ROW_WEB: snprintf(buf, size, "%s", net_state() == NET_ONLINE ? "knobbi.local" : "braucht WLAN"); break;
    case ROW_BT:
        if (!SETTINGS.bt_on) {
            snprintf(buf, size, "aus");
        } else if (ble_connected()) {
            ble_peer_name(buf, size);
        } else {
            snprintf(buf, size, "%s", ble_bond_count() ? "nicht verbunden" : "nicht gekoppelt");
        }
        break;
    case ROW_MAC: {
        int o = hosts_owner();
        if (o < 0) {
            snprintf(buf, size, "–");
        } else {
            snprintf(buf, size, "%s%s", hosts_name(o)[0] ? hosts_name(o) : o == HOST_USB ? "per USB" : "per WLAN",
                     hosts_count() > 1 ? " +" : "");
        }
        break;
    }
    case ROW_BRIGHT: snprintf(buf, size, "%d %%", SETTINGS.brightness); break;
    case ROW_STANDBY:
        if (SETTINGS.standby_min) {
            snprintf(buf, size, "nach %d Min", SETTINGS.standby_min);
        } else {
            snprintf(buf, size, "aus");
        }
        break;
    case ROW_HAPTICS: snprintf(buf, size, "%s", SETTINGS.haptics ? "an" : "aus"); break;
    case ROW_INFO: snprintf(buf, size, "%s", FIRMWARE_VERSION); break;
    default: snprintf(buf, size, "%s", net_setup_active() ? "offen" : "per Handy"); break;
    }
}

// A scrolling list of up to four rows with label left and value right, the selected row filled.
static void list_rows(int n, int sel, void (*row)(int i, const char **label, char *value, size_t size))
{
    int first = sel - 1;
    if (first > n - 4) {
        first = n - 4;
    }
    if (first < 0) {
        first = 0;
    }
    for (int r = 0; r < 4 && first + r < n; r++) {
        int i = first + r, cy = 118 + r * 52;
        int w = chord(cy > 180 ? cy + 25 : cy - 25) - 20, x0 = 180 - w / 2;  // the bar's corners stay inside
        bool on = i == sel;
        if (on) {
            rect(x0, cy - 25, w, 50, 8, APP_CONNECTION, -1);
        }
        const char *label;
        char value[40];
        row(i, &label, value, sizeof value);
        uint32_t fg = on ? fg_on(APP_CONNECTION) : C_INK;
        text(&font_bold_26, fg, label, x0 + 16, cy, w * 3 / 5, LV_TEXT_ALIGN_LEFT);
        text(&font_med_20, on ? fg : C_INK2, value, x0 + w - 16, cy + 2, w * 2 / 5 - 8, LV_TEXT_ALIGN_RIGHT);
    }
}

static void menu_row(int i, const char **label, char *value, size_t size)
{
    *label = SET_LABELS[i];
    set_value(i, value, size);
}

static void scan_row(int i, const char **label, char *value, size_t size)
{
    const net_ap_t *ap = net_scan_ap(i);
    if (!ap) {
        *label = "Erneut suchen";
        value[0] = '\0';
        return;
    }
    *label = ap->ssid;
    if (net_state() == NET_ONLINE && strcmp(ap->ssid, net_ssid()) == 0) {
        snprintf(value, size, "verbunden");
    } else {
        snprintf(value, size, "%s%s", ap->rssi > -60 ? "stark" : ap->rssi > -72 ? "gut" : "schwach",
                 ap->open ? " · offen" : "");
    }
}

static void bt_row(int i, const char **label, char *value, size_t size)
{
    switch (i) {
    case BT_ROW_ON: *label = "Bluetooth"; snprintf(value, size, "%s", SETTINGS.bt_on ? "an" : "aus"); break;
    case BT_ROW_PAIR: *label = "Mac koppeln"; snprintf(value, size, "%s", ble_connected() ? "verbunden" : ""); break;
    default:
        *label = "Vergessen";
        if (s_forget_armed) {
            snprintf(value, size, "nochmal tippen");
        } else {
            snprintf(value, size, "%d Mac%s", ble_bond_count(), ble_bond_count() == 1 ? "" : "s");
        }
        break;
    }
}

static int mac_hosts(int *out)  // the connected Macs, owner first
{
    int n = 0, o = hosts_owner();
    if (o >= 0 && hosts_is_up(o)) {
        out[n++] = o;
    }
    for (int h = 0; h < HOSTS; h++) {
        if (h != o && hosts_is_up(h)) {
            out[n++] = h;
        }
    }
    return n;
}

static void mac_row(int i, const char **label, char *value, size_t size)
{
    int list[HOSTS];
    int n = mac_hosts(list);
    if (i >= n) {
        *label = "";
        value[0] = '\0';
        return;
    }
    int h = list[i];
    *label = hosts_name(h)[0] ? hosts_name(h) : "Mac";
    snprintf(value, size, "%s", h == hosts_owner() ? "hat den Knopf" : h == HOST_USB ? "USB" : "WLAN");
}

static void settings_pair(void)
{
    char buf[64];
    header("Bluetooth", APP_CONNECTION);
    int left = ble_pair_seconds_left();
    if (left > 0) {
        text(&font_bold_26, C_INK, "Am Mac:", 180, 124, 280, LV_TEXT_ALIGN_CENTER);
        text(&font_med_26, C_INK, "Systemeinstellungen", 180, 160, 290, LV_TEXT_ALIGN_CENTER);
        text(&font_med_26, C_INK, "dort Bluetooth", 180, 192, 290, LV_TEXT_ALIGN_CENTER);
        text(&font_bold_26, C_INK, "„Knobbi“ verbinden", 180, 230, 290, LV_TEXT_ALIGN_CENTER);
        snprintf(buf, sizeof buf, "noch %d s · Tippen: abbrechen", left);
        text(&font_med_20, C_INK2, buf, 180, 300, 260, LV_TEXT_ALIGN_CENTER);
    } else if (ble_connected()) {
        char name[32];
        ble_peer_name(name, sizeof name);
        text(&font_bold_36, 0x00AA55, "Gekoppelt", 180, 160, 260, LV_TEXT_ALIGN_CENTER);
        text(&font_med_26, C_INK, name, 180, 204, 280, LV_TEXT_ALIGN_CENTER);
        text(&font_med_20, C_INK2, "Tippen: fertig", 180, 300, 220, LV_TEXT_ALIGN_CENTER);
    } else {
        text(&font_bold_36, C_INK2, "Abgelaufen", 180, 170, 260, LV_TEXT_ALIGN_CENTER);
        text(&font_med_20, C_INK2, "Tippen: zurück", 180, 300, 220, LV_TEXT_ALIGN_CENTER);
    }
}

static void settings_pass(void)
{
    header(s_join_ssid, APP_CONNECTION);
    size_t len = strlen(s_pw);
    rect(44, 100, 272, 40, 8, C_TRACK, -1);
    text(&font_mono_18, len ? C_INK : C_INK3, len ? (len > 22 ? s_pw + len - 22 : s_pw) : "Passwort", 180, 120, 256,
         LV_TEXT_ALIGN_CENTER);
    const char *g = PW_GROUPS[s_pw_group];
    int n = (int)strlen(g);
    for (int o = -3; o <= 3; o++) {
        char c = g[((s_pw_pos + o) % n + n) % n];
        char label[8];
        snprintf(label, sizeof label, c == ' ' ? "Leer" : "%c", c);
        int x = 180 + o * 46;
        if (o == 0) {
            rect(x - (c == ' ' ? 40 : 30), 158, c == ' ' ? 80 : 60, 60, 10, APP_CONNECTION, -1);
            text(&font_bold_36, fg_on(APP_CONNECTION), label, x, 188, 76, LV_TEXT_ALIGN_CENTER);
        } else {
            text(&font_med_26, o == -1 || o == 1 ? C_INK2 : C_INK3, label, x, 188, 44, LV_TEXT_ALIGN_CENTER);
        }
    }
    const char *buttons[] = {PW_GROUP_NAMES[(s_pw_group + 1) % PW_N_GROUPS], "Löschen", "Fertig"};
    for (int i = 0; i < 3; i++) {
        int x = 100 + i * 80;
        bool done = i == 2;
        rect(x - 37, 240, 74, 44, 22, done ? APP_CONNECTION : C_TRACK, -1);
        text(&font_bold_26, done ? fg_on(APP_CONNECTION) : C_INK, buttons[i], x, 262, 70, LV_TEXT_ALIGN_CENTER);
    }
    text(&font_med_20, C_INK2, "Drehen wählt · Tippen übernimmt", 180, 312, 250, LV_TEXT_ALIGN_CENTER);
}

static bool join_online(void) { return net_state() == NET_ONLINE && strcmp(net_ssid(), s_join_ssid) == 0; }

static bool join_failed(void)
{
    int64_t ms = model_uptime_ms() - s_join_ms;
    return !join_online() && ((net_last_reason() && ms > 4000) || ms > 25000);
}

static void settings_join(void)
{
    char buf[96];
    header(s_join_ssid, APP_CONNECTION);
    if (join_online()) {
        text(&font_bold_36, 0x00AA55, "Verbunden", 180, 150, 260, LV_TEXT_ALIGN_CENTER);
        text(&font_med_20, C_INK2, "Web-App im Browser:", 180, 196, 280, LV_TEXT_ALIGN_CENTER);
        snprintf(buf, sizeof buf, "knobbi.local · %s", net_ip());
        text(&font_bold_26, C_INK, buf, 180, 226, 300, LV_TEXT_ALIGN_CENTER);
        text(&font_med_20, C_INK2, "Tippen: fertig", 180, 312, 220, LV_TEXT_ALIGN_CENTER);
    } else if (join_failed()) {
        int r = net_last_reason();
        const char *why = r == 15 || r == 202 || r == 204 || r == 2 ? "Passwort falsch?"
                          : r == 201                                ? "Netz nicht gefunden (nur 2,4 GHz)"
                                                                    : "Der Router antwortet nicht";
        text(&font_bold_36, 0xFF0055, "Keine Verbindung", 180, 160, 280, LV_TEXT_ALIGN_CENTER);
        text(&font_med_26, C_INK2, why, 180, 204, 290, LV_TEXT_ALIGN_CENTER);
        text(&font_med_20, C_INK2, "Tippen: Passwort ändern", 180, 312, 240, LV_TEXT_ALIGN_CENTER);
    } else {
        int s = (int)((model_uptime_ms() - s_join_ms) / 1000);
        text(&font_bold_36, C_INK, "Verbinde …", 180, 170, 260, LV_TEXT_ALIGN_CENTER);
        snprintf(buf, sizeof buf, "%d s", s);
        text(&font_med_20, C_INK2, buf, 180, 210, 100, LV_TEXT_ALIGN_CENTER);
    }
}

static void settings_value(const char *title, const char *value, const char *unit, int percent, uint32_t color)
{
    arc(132, 18, 135, 45, C_TRACK);
    if (percent > 0) {
        arc(132, 18, 135, 135 + 270 * percent / 100, color);
    }
    text(value[0] >= '0' && value[0] <= '9' ? &font_time_104 : &font_bold_36, C_INK, value, 180, 176, 220,
         LV_TEXT_ALIGN_CENTER);
    text(&font_bold_26, C_INK2, unit, 180, 240, 200, LV_TEXT_ALIGN_CENTER);
    text(&font_med_20, C_INK2, title, 180, 318, 220, LV_TEXT_ALIGN_CENTER);
}

static void settings_info(void)
{
    char buf[96];
    header("Info", APP_CONNECTION);
    snprintf(buf, sizeof buf, "Firmware %s", FIRMWARE_VERSION);
    text(&font_bold_26, C_INK, buf, 180, 112, 280, LV_TEXT_ALIGN_CENTER);
    text(&font_med_26, usb_host_connected() ? 0x00AA55 : C_INK2,
         usb_host_connected() ? "USB: knobd verbunden" : "USB: nicht verbunden", 180, 148, 290, LV_TEXT_ALIGN_CENTER);
    if (net_state() == NET_ONLINE) {
        snprintf(buf, sizeof buf, "WLAN %s · %s", net_ssid(), net_ip());
    } else {
        snprintf(buf, sizeof buf, "WLAN: %s", net_state() == NET_CONNECTING ? "verbindet …" : "nicht eingerichtet");
    }
    text(&font_med_26, C_INK2, buf, 180, 182, 300, LV_TEXT_ALIGN_CENTER);
    int macs = hosts_count() - usb_host_connected();
    snprintf(buf, sizeof buf, macs > 1 ? "%d Macs per WLAN" : macs ? "Mac per WLAN verbunden" : "Mac per WLAN: –", macs);
    text(&font_med_26, macs ? 0x00AA55 : C_INK2, buf, 180, 216, 290, LV_TEXT_ALIGN_CENTER);
    snprintf(buf, sizeof buf, "Kopplungscode %s", SETTINGS.pair_code);
    text(&font_bold_26, C_INK, buf, 180, 258, 280, LV_TEXT_ALIGN_CENTER);
    int mv = battery_mv();
    if (mv) {
        if (battery_external()) {
            snprintf(buf, sizeof buf, "Akku lädt · %d,%02d V", mv / 1000, mv % 1000 / 10);
        } else {
            snprintf(buf, sizeof buf, "Akku %d %% · %d,%02d V", battery_percent(), mv / 1000, mv % 1000 / 10);
        }
        text(&font_med_20, C_INK2, buf, 180, 294, 250, LV_TEXT_ALIGN_CENTER);
    }
}

// Address of the web app: QR code for the phone, name and IP, and the pairing code for the login.
static void settings_web(void)
{
    char buf[64];
    header("Web-App", APP_CONNECTION);
    if (net_state() != NET_ONLINE) {
        text(&font_med_26, C_INK2, "Erst ins WLAN,", 180, 160, 280, LV_TEXT_ALIGN_CENTER);
        text(&font_med_26, C_INK2, "dann hier die Adresse", 180, 194, 280, LV_TEXT_ALIGN_CENTER);
        return;
    }
    snprintf(buf, sizeof buf, "http://%s/", net_ip());  // the IP works on phones that do not resolve .local
    lv_obj_t *qr = lv_qrcode_create(s_root);
    lv_qrcode_set_size(qr, 132);
    lv_qrcode_set_dark_color(qr, lv_color_hex(C_INK));
    lv_qrcode_set_light_color(qr, lv_color_hex(C_BG));
    lv_qrcode_update(qr, buf, strlen(buf));
    lv_obj_set_pos(qr, 180 - 66, 96);
    text(&font_bold_26, C_INK, "knobbi.local", 180, 254, 280, LV_TEXT_ALIGN_CENTER);
    snprintf(buf, sizeof buf, "%s · Code %s", net_ip(), SETTINGS.pair_code);
    text(&font_med_20, C_INK2, buf, 180, 286, 290, LV_TEXT_ALIGN_CENTER);
}

static void settings_hotspot(void)
{
    char buf[96];
    header("Hotspot", APP_CONNECTION);
    snprintf(buf, sizeof buf, "Netz: %s", net_setup_ssid());
    text(&font_bold_26, C_INK, buf, 180, 130, 300, LV_TEXT_ALIGN_CENTER);
    snprintf(buf, sizeof buf, "Passwort: %s", net_setup_password());
    text(&font_med_26, C_INK, buf, 180, 166, 300, LV_TEXT_ALIGN_CENTER);
    text(&font_med_26, 0x0055AA, "http://192.168.4.1", 180, 202, 300, LV_TEXT_ALIGN_CENTER);
    text(&font_med_20, C_INK2, "Mit dem Handy verbinden", 180, 250, 260, LV_TEXT_ALIGN_CENTER);
}

static void page_settings(void)
{
    char buf[24];
    switch (s_focus ? s_set : SET_MENU) {
    case SET_SCAN:
        header("WLAN", APP_CONNECTION);
        if (net_scan_running()) {
            text(&font_med_26, C_INK2, "Suche Netze …", 180, 190, 260, LV_TEXT_ALIGN_CENTER);
        } else {
            if (!net_scan_count()) {
                text(&font_med_26, C_INK2, "Keine Netze gefunden", 180, 250, 260, LV_TEXT_ALIGN_CENTER);
            }
            list_rows(net_scan_count() + 1, s_set_sel, scan_row);
            text(&font_med_20, C_INK2, "Tippen wählt", 180, 318, 220, LV_TEXT_ALIGN_CENTER);
        }
        break;
    case SET_PASS: settings_pass(); break;
    case SET_JOIN: settings_join(); break;
    case SET_BRIGHT:
        snprintf(buf, sizeof buf, "%d", SETTINGS.brightness);
        settings_value("Drehen regelt · Tippen: fertig", buf, "Helligkeit %", SETTINGS.brightness, APP_DECK);
        break;
    case SET_STANDBY: {
        int idx = 0;
        while (idx < (int)sizeof STANDBY_STEPS - 1 && STANDBY_STEPS[idx] != SETTINGS.standby_min) {
            idx++;
        }
        if (SETTINGS.standby_min) {
            snprintf(buf, sizeof buf, "%d", SETTINGS.standby_min);
        } else {
            snprintf(buf, sizeof buf, "aus");
        }
        settings_value("Drehen wählt · Tippen: fertig", buf, SETTINGS.standby_min ? "Min bis Standby" : "kein Standby",
                       idx * 100 / ((int)sizeof STANDBY_STEPS - 1), APP_VOLUME);
        break;
    }
    case SET_INFO: settings_info(); break;
    case SET_HOTSPOT: settings_hotspot(); break;
    case SET_BT:
        header("Bluetooth", APP_CONNECTION);
        list_rows(BT_ROWS, s_set_sel, bt_row);
        text(&font_med_20, C_INK2, "Tippen wählt", 180, 330, 220, LV_TEXT_ALIGN_CENTER);
        break;
    case SET_PAIR: settings_pair(); break;
    case SET_MACS: {
        int list[HOSTS];
        header("Mac", APP_CONNECTION);
        int n = mac_hosts(list);
        if (!n) {
            text(&font_med_26, C_INK2, "Kein Mac verbunden", 180, 180, 280, LV_TEXT_ALIGN_CENTER);
        } else {
            list_rows(n, s_set_sel, mac_row);
            text(&font_med_20, C_INK2, "Tippen: dieser Mac", 180, 330, 240, LV_TEXT_ALIGN_CENTER);
        }
        break;
    }
    case SET_WEB: settings_web(); break;
    default:
        header("Einstellungen", APP_CONNECTION);
        list_rows(SET_ROWS, s_focus ? s_set_sel : -1, menu_row);
        if (s_focus) {
            text(&font_med_20, C_INK2, "Tippen öffnet", 180, 330, 220, LV_TEXT_ALIGN_CENTER);
        }
        break;
    }
}

static void settings_rotate(int d)
{
    switch (s_set) {
    case SET_MENU: s_set_sel = s_set_sel + d < 0 ? 0 : s_set_sel + d >= SET_ROWS ? SET_ROWS - 1 : s_set_sel + d; break;
    case SET_BT:
        s_forget_armed = false;
        s_set_sel = s_set_sel + d < 0 ? 0 : s_set_sel + d >= BT_ROWS ? BT_ROWS - 1 : s_set_sel + d;
        break;
    case SET_MACS: {
        int list[HOSTS], n = mac_hosts(list);
        s_set_sel = s_set_sel + d < 0 ? 0 : s_set_sel + d >= n ? (n > 0 ? n - 1 : 0) : s_set_sel + d;
        break;
    }
    case SET_SCAN:
        if (!net_scan_running()) {
            int n = net_scan_count() + 1;
            s_set_sel = s_set_sel + d < 0 ? 0 : s_set_sel + d >= n ? n - 1 : s_set_sel + d;
        }
        break;
    case SET_PASS: {
        int n = (int)strlen(PW_GROUPS[s_pw_group]);
        s_pw_pos = ((s_pw_pos + d) % n + n) % n;
        break;
    }
    case SET_BRIGHT: {
        int b = SETTINGS.brightness + d * 5;
        SETTINGS.brightness = b < 5 ? 5 : b > 100 ? 100 : b;
        display_set_backlight(SETTINGS.brightness);
        break;
    }
    case SET_STANDBY: {
        int idx = 0, n = sizeof STANDBY_STEPS;
        while (idx < n - 1 && STANDBY_STEPS[idx] != SETTINGS.standby_min) {
            idx++;
        }
        idx = idx + d < 0 ? 0 : idx + d >= n ? n - 1 : idx + d;
        SETTINGS.standby_min = STANDBY_STEPS[idx];
        break;
    }
    default: break;
    }
}

static void join(void)
{
    net_set_wifi(s_join_ssid, s_pw);
    s_join_ms = model_uptime_ms();
    s_set = SET_JOIN;
}

static void settings_tap(int x, int y)
{
    switch (s_set) {
    case SET_MENU:
        switch (s_set_sel) {
        case ROW_WIFI: s_set = SET_SCAN; s_set_sel = 0; net_scan_start(); break;
        case ROW_WEB: s_set = SET_WEB; break;
        case ROW_BT: s_set = SET_BT; s_set_sel = 0; s_forget_armed = false; break;
        case ROW_MAC: s_set = SET_MACS; s_set_sel = 0; break;
        case ROW_BRIGHT: s_set = SET_BRIGHT; break;
        case ROW_STANDBY: s_set = SET_STANDBY; break;
        case ROW_HAPTICS:
            SETTINGS.haptics = !SETTINGS.haptics;
            settings_save();
            haptics_play(1);
            break;
        case ROW_INFO: s_set = SET_INFO; break;
        default: net_start_setup(); s_set = SET_HOTSPOT; break;
        }
        break;
    case SET_SCAN: {
        if (net_scan_running()) {
            break;
        }
        const net_ap_t *ap = net_scan_ap(s_set_sel);
        if (!ap) {
            s_set_sel = 0;
            net_scan_start();
            break;
        }
        snprintf(s_join_ssid, sizeof s_join_ssid, "%s", ap->ssid);
        memset(s_pw, 0, sizeof s_pw);
        if (ap->open) {
            join();
        } else {
            s_set = SET_PASS;
            s_pw_group = s_pw_pos = 0;
        }
        break;
    }
    case SET_PASS: {
        size_t len = strlen(s_pw);
        if (y >= 232 && y <= 292) {  // the three buttons
            if (x < 140) {
                s_pw_group = (s_pw_group + 1) % PW_N_GROUPS;
                s_pw_pos = 0;
            } else if (x < 220) {
                if (len) {
                    s_pw[len - 1] = '\0';
                }
            } else if (len >= 8) {
                join();
            } else {
                haptics_play(14);  // WPA passwords have at least 8 characters
            }
        } else if (len < sizeof s_pw - 1) {
            const char *g = PW_GROUPS[s_pw_group];
            s_pw[len] = g[s_pw_pos % strlen(g)];
            s_pw[len + 1] = '\0';
            haptics_play(1);
        }
        break;
    }
    case SET_JOIN:
        if (join_online()) {
            memset(s_pw, 0, sizeof s_pw);
            s_set = SET_MENU;
        } else if (join_failed()) {
            s_set = SET_PASS;
        }
        break;
    case SET_BRIGHT:
    case SET_STANDBY:
        settings_save();
        s_set = SET_MENU;
        break;
    case SET_BT:
        if (s_set_sel == BT_ROW_ON) {
            SETTINGS.bt_on = !SETTINGS.bt_on;
            settings_save();
            ble_set_enabled(SETTINGS.bt_on);
        } else if (s_set_sel == BT_ROW_PAIR) {
            if (!SETTINGS.bt_on) {
                SETTINGS.bt_on = 1;
                settings_save();
                ble_set_enabled(true);
            }
            ble_pair_window(120);
            s_set = SET_PAIR;
        } else if (!s_forget_armed) {
            s_forget_armed = true;
        } else {
            ble_forget_all();
            s_forget_armed = false;
        }
        haptics_play(1);
        break;
    case SET_PAIR:
        if (ble_pair_seconds_left() > 0) {
            ble_pair_window(0);
        }
        s_set = SET_BT;
        break;
    case SET_MACS: {
        int list[HOSTS], n = mac_hosts(list);
        if (s_set_sel < n) {
            hosts_choose(list[s_set_sel]);
            s_set_sel = 0;
            haptics_play(1);
        }
        break;
    }
    default: s_set = SET_MENU; break;
    }
}

// Swipe right on the focused settings page: one step back. False when already at the list.
static bool settings_back(void)
{
    switch (s_set) {
    case SET_MENU: return false;
    case SET_BRIGHT:
    case SET_STANDBY: settings_save(); s_set = SET_MENU; break;
    case SET_PASS: s_set = SET_SCAN; break;
    case SET_PAIR:
        ble_pair_window(0);
        s_set = SET_BT;
        break;
    default: memset(s_pw, 0, sizeof s_pw); s_set = SET_MENU; break;
    }
    return true;
}

// Typing a password or joining a network should not be cut off by the standby.
static bool settings_busy(void)
{
    return kind() == PAGE_CONNECTION && s_focus && (s_set == SET_SCAN || s_set == SET_PASS || s_set == SET_JOIN || s_set == SET_PAIR);
}

// ---- overlays ---------------------------------------------------------------------

static void overlay_card(void)
{
    const overlay_t *o = &M.overlay;
    lv_obj_set_style_bg_color(s_root, lv_color_hex(C_WHITE), 0);
    rect(0, 0, 360, 116, 0, o->color, -1);
    text(&font_bold_26, fg_on(o->color), o->cap, 180, 88, 220, LV_TEXT_ALIGN_CENTER);
    if (o->kind == OVERLAY_ASK) {
        char buf[64];
        snprintf(buf, sizeof buf, "%s ausführen?", o->title);
        text(&font_bold_30, C_BLACK, buf, 180, 150, 290, LV_TEXT_ALIGN_CENTER);
        rect(46, 178, 268, 46, 8, C_TRACK, -1);
        text(&font_mono_18, C_INK, o->detail, 180, 201, 248, LV_TEXT_ALIGN_CENTER);
        static const char *labels[] = {"Ablehnen", "Erlauben"};
        for (int i = 0; i < 2; i++) {
            int x = i ? 188 : 56;
            bool on = o->choice == i;
            rect(x, 240, 116, 52, 26, on ? (i ? COLOR_GREEN : COLOR_RED) : -1, on ? -1 : 0x999999);
            text(&font_bold_26, on ? C_WHITE : C_BLACK, labels[i], x + 58, 266, 110, LV_TEXT_ALIGN_CENTER);
        }
        int left = (int)((o->until_ms - model_uptime_ms()) / 1000);
        snprintf(buf, sizeof buf, "Drehen wählt · noch %d s", left > 0 ? left : 0);
        text(&font_med_20, 0x555555, buf, 180, 318, 240, LV_TEXT_ALIGN_CENTER);
        return;
    }
    // Notes and details as a reader: the whole title and text, the knob scrolls.
    lv_obj_t *box = lv_obj_create(s_root);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    const int bx = 46, by = 124, bw = 268, bh = 184;
    lv_obj_set_pos(box, bx, by);
    lv_obj_set_size(box, bw, bh);
    lv_obj_t *t = lv_label_create(box);
    lv_obj_set_style_text_font(t, &font_bold_30, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_INK), 0);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(t, bw);
    lv_label_set_text(t, o->title);
    lv_obj_t *b = lv_label_create(box);
    lv_obj_set_style_text_font(b, &font_med_26, 0);
    lv_obj_set_style_text_color(b, lv_color_hex(0x333333), 0);
    lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(b, bw);
    const char *body = o->long_body && s_read_text ? s_read_text : o->body;
    lv_label_set_text(b, body);
    lv_obj_update_layout(box);
    int th = lv_obj_get_height(t), total = th + (body[0] ? 10 + lv_obj_get_height(b) : 0);
    s_read_max = total > bh ? total - bh + 8 : 0;
    if (s_read_off > s_read_max) {
        s_read_off = s_read_max;
    }
    int top = total < bh ? (bh - total) / 2 : -s_read_off;  // short texts sit in the middle
    lv_obj_set_pos(t, 0, top);
    lv_obj_set_pos(b, 0, top + th + 10);
    // text that runs on fades out at the box's edge instead of ending in a cut line
    for (int edge = 0; edge < 2; edge++) {
        if (edge ? s_read_off >= s_read_max : s_read_off == 0) {
            continue;
        }
        lv_obj_t *fade = lv_obj_create(box);
        lv_obj_remove_style_all(fade);
        lv_obj_set_size(fade, bw, 30);
        lv_obj_set_pos(fade, 0, edge ? bh - 30 : 0);
        lv_obj_set_style_bg_opa(fade, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(fade, lv_color_hex(C_BG), 0);
        lv_obj_set_style_bg_grad_color(fade, lv_color_hex(C_BG), 0);
        lv_obj_set_style_bg_main_opa(fade, edge ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
        lv_obj_set_style_bg_grad_opa(fade, edge ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_grad_dir(fade, LV_GRAD_DIR_VER, 0);
    }
    const char *hint = s_read_max && s_read_off < s_read_max ? "Drehen: weiterlesen" : o->foot;
    if (hint[0]) {
        text(&font_med_20, 0x666666, hint, 180, 330, 210, LV_TEXT_ALIGN_CENTER);
    }
}


// ---- weather scenes -------------------------------------------------------------------------
// The weather over the whole page instead of a small icon: rain falls, snow drifts, clouds pass,
// the sun glows, fog moves, lightning flashes, stars twinkle at night. A layer behind s_root (like
// the picture of an image widget), so the rebuild every second neither restarts nor covers it; a
// timer moves a few small objects, and LVGL redraws only where they move. Names as the weather
// icons: "regen", "schnee-nacht", ... The watch face uses it inside its ring ("face" variant).

typedef enum { SCN_NONE, SCN_SUN, SCN_PARTLY, SCN_CLOUD, SCN_FOG, SCN_DRIZZLE, SCN_RAIN, SCN_SNOW, SCN_STORM } scene_t;

#define SCN_PARTS 32
#define SCN_CLOUDS 3

static lv_obj_t *s_scene;      // container behind s_root
static lv_obj_t *s_scene_bg;   // lightning: a white plane over the sky, shown for a few frames
static lv_draw_buf_t *s_sky_buf, *s_cloud_buf[3];  // sky and clouds, drawn once per scene
// Rain and snow are painted straight into the sky image: each frame the drops are wiped with the
// sky's colour and drawn one step further, then the sky is copied to the screen as one opaque
// image. No blending of layers or many small areas, which is what made the face stutter.
#define DROPS 90
static lv_obj_t *s_sky_img;
static uint16_t s_row_px[400];  // the sky's colour per row (RGB565)
static uint16_t *s_sky_base;    // the sky without drops (dithered), to wipe drops with
static int16_t s_drop_x[DROPS], s_drop_w[DROPS], s_drop_h[DROPS];
static float s_drop_y[DROPS], s_drop_v[DROPS], s_drop_ph[DROPS];
static uint16_t s_drop_px[DROPS];
static int s_n_drops, s_sky_rows;
static bool s_drop_snow;
static uint16_t s_drop_px_color;
static scene_t s_scene_kind;
static bool s_scene_night, s_scene_face, s_scene_used;
static uint32_t s_scene_sky;   // background colour, for the text colour on top
static lv_obj_t *s_part[SCN_PARTS];
static float s_px[SCN_PARTS], s_py[SCN_PARTS], s_vy[SCN_PARTS], s_ph[SCN_PARTS];
static int s_n_parts;
static lv_obj_t *s_cloud[SCN_CLOUDS];
static float s_cloud_x[SCN_CLOUDS], s_cloud_v[SCN_CLOUDS];
static lv_obj_t *s_halo;
static int s_flash, s_flash_wait;
static int s_frame;
static uint32_t s_rng = 0x2545F491;

static float frand(float a, float b)
{
    s_rng = s_rng * 1103515245u + 12345u;
    return a + (b - a) * (float)((s_rng >> 8) & 0xFFFF) / 65535.0f;
}

static scene_t scene_parse(const char *name, bool *night)
{
    *night = strstr(name, "nacht") != NULL;
    static const struct { const char *p; scene_t k; } MAP[] = {
        {"sonne", SCN_SUN}, {"heiter", SCN_PARTLY}, {"wolke", SCN_CLOUD}, {"nebel", SCN_FOG},
        {"niesel", SCN_DRIZZLE}, {"regen", SCN_RAIN}, {"schnee", SCN_SNOW}, {"gewitter", SCN_STORM},
    };
    for (size_t i = 0; i < sizeof MAP / sizeof MAP[0]; i++) {
        if (!strncmp(name, MAP[i].p, strlen(MAP[i].p))) {
            return MAP[i].k;
        }
    }
    return SCN_NONE;
}

// Sky (top and bottom of the gradient), clouds and drops for each weather, by day and by night.
typedef struct {
    uint32_t top, bottom, cloud, cloud_line, drop;
} sky_t;

static sky_t sky_of(scene_t k, bool night)
{
    bool wet = k == SCN_RAIN || k == SCN_DRIZZLE;
    if (k == SCN_STORM) {
        return (sky_t){0x000033, 0x2A2A4A, 0x3A3A55, 0x000000, 0xAAFFFF};
    }
    if (night) {
        if (k == SCN_SUN || k == SCN_PARTLY) {
            return (sky_t){0x000033, 0x000055, 0x555577, 0x000022, 0xAAFFFF};
        }
        return (sky_t){0x1A1A3A, 0x3A3A5A, 0x55557A, 0x101020, wet ? 0xAAFFFF : C_WHITE};
    }
    switch (k) {
    case SCN_SUN:
    case SCN_PARTLY: return (sky_t){0x3399FF, 0xAAFFFF, C_WHITE, 0x000000, 0xAAFFFF};
    case SCN_SNOW: return (sky_t){0x8A9AAA, 0xE0E6EC, C_WHITE, 0x555555, C_WHITE};
    case SCN_RAIN:
    case SCN_DRIZZLE: return (sky_t){0x4A4F55, 0x8A9096, 0x9AA0A6, 0x2A2F35, 0xAAFFFF};
    default: return (sky_t){0x9AA3AB, 0xDDE2E6, C_WHITE, 0x555555, 0xAAFFFF};  // clouds, fog
    }
}

static uint32_t mix(uint32_t a, uint32_t b)
{
    return (((a >> 16 & 0xFF) + (b >> 16 & 0xFF)) / 2) << 16 | (((a >> 8 & 0xFF) + (b >> 8 & 0xFF)) / 2) << 8 |
           ((a & 0xFF) + (b & 0xFF)) / 2;
}

static lv_obj_t *blob(lv_obj_t *parent, int x, int y, int w, int h, int r, uint32_t fill, int border, uint32_t bc)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(fill), 0);
    if (border > 0) {
        lv_obj_set_style_border_width(o, border, 0);
        lv_obj_set_style_border_color(o, lv_color_hex(bc), 0);
    }
    return o;
}

// A cartoon cloud: three circles, outlined once around the whole (outline circles first).
// A cartoon cloud: three circles, outlined once around the whole. Drawn once into an image (slot
// 0-2), so moving it later is a plain copy instead of anti-aliased circles every frame.
static lv_obj_t *cloud(int slot, int x, int y, float scale, uint32_t fill, uint32_t line)
{
    int w = (int)(136 * scale), h = (int)(76 * scale);
    lv_obj_t *img = lv_image_create(s_scene);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(img, x, y);
    s_cloud_buf[slot] = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_ARGB8888, 0);
    if (!s_cloud_buf[slot]) {
        return img;
    }
    lv_draw_buf_clear(s_cloud_buf[slot], NULL);
    lv_obj_t *c = lv_canvas_create(lv_screen_active());
    lv_canvas_set_draw_buf(c, s_cloud_buf[slot]);
    lv_layer_t layer;
    lv_canvas_init_layer(c, &layer);
    static const int C[3][3] = {{3, 29, 44}, {33, 3, 64}, {75, 23, 50}};  // x, y, diameter
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 3; i++) {
            int d = (int)(C[i][2] * scale), cx = (int)(C[i][0] * scale), cy = (int)(C[i][1] * scale);
            lv_draw_rect_dsc_t r;
            lv_draw_rect_dsc_init(&r);
            r.bg_color = lv_color_hex(pass ? fill : line);
            r.radius = LV_RADIUS_CIRCLE;
            lv_area_t a = pass ? (lv_area_t){cx, cy, cx + d - 1, cy + d - 1} : (lv_area_t){cx - 3, cy - 3, cx + d + 2, cy + d + 2};
            lv_draw_rect(&layer, &r, &a);
        }
    }
    lv_canvas_finish_layer(c, &layer);
    lv_obj_delete(c);
    lv_image_set_src(img, s_cloud_buf[slot]);
    return img;
}

static lv_obj_t *s_sun;  // sun or moon of the window (face), placed by the time of day
static int s_ymax;       // particles fall to here: the horizon on the face, the bottom on a page

static void scene_release(void)
{
    if (s_scene) {
        lv_obj_delete(s_scene);
        s_scene = NULL;
    }
    s_scene_bg = s_halo = s_sun = NULL;
    s_n_parts = 0;
    memset(s_cloud, 0, sizeof s_cloud);
    s_scene_kind = SCN_NONE;
    if (s_sky_buf) {
        lv_draw_buf_destroy(s_sky_buf);
        s_sky_buf = NULL;
    }
    free(s_sky_base);
    s_sky_base = NULL;
    for (int i = 0; i < 3; i++) {
        if (s_cloud_buf[i]) {
            lv_draw_buf_destroy(s_cloud_buf[i]);
            s_cloud_buf[i] = NULL;
        }
    }
    s_sky_img = NULL;
    s_n_drops = 0;
}

static uint16_t rgb565(uint32_t c)
{
    return (uint16_t)(((c >> 19) & 0x1F) << 11 | ((c >> 10) & 0x3F) << 5 | ((c >> 3) & 0x1F));
}

static uint16_t mix565(uint16_t a, uint16_t b, int t)  // t of 256 towards b
{
    int r = ((a >> 11) * (256 - t) + (b >> 11) * t) >> 8, g = (((a >> 5) & 0x3F) * (256 - t) + ((b >> 5) & 0x3F) * t) >> 8,
        bl = ((a & 0x1F) * (256 - t) + (b & 0x1F) * t) >> 8;
    return (uint16_t)(r << 11 | g << 5 | bl);
}

static void drops_add(int n, int w, int h, float v0, float v1, uint32_t color, int strength, bool snow)
{
    for (int i = 0; i < n && s_n_drops < DROPS; i++, s_n_drops++) {
        s_drop_x[s_n_drops] = (int16_t)frand(2, (float)(356 - w));
        s_drop_y[s_n_drops] = frand(-(float)h, (float)s_sky_rows);
        s_drop_v[s_n_drops] = frand(v0, v1);
        s_drop_w[s_n_drops] = (int16_t)w;
        s_drop_h[s_n_drops] = (int16_t)h;
        s_drop_ph[s_n_drops] = frand(0, 6.28f);
        s_drop_px[s_n_drops] = (uint16_t)strength;  // blend strength; the colour is mixed per row
    }
    s_drop_snow = snow;
    (void)color;
}

// Fill (or wipe, with paint = false) one drop in the sky image.
static void drop_paint(int i, bool paint, uint16_t color)
{
    uint32_t stride = s_sky_buf->header.stride / 2;
    uint16_t *px = (uint16_t *)s_sky_buf->data;
    int y0 = (int)s_drop_y[i], x0 = s_drop_x[i];
    for (int y = y0; y < y0 + s_drop_h[i]; y++) {
        if (y < 0 || y >= s_sky_rows) {
            continue;
        }
        uint16_t *row = px + y * stride, *base = s_sky_base ? s_sky_base + y * 360 : NULL;
        int w = s_drop_w[i], edge = s_drop_snow && (y == y0 || y == y0 + s_drop_h[i] - 1) ? 1 : 0;  // round flakes
        for (int x = x0 + edge; x < x0 + w - edge; x++) {
            uint16_t sky = base ? base[x] : s_row_px[y];
            row[x] = paint ? mix565(sky, color, s_drop_px[i]) : sky;
        }
    }
}


// Where the sun (by day) or the moon (at night) stands, on an arc over the window's horizon.
static void scene_sun(void)
{
    if (!s_sun || !s_scene_face) {
        return;
    }
    int64_t now = model_now();
    struct tm tm = {0};
    if (now) {
        time_t t = (time_t)now;
        localtime_r(&t, &tm);
    }
    int m = tm.tm_hour * 60 + tm.tm_min;
    float f = s_scene_night ? (float)((m - 18 * 60 + 24 * 60) % (24 * 60)) / (13 * 60) : (float)(m - 7 * 60) / (11 * 60);
    f = f < 0.05f ? 0.05f : f > 0.95f ? 0.95f : f;
    float a = (float)M_PI * (1 + f);
    int d = lv_obj_get_width(s_sun);
    int x = 180 + (int)(150 * cosf(a)) - d / 2, y = WIN_HORIZON + 10 + (int)(150 * sinf(a)) - d / 2;
    lv_obj_set_pos(s_sun, x, y);
    if (s_halo) {
        lv_obj_set_pos(s_halo, x - d / 4, y - d / 4);
    }
}

static void scene_build(void)
{
    scene_t k = s_scene_kind;
    bool face = s_scene_face, night = s_scene_night;
    sky_t sky = sky_of(k, night);
    s_scene_sky = mix(sky.top, sky.bottom);  // decides black or white text on top
    s_scene = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_scene);
    lv_obj_remove_flag(s_scene, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(s_scene, 360, 360);
    lv_obj_move_background(s_scene);
    // the face: a window onto the weather above the horizon; a page: the whole screen
    s_ymax = face ? WIN_HORIZON : 360;
    // The gradient is computed once into an image: a gradient object recomputed it for every small
    // area that a raindrop dirtied.
    int sky_rows = s_ymax + 4;
    s_sky_buf = lv_draw_buf_create(360, sky_rows, LV_COLOR_FORMAT_RGB565, 0);
    if (s_sky_buf) {
        // ordered dithering (4x4 Bayer): RGB565 alone shows bands in a soft gradient
        static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
        s_sky_base = heap_caps_malloc((size_t)360 * sky_rows * 2, MALLOC_CAP_SPIRAM);
        for (int y = 0; y < sky_rows; y++) {
            int f = y * 255 / (sky_rows - 1);
            int r = (((sky.top >> 16) & 0xFF) * (255 - f) + ((sky.bottom >> 16) & 0xFF) * f) / 255;
            int g = (((sky.top >> 8) & 0xFF) * (255 - f) + ((sky.bottom >> 8) & 0xFF) * f) / 255;
            int b = ((sky.top & 0xFF) * (255 - f) + (sky.bottom & 0xFF) * f) / 255;
            if (y < (int)(sizeof s_row_px / sizeof s_row_px[0])) {
                s_row_px[y] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
            }
            uint16_t *row = (uint16_t *)(s_sky_buf->data + y * s_sky_buf->header.stride);
            for (int x = 0; x < 360; x++) {
                int t = BAYER[y & 3][x & 3];
                int rr = r + (t >> 1) > 255 ? 255 : r + (t >> 1), bb = b + (t >> 1) > 255 ? 255 : b + (t >> 1);
                int gg = g + (t >> 2) > 255 ? 255 : g + (t >> 2);
                row[x] = (uint16_t)((rr >> 3) << 11 | (gg >> 2) << 5 | (bb >> 3));
            }
            if (s_sky_base) {
                memcpy(s_sky_base + y * 360, row, 360 * 2);
            }
        }
        s_sky_rows = sky_rows;
        s_sky_img = lv_image_create(s_scene);
        lv_obj_remove_flag(s_sky_img, LV_OBJ_FLAG_CLICKABLE);
        lv_image_set_src(s_sky_img, s_sky_buf);
    } else {
        blob(s_scene, 0, 0, 360, sky_rows, 0, sky.top, 0, 0);
    }
    s_scene_bg = blob(s_scene, 0, 0, 360, sky_rows, 0, C_WHITE, 0, 0);
    lv_obj_set_style_bg_opa(s_scene_bg, LV_OPA_TRANSP, 0);
    int sky_h = s_ymax;

    // stars on clear nights
    if (night && (k == SCN_SUN || k == SCN_PARTLY)) {
        for (int i = 0; i < 18 && s_n_parts < SCN_PARTS; i++) {
            int d = (int)frand(2, 5);
            s_part[s_n_parts] = blob(s_scene, (int)frand(30, 330), (int)frand(14, sky_h - 30), d, d, d, C_WHITE, 0, 0);
            s_ph[s_n_parts] = frand(0, 6.28f);
            s_vy[s_n_parts] = 0;  // stars do not move, they twinkle
            s_n_parts++;
        }
    }
    // sun or moon behind the clouds
    s_sun = NULL;
    if (k == SCN_SUN || k == SCN_PARTLY) {
        int sx = 222, sy = 52, d = face ? 64 : 84;
        if (night) {
            s_sun = blob(s_scene, sx, sy, d - 10, d - 10, (d - 10) / 2, 0xFFFFAA, 0, 0);
            blob(s_sun, 12, -8, d - 14, d - 14, (d - 14) / 2, mix(sky.top, sky.bottom), 0, 0);  // crescent
            lv_obj_remove_flag(s_sun, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_style_clip_corner(s_sun, true, 0);
        } else {
            s_halo = blob(s_scene, sx - d / 4, sy - d / 4, d + d / 2, d + d / 2, (d + d / 2) / 2, 0xFFFF55, 0, 0);
            s_sun = blob(s_scene, sx, sy, d, d, d / 2, 0xFFAA00, 0, 0);
        }
        if (!face) {
            s_sun = NULL;  // a page keeps it in its corner
        }
    }
    // clouds drift through the sky and out at the sides
    int n_clouds = k == SCN_SUN ? 0 : k == SCN_PARTLY ? 2 : k == SCN_FOG ? 1 : 3;
    for (int i = 0; i < n_clouds && i < SCN_CLOUDS; i++) {
        float sc = face ? frand(0.7f, 0.95f) : frand(0.8f, 1.15f);
        s_cloud_x[i] = frand(-60, 280);
        s_cloud_v[i] = frand(0.25f, 0.6f) * (i % 2 ? -1 : 1);
        int y = face ? 26 + i * 40 : 22 + i * 30;
        s_cloud[i] = cloud(i, (int)s_cloud_x[i], y, sc, sky.cloud, sky.cloud_line);
    }
    // rain and snow, painted into the sky image (two depths: far faint and slow, near bold and fast)
    if (s_sky_buf && (k == SCN_RAIN || k == SCN_STORM || k == SCN_DRIZZLE || k == SCN_SNOW)) {
        s_drop_px_color = rgb565(sky.drop);
        if (k == SCN_SNOW) {
            drops_add(36, 4, 4, 0.6f, 1.0f, sky.drop, 170, true);
            drops_add(22, 7, 7, 1.2f, 1.9f, sky.drop, 256, true);
        } else if (k == SCN_DRIZZLE) {
            drops_add(36, 2, 8, 3.5f, 5.0f, sky.drop, 190, false);
        } else {
            drops_add(44, 2, 11, 6.0f, 8.0f, sky.drop, 150, false);
            drops_add(30, 3, 17, 10.0f, 13.0f, sky.drop, 256, false);
        }
        for (int i = 0; i < s_n_drops; i++) {
            drop_paint(i, true, s_drop_px_color);
        }
    } else if (k == SCN_FOG) {
        for (int i = 0; i < 5 && s_n_parts < SCN_PARTS; i++) {
            lv_obj_t *o = blob(s_scene, (int)frand(-80, 200), (face ? 50 : 90) + i * (face ? 26 : 44), 240, 18, 9, C_WHITE, 0, 0);
            lv_obj_set_style_bg_opa(o, LV_OPA_60, 0);
            s_part[s_n_parts] = o;
            s_vy[s_n_parts] = frand(0.3f, 0.7f);  // fog moves sideways: vy is its x speed
            s_n_parts++;
        }
    }
    // the face's plane below the horizon, over the falling rain, and the accent line
    if (face) {
        face_colors_t fc = face_colors(night);
        blob(s_scene, 0, WIN_HORIZON, 360, 360 - WIN_HORIZON, 0, fc.plane, 0, 0);
        blob(s_scene, 0, WIN_HORIZON - 4, 360, 8, 0, fc.accent, 0, 0);
    }
    s_flash = 0;
    s_flash_wait = (int)frand(60, 160);
}

static uint32_t scene_text_on(void) { return fg_on(s_scene_sky); }

static bool scene_show(const char *name, bool face)
{
    bool night;
    scene_t k = name ? scene_parse(name, &night) : SCN_NONE;
    if (k == SCN_NONE) {
        return false;
    }
    s_scene_used = true;
    if (s_scene && k == s_scene_kind && night == s_scene_night && face == s_scene_face) {
        return true;
    }
    scene_release();
    s_scene_kind = k;
    s_scene_night = night;
    s_scene_face = face;
    scene_build();
    return true;
}

static void scene_animate(lv_timer_t *t)
{
    if (!s_scene) {
        return;
    }
    s_frame++;
    int x0 = 0, x1 = 360;
    for (int i = 0; i < s_n_parts; i++) {
        lv_obj_t *o = s_part[i];
        if (s_scene_kind == SCN_FOG) {
            s_px[i] = lv_obj_get_x(o) + s_vy[i];
            if (s_px[i] > 360) {
                s_px[i] = -240;
            }
            lv_obj_set_x(o, (int)s_px[i]);
        } else if (s_vy[i] == 0) {  // star: a few twinkle per frame, not all at once
            if ((i + s_frame) % 8 == 0) {
                s_ph[i] += 1.2f;
                lv_obj_set_style_bg_opa(o, (lv_opa_t)(150 + 105 * sinf(s_ph[i])), 0);
            }
        } else {
            s_py[i] += s_vy[i];
            if (s_scene_kind == SCN_SNOW) {
                s_ph[i] += 0.05f;
                s_px[i] += 0.6f * sinf(s_ph[i]);
            }
            if (s_py[i] > s_ymax) {
                s_py[i] = frand(-30, -10);
                s_px[i] = frand((float)x0, (float)x1);
            }
            lv_obj_set_pos(o, (int)s_px[i], (int)s_py[i]);
        }
    }
    if (s_n_drops && s_sky_img) {
        for (int i = 0; i < s_n_drops; i++) {
            drop_paint(i, false, 0);
            s_drop_y[i] += s_drop_v[i];
            if (s_drop_snow) {
                s_drop_ph[i] += 0.06f;
                int x = s_drop_x[i] + (sinf(s_drop_ph[i]) > 0.7f ? 1 : sinf(s_drop_ph[i]) < -0.7f ? -1 : 0);
                s_drop_x[i] = (int16_t)(x < 2 ? 2 : x > 356 - s_drop_w[i] ? 356 - s_drop_w[i] : x);
            }
            if (s_drop_y[i] >= s_sky_rows) {
                s_drop_y[i] = -frand(4, 30);
                s_drop_x[i] = (int16_t)frand(2, (float)(356 - s_drop_w[i]));
            }
            drop_paint(i, true, s_drop_px_color);
        }
        lv_obj_invalidate(s_sky_img);
    }
    if (s_frame % 2 == 0) {
        for (int i = 0; i < SCN_CLOUDS; i++) {
            if (!s_cloud[i]) {
                continue;
            }
            s_cloud_x[i] += s_cloud_v[i];
            if (s_cloud_x[i] > x1 + 10) {
                s_cloud_x[i] = (float)x0 - 140;
            } else if (s_cloud_x[i] < x0 - 150) {
                s_cloud_x[i] = (float)x1;
            }
            lv_obj_set_x(s_cloud[i], (int)s_cloud_x[i]);
        }
    }
    if (s_halo && s_frame % 3 == 0) {
        lv_obj_set_style_bg_opa(s_halo, (lv_opa_t)(110 + 60 * sinf(s_frame * 0.05f)), 0);
    }
    if (s_scene_kind == SCN_STORM) {
        if (s_flash > 0 && --s_flash == 0) {
            lv_obj_set_style_bg_opa(s_scene_bg, LV_OPA_TRANSP, 0);
            s_flash_wait = (int)frand(70, 200);
        } else if (s_flash == 0 && --s_flash_wait <= 0) {
            s_flash = 3;
            lv_obj_set_style_bg_opa(s_scene_bg, LV_OPA_COVER, 0);
        }
    }
}


// ---- standby: eyes -----------------------------------------------------------------------
// After the standby time two big eyes look out of the dark. Colour and movement show what is
// going on: idle (teal, blinking, looking around), Claude working (orange, narrowed, scanning),
// Claude waiting (blue, wide, looking at you), Claude done (green, happy arcs), music (magenta,
// bobbing to the beat), and after half an hour asleep. Turning the knob makes them look that way;
// a tap wakes the knob. Four objects, moved by a timer: cheap enough for 30 frames a second.

typedef enum { MOOD_IDLE, MOOD_WORK, MOOD_WAIT, MOOD_HAPPY, MOOD_MUSIC, MOOD_SLEEP } mood_t;

static lv_obj_t *s_eye[2], *s_lid[2], *s_zz;
static float s_look_x, s_look_y, s_look_tx, s_look_ty, s_surprise;
static int64_t s_next_look_ms, s_next_blink_ms, s_blink_ms, s_standby_ms, s_turn_ms;
static uint32_t s_eye_color;

static mood_t eyes_mood(void)
{
    int waiting = 0, working = 0;
    bool done = false;
    int64_t now = model_now();
    for (int i = 0; i < model_session_count(); i++) {
        session_t *ss = model_session_at(i);
        waiting += ss->state == SESSION_WAITING;
        working += ss->state == SESSION_WORKING;
        done |= ss->state == SESSION_DONE && now && now - ss->since < 180;
    }
    if (waiting) {
        return MOOD_WAIT;
    }
    if (working) {
        return MOOD_WORK;
    }
    if (done) {
        return MOOD_HAPPY;
    }
    if (widget_data_true("spotify", "playing")) {
        return MOOD_MUSIC;
    }
    return model_uptime_ms() - s_standby_ms > 30 * 60000LL ? MOOD_SLEEP : MOOD_IDLE;
}

static uint32_t mood_color(mood_t m)
{
    static const uint32_t C[] = {0x00AAAA, 0xFF5500, 0x00AAFF, 0x55FF55, 0xFF55FF, 0x005555};
    return C[m];
}

static void page_eyes(void)
{
    lv_obj_set_style_bg_color(s_root, lv_color_hex(C_BLACK), 0);
    for (int i = 0; i < 2; i++) {
        s_eye[i] = rect(0, 0, 10, 10, 5, mood_color(MOOD_IDLE), -1);
        s_lid[i] = rect(0, 0, 0, 0, 0, C_BLACK, -1);
    }
    s_zz = text(&font_bold_30, 0x005555, "z", 0, 0, 40, LV_TEXT_ALIGN_CENTER);
    s_eye_color = 0;
}

static void eyes_turn(int steps)
{
    s_look_tx += steps * 16;
    s_look_tx = s_look_tx < -48 ? -48 : s_look_tx > 48 ? 48 : s_look_tx;
    s_turn_ms = model_uptime_ms();
    s_surprise = 1;
}

static void eyes_animate(lv_timer_t *t)
{
    if (!s_standby || !s_eye[0] || M.overlay.kind != OVERLAY_NONE) {
        return;
    }
    int64_t now = model_uptime_ms();
    float sec = now / 1000.0f;
    mood_t mood = eyes_mood();
    bool turned = now - s_turn_ms < 1800;
    // where to look
    if (!turned) {
        switch (mood) {
        case MOOD_WORK: s_look_tx = 36 * sinf(sec * 1.4f); s_look_ty = 8; break;
        case MOOD_WAIT: s_look_tx = 0; s_look_ty = -4; break;
        case MOOD_MUSIC: s_look_tx = 12 * sinf(sec * 0.9f); s_look_ty = -8; break;
        case MOOD_SLEEP: s_look_tx = 0; s_look_ty = 14; break;
        default:
            if (now > s_next_look_ms) {
                s_look_tx = frand(-36, 36);
                s_look_ty = frand(-18, 16);
                s_next_look_ms = now + (int64_t)frand(1200, 4200);
            }
            break;
        }
    }
    s_look_x += (s_look_tx - s_look_x) * (turned ? 0.35f : 0.16f);
    s_look_y += (s_look_ty - s_look_y) * 0.16f;
    // blinking (not while asleep)
    if (now > s_next_blink_ms) {
        s_blink_ms = now;
        s_next_blink_ms = now + (int64_t)frand(mood == MOOD_WORK ? 1800 : 2600, 6000);
    }
    float open = 1;
    int64_t bt = now - s_blink_ms;
    if (mood != MOOD_SLEEP && bt < 170) {
        open = fabsf((float)bt - 85) / 85;
    }
    // shape by mood
    float w = 84, h = 112, bounce = 0;
    switch (mood) {
    case MOOD_WORK: h *= 0.6f; break;
    case MOOD_WAIT: h *= 1.12f * (1 + 0.05f * sinf(sec * 5)); w *= 1.06f; break;
    case MOOD_MUSIC:
        bounce = fabsf(sinf(sec * 3.14159f * 1.9f));  // about 114 beats a minute
        h *= 1 - 0.1f * bounce;
        w *= 1 + 0.06f * bounce;
        break;
    case MOOD_SLEEP: h = 10 + 3 * sinf(sec * 1.2f); break;
    default: break;
    }
    h *= 1 + 0.2f * s_surprise;
    w *= 1 + 0.08f * s_surprise;
    s_surprise *= 0.9f;
    h = h * open < 8 ? 8 : h * open;
    uint32_t color = mood_color(mood);
    if (color != s_eye_color) {
        for (int i = 0; i < 2; i++) {
            lv_obj_set_style_bg_color(s_eye[i], lv_color_hex(color), 0);
        }
        s_eye_color = color;
    }
    for (int i = 0; i < 2; i++) {
        int cx = (i ? 240 : 120) + (int)s_look_x, cy = 176 + (int)s_look_y - (int)(12 * bounce);
        lv_obj_set_pos(s_eye[i], cx - (int)w / 2, cy - (int)h / 2);
        lv_obj_set_size(s_eye[i], (int)w, (int)h);
        lv_obj_set_style_radius(s_eye[i], (int)(h < w ? h : w) / 2 - 4 > 4 ? (int)(h < w ? h : w) / 2 - 4 : 4, 0);
        if (mood == MOOD_HAPPY) {  // a dark ellipse from below turns the eye into a happy arc
            lv_obj_set_pos(s_lid[i], cx - (int)w / 2 - 8, cy - (int)h / 10);
            lv_obj_set_size(s_lid[i], (int)w + 16, (int)h);
            lv_obj_set_style_radius(s_lid[i], (int)h / 2, 0);
        } else {
            lv_obj_set_size(s_lid[i], 0, 0);
        }
    }
    if (mood == MOOD_SLEEP) {
        float z = fmodf(sec * 0.5f, 1.0f);
        lv_obj_set_pos(s_zz, 270 + (int)(20 * z), 120 - (int)(60 * z));
        lv_obj_set_style_text_opa(s_zz, (lv_opa_t)(255 * (1 - z)), 0);
    } else {
        lv_obj_set_style_text_opa(s_zz, LV_OPA_TRANSP, 0);
    }
}

// ---- widget pages (layout shared with widgets/editor) ---------------------------------

static widget_view_t s_view;

// The picture of an image widget lives on its own object behind s_root, so the rebuild every
// second neither restarts a GIF nor copies pixels. It is dropped when another page is shown.
static lv_obj_t *s_media;
static uint32_t s_media_seq;
static lv_image_dsc_t s_media_dsc;
static bool s_media_used;  // set by the page built in this rebuild

void ui_media_release(void)
{
    if (s_media) {
        lv_obj_delete(s_media);
        s_media = NULL;
    }
    s_media_seq = 0;
}

static bool media_show(int widget)
{
    widget_image_t img;
    if (!widget_image(widget, &img)) {
        return false;
    }
    s_media_used = true;
    if (s_media && s_media_seq == img.seq) {
        return true;
    }
    ui_media_release();
    memset(&s_media_dsc, 0, sizeof s_media_dsc);
    s_media_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_media_dsc.data = img.data;
    s_media_dsc.data_size = img.len;
    if (img.kind == IMAGE_JPEG) {
        s_media_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_media_dsc.header.w = s_media_dsc.header.h = WIDGET_IMAGE_SIDE;
        s_media_dsc.header.stride = WIDGET_IMAGE_SIDE * 2;
        s_media = lv_image_create(lv_screen_active());
        lv_image_set_src(s_media, &s_media_dsc);
    } else {
        s_media_dsc.header.cf = LV_COLOR_FORMAT_RAW;
        s_media = lv_gif_create(lv_screen_active());
        lv_gif_set_src(s_media, &s_media_dsc);
        // Fill the round screen. Nearest neighbour, without smoothing: smoothing every frame in
        // software is what made GIFs crawl.
        int w = 360, h = 360;
        image_gif_size(img.data, img.len, &w, &h);
        float scale = 360.0f / w > 360.0f / h ? 360.0f / w : 360.0f / h;
        lv_image_set_scale(s_media, (uint32_t)(scale * LV_SCALE_NONE + 0.5f));
        lv_image_set_antialias(s_media, false);
    }
    // The object is the whole screen and the picture sits scaled in its middle: with the object at
    // the picture's own size, LVGL clipped the scaled GIF to a band in the centre.
    lv_obj_set_size(s_media, 360, 360);
    lv_obj_set_pos(s_media, 0, 0);
    lv_image_set_inner_align(s_media, LV_IMAGE_ALIGN_CENTER);
    lv_obj_remove_flag(s_media, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_background(s_media);
    s_media_seq = img.seq;
    return true;
}

// Caption over the bottom of the picture: dark band, label and sub.
static void image_caption(const widget_view_t *v)
{
    if (!v->label[0] && !v->sub[0] && !v->status[0]) {
        return;
    }
    // A Pebble card at the bottom: white, black text; long titles get two lines, a tap shows all.
    bool two = v->label[0] && text_width(&font_bold_26, v->label) > 280;
    int label_h = v->label[0] ? (two ? 58 : 30) : 0;
    int height = 22 + label_h + (v->sub[0] ? 28 : 0) + (v->value[0] ? 28 : 0) + 34;
    int top = 360 - height;
    lv_obj_t *band = lv_obj_create(s_root);
    lv_obj_remove_style_all(band);
    lv_obj_set_pos(band, 0, top);
    lv_obj_set_size(band, 360, height);
    lv_obj_set_style_bg_color(band, lv_color_hex(C_WHITE), 0);
    lv_obj_set_style_bg_opa(band, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(band, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(band, 3, 0);
    lv_obj_set_style_border_color(band, lv_color_hex(v->accent ? v->accent : C_INK), 0);
    lv_obj_remove_flag(band, LV_OBJ_FLAG_CLICKABLE);
    int y = top + 16;
    if (v->label[0]) {
        block_centered(&font_bold_26, C_INK, v->label, y + label_h / 2, two ? 250 : 290, 2);
        y += label_h;
    }
    if (v->sub[0]) {
        text(&font_med_20, C_INK2, v->sub, 180, y + 12, 240, LV_TEXT_ALIGN_CENTER);
        y += 28;
    }
    if (v->value[0]) {
        text(&font_med_20, C_INK2, v->value, 180, y + 12, 200, LV_TEXT_ALIGN_CENTER);
    }
}

// Ring at the edge for "progress" of an image widget.
static void progress_ring(float fraction, uint32_t track, uint32_t color)
{
    arc(180, 10, 0, 180, track);
    arc(180, 10, 180, 360, track);
    int sweep = (int)(360.0f * fraction + 0.5f);
    if (sweep >= 360) {
        arc(180, 10, -90, 90, color);
        arc(180, 10, 90, 270, color);
    } else if (sweep > 0) {
        arc(180, 10, -90, -90 + sweep, color);
    }
}

// Round button with a media symbol, for the tap zones of "controls": "media".
static void media_button(int cx, int cy, const char *symbol, bool on_picture)
{
    rect(cx - 24, cy - 24, 48, 48, 24, on_picture ? 0x000000 : C_TRACK, -1);
    lv_obj_t *l = text(&lv_font_montserrat_28, on_picture ? C_WHITE : C_INK, symbol, cx, cy, 44, LV_TEXT_ALIGN_CENTER);
    if (on_picture) {
        lv_obj_set_style_opa(l, LV_OPA_90, 0);
    }
}

// ---- animated icon ----------------------------------------------------------------
// Like the media layer it lives outside s_root, so the rebuild every second does not restart it;
// a timer redraws just its 80×80 box.

static lv_obj_t *s_icon;
static const char *s_icon_name;
static bool s_icon_used;  // set by the page built in this rebuild

typedef struct {
    lv_layer_t *layer;
    int x, y;
} icon_pen_t;

static lv_opa_t opa_of(double o) { return o <= 0 ? LV_OPA_TRANSP : o >= 1 ? LV_OPA_COVER : (lv_opa_t)(o * 255 + 0.5); }
static int32_t px(double v) { return (int32_t)lround(v); }

static void icon_circle(void *c, double cx, double cy, double r, uint32_t col, double opa)
{
    icon_pen_t *p = c;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(col);
    d.bg_opa = opa_of(opa);
    d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = {p->x + px(cx - r), p->y + px(cy - r), p->x + px(cx + r) - 1, p->y + px(cy + r) - 1};
    lv_draw_rect(p->layer, &d, &a);
}

static void icon_line(void *c, double x1, double y1, double x2, double y2, double w, uint32_t col, double opa)
{
    icon_pen_t *p = c;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.p1.x = p->x + px(x1);
    d.p1.y = p->y + px(y1);
    d.p2.x = p->x + px(x2);
    d.p2.y = p->y + px(y2);
    d.width = px(w);
    d.color = lv_color_hex(col);
    d.opa = opa_of(opa);
    d.round_start = d.round_end = 1;
    lv_draw_line(p->layer, &d);
}

static void icon_box(void *c, double x1, double y1, double x2, double y2, double r, uint32_t col, double opa)
{
    icon_pen_t *p = c;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(col);
    d.bg_opa = opa_of(opa);
    d.radius = px(r);
    lv_area_t a = {p->x + px(x1), p->y + px(y1), p->x + px(x2) - 1, p->y + px(y2) - 1};
    lv_draw_rect(p->layer, &d, &a);
}

static void icon_frame(void *c, double x1, double y1, double x2, double y2, double r, double w, uint32_t col,
                       double opa)
{
    icon_pen_t *p = c;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.radius = px(r);
    d.border_width = px(w);
    d.border_color = lv_color_hex(col);
    d.border_opa = opa_of(opa);
    lv_area_t a = {p->x + px(x1), p->y + px(y1), p->x + px(x2) - 1, p->y + px(y2) - 1};
    lv_draw_rect(p->layer, &d, &a);
}

static const icon_ops_t ICON_OPS = {icon_circle, icon_line, icon_box, icon_frame};

static void icon_event(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, 4);  // round line ends may reach just past the box
        return;
    }
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(e), &a);
    icon_pen_t p = {lv_event_get_layer(e), a.x1, a.y1};
    icon_draw(s_icon_name, lv_tick_get() / 1000.0, &ICON_OPS, &p);
}

static void icon_release(void)
{
    if (s_icon) {
        lv_obj_delete(s_icon);
        s_icon = NULL;
    }
}

static void icon_animate(lv_timer_t *t)
{
    if (s_icon) {
        lv_obj_invalidate(s_icon);
    }
}

// Shows the icon with its top-left corner at (x, y); false if name is no icon.
static bool icon_show(const char *name, int x, int y)
{
    const char *n = icon_resolve(name);
    if (!n) {
        return false;
    }
    s_icon_used = true;
    if (!s_icon) {
        s_icon = lv_obj_create(lv_screen_active());
        lv_obj_remove_style_all(s_icon);
        lv_obj_set_size(s_icon, ICON_SIZE, ICON_SIZE);
        lv_obj_remove_flag(s_icon, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(s_icon, icon_event, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_add_event_cb(s_icon, icon_event, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
        lv_obj_refresh_ext_draw_size(s_icon);
    }
    if (n != s_icon_name) {
        s_icon_name = n;
        lv_obj_invalidate(s_icon);
    }
    lv_obj_set_pos(s_icon, x, y);
    return true;
}

static bool time_font_ok(const char *s)
{
    for (const unsigned char *c = (const unsigned char *)s; *c; c++) {
        if (*c == 0xE2 && c[1] == 0x88 && c[2] == 0x92) {  // − (minus sign)
            c += 2;
        } else if (!strchr("0123456789:-.,%", *c)) {
            return false;
        }
    }
    return *s != '\0';
}

static int text_width(const lv_font_t *font, const char *s)
{
    lv_point_t size;
    lv_text_get_size(&size, s, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

// Big value with a small unit, together centred on cy; the unit is top-aligned with the digits.
// With an icon, the icon stands left of the value and the three are centred together in max px.
#define ICON_GAP 20  // the icon's dark disc reaches 6 px beyond it

// One forecast line in fixed columns, so the days line up: "Fr 7° / 1°" + "Schauer" becomes
// day | max (bold) | min (dim) | condition. A title in another shape stays one piece on the left.
static void forecast_row(const char *title, const char *cond, int cy, uint32_t fg, uint32_t fg2)
{
    char day[16], max[16], min[16];
    const char *sp = strchr(title, ' '), *sl = sp ? strstr(sp, " / ") : NULL;
    if (sp && sl && sp - title < (int)sizeof day && sl - sp - 1 < (int)sizeof max && strlen(sl + 3) < sizeof min) {
        snprintf(day, sizeof day, "%.*s", (int)(sp - title), title);
        snprintf(max, sizeof max, "%.*s", (int)(sl - sp - 1), sp + 1);
        snprintf(min, sizeof min, "%s", sl + 3);
        text(&font_bold_26, fg, day, 64, cy, 44, LV_TEXT_ALIGN_LEFT);
        text(&font_bold_26, fg, max, 136, cy, 40, LV_TEXT_ALIGN_RIGHT);
        text(&font_med_20, fg2, min, 170, cy + 2, 32, LV_TEXT_ALIGN_RIGHT);
    } else {
        text(&font_bold_26, fg, title, 64, cy, 120, LV_TEXT_ALIGN_LEFT);
    }
    int right = 180 + chord(cy + 13) / 2 - 8;  // the circle is narrowest at the row's bottom edge
    if (right > 298) {
        right = 298;
    }
    text(&font_med_20, fg2, cond, 182, cy + 1, right - 182, LV_TEXT_ALIGN_LEFT);
}

static void value_with_unit(const char *value, const char *unit, uint32_t color, int cy, const char *icon, int max)
{
    bool has_icon = icon_resolve(icon) != NULL;
    int room = has_icon ? max - ICON_SIZE - ICON_GAP : 300;
    const lv_font_t *vf = time_font_ok(value) ? &font_time_104 : &font_bold_36;
    int wv = text_width(vf, value), wu = unit[0] ? text_width(&font_bold_36, unit) : 0;
    if (vf == &font_time_104 && wv + wu > room) {
        vf = &font_bold_36;
        wv = text_width(vf, value);
    }
    if (wv + wu > room) {
        wv = room - wu;
    }
    int total = (has_icon ? ICON_SIZE + ICON_GAP : 0) + wv + wu;
    int x0 = 180 - total / 2;
    if (x0 < (has_icon ? 20 : 30)) {
        x0 = has_icon ? 20 : 30;
    }
    if (has_icon) {
        rect(x0 - 6, cy - ICON_SIZE / 2 - 6, ICON_SIZE + 12, ICON_SIZE + 12, (ICON_SIZE + 12) / 2, 0x222222, -1);
        icon_show(icon, x0, cy - ICON_SIZE / 2);
        x0 += ICON_SIZE + ICON_GAP;
    }
    text(vf, color, value, x0, cy, wv + 2, LV_TEXT_ALIGN_LEFT);
    if (unit[0]) {  // top of the unit's label box at the top of the value's label box
        int top = cy - lv_font_get_line_height(vf) / 2;
        text(&font_bold_36, color, unit, x0 + wv, top + lv_font_get_line_height(&font_bold_36) / 2, wu + 2,
             LV_TEXT_ALIGN_LEFT);
    }
}

static void page_widget(void)
{
    widget_view_t *v = &s_view;
    widget_view(cur_widget(), v);
    if (v->type == VIEW_IMAGE) {
        bool pic = media_show(cur_widget());
        if (!pic) {
            header(v->name, v->accent);
            block_centered(&font_bold_26, C_INK, v->label[0] ? v->label : "Noch kein Bild", 150, 250, 2);
            if (v->sub[0]) {
                text(&font_med_20, C_INK2, v->sub, 180, 204, 250, LV_TEXT_ALIGN_CENTER);
            }
            if (v->value[0]) {
                text(&font_med_20, C_INK2, v->value, 180, 234, 200, LV_TEXT_ALIGN_CENTER);
            }
        } else if (!s_focus || v->media) {  // tap shows the picture alone, except for media controls
            image_caption(v);
        }
        if (v->has_progress) {
            progress_ring(v->fraction, pic ? 0x222222 : C_TRACK, v->accent);
        }
        if (v->media) {
            media_button(44, pic ? 150 : 180, LV_SYMBOL_PREV, pic);
            media_button(316, pic ? 150 : 180, LV_SYMBOL_NEXT, pic);
            if (!pic) {
                media_button(180, 290, strstr(v->sub, "Pause") ? LV_SYMBOL_PLAY : LV_SYMBOL_PAUSE, false);
            }
        } else if (v->status_error && !pic) {  // pictures speak for themselves; only errors show
            text(&font_med_20, COLOR_RED, v->status, 180, 300, 220, LV_TEXT_ALIGN_CENTER);
        }
        return;
    }
    // weather: the scene fills the page, the text sits on the sky
    if (v->type == VIEW_BIG && v->scene[0] && scene_show(v->scene, false)) {
        uint32_t fg = scene_text_on(), fg2 = fg == C_INK ? 0x222222 : 0xDDDDDD;
        if (!v->n_rows) {
            text(&font_bold_30, fg, v->label[0] ? v->label : v->name, 180, 112, 260, LV_TEXT_ALIGN_CENTER);
            value_with_unit(v->value[0] ? v->value : "–", v->value[0] ? v->unit : "", fg, 186, "", 320);
            block_centered(&font_med_26, fg, v->sub, 258, 270, 2);
        } else {
            // the details: place, now, how it feels, and the next days on a calm band
            text(&font_bold_26, fg, v->label[0] ? v->label : v->name, 180, 60, 230, LV_TEXT_ALIGN_CENTER);
            value_with_unit(v->value[0] ? v->value : "–", v->value[0] ? v->unit : "", fg, 116, "", 300);
            text(&font_med_26, fg, v->sub, 180, 170, 290, LV_TEXT_ALIGN_CENTER);
            if (v->details[0]) {
                text(&font_med_20, fg2, v->details, 180, 198, 300, LV_TEXT_ALIGN_CENTER);
            }
            int rows = v->n_rows > 3 ? 3 : v->n_rows;
            lv_obj_t *band = rect(50, 214, 260, 8 + rows * 30, 14, fg == C_INK ? C_WHITE : C_BLACK, -1);
            lv_obj_set_style_bg_opa(band, fg == C_INK ? LV_OPA_50 : LV_OPA_40, 0);
            for (int i = 0; i < rows; i++) {
                int cy = 232 + i * 30;
                forecast_row(v->rows[i].title, v->rows[i].sub, cy, fg, fg2);
            }
        }
        if (v->status_error || (v->status[0] && !v->n_rows)) {  // the forecast fills the bottom
            text(&font_med_20, v->status_error ? COLOR_RED : fg2, v->status, 180, v->n_rows ? 318 : 316, 200,
                 LV_TEXT_ALIGN_CENTER);
        }
        return;
    }
    // ring views (gauge, timer) keep the edge free; the others get the app's status bar
    if (v->type == VIEW_GAUGE || v->type == VIEW_TIMER) {
        text(&font_bold_30, ink(v->accent), v->name, 180, 64, 220, LV_TEXT_ALIGN_CENTER);
    } else {
        header(v->name, v->accent);
    }
    switch (v->type) {
    case VIEW_BIG:
        text(&font_med_26, C_INK2, v->label, 180, 116, 260, LV_TEXT_ALIGN_CENTER);
        value_with_unit(v->value[0] ? v->value : "–", v->value[0] ? v->unit : "", ink(v->color), 190, v->icon, 320);
        block_centered(&font_med_26, C_INK, v->sub, 262, 270, 2);
        break;
    case VIEW_GAUGE: {
        arc_ex(164, 12, 135, 405, C_TRACK, true);
        int end = 135 + (int)(270.0f * v->fraction + 0.5f);
        if (end > 136) {
            arc_ex(164, 12, 135, end, v->color, true);
        }
        text(&font_med_26, C_INK2, v->label, 180, 120, 240, LV_TEXT_ALIGN_CENTER);
        value_with_unit(v->value[0] ? v->value : "–", v->value[0] ? v->unit : "", ink(v->color), 190, v->icon, 290);
        if (strchr(v->sub, '\n')) {  // two lines (PV: battery, then grid), smaller to stay off the ring
            block_centered(&font_med_20, C_INK, v->sub, 272, 230, 2);
        } else {
            text(&font_med_26, C_INK, v->sub, 180, 262, 250, LV_TEXT_ALIGN_CENTER);
        }
        break;
    }
    case VIEW_LIST: {
        if (v->n_rows == 0) {
            block_centered(&font_med_26, C_INK2, v->empty, 190, 260, 2);
            break;
        }
        int first = s_focus && s_sel > 3 ? s_sel - 3 : 0;
        for (int i = first; i < v->n_rows && i < first + 4; i++) {
            int top = 94 + (i - first) * 52;
            const widget_row_t *r = &v->rows[i];
            bool sel = s_focus && i == s_sel;
            if (sel) {
                rect(44, top, 272, 52, 8, v->accent, -1);
            }
            rect(55, top + 19, 14, 14, 7, r->color, C_INK);
            text(&font_bold_26, sel ? fg_on(v->accent) : C_INK, r->title, 80, top + 17, 230, LV_TEXT_ALIGN_LEFT);
            text(&font_med_20, sel ? fg_on(v->accent) : C_INK2, r->sub, 80, top + 40, 230, LV_TEXT_ALIGN_LEFT);
        }
        break;
    }
    case VIEW_TIMER: {
        arc(164, 12, 0, 180, C_TRACK);
        arc(164, 12, 180, 360, C_TRACK);
        if (v->timer_total_s > 0 && v->timer_left_s > 0) {
            int sweep = (int)(360.0f * v->timer_left_s / v->timer_total_s + 0.5f);
            if (sweep >= 360) {
                arc(164, 12, -90, 90, v->accent);
                arc(164, 12, 90, 270, v->accent);
            } else if (sweep > 0) {
                arc_ex(164, 12, -90, -90 + sweep, v->accent, true);
            }
        }
        char buf[16];
        snprintf(buf, sizeof buf, "%d:%02d", v->timer_left_s / 60, v->timer_left_s % 60);
        text(&font_time_104, C_INK, buf, 180, 180, 300, LV_TEXT_ALIGN_CENTER);
        const char *hint = v->timer == TIMER_RUNNING ? "Tippen: Pause"
                           : v->timer == TIMER_PAUSED ? "Pausiert · Tippen: weiter"
                           : v->timer == TIMER_DONE   ? "Fertig"
                           : s_focus                  ? "Drehen: Minuten · Tippen: Start"
                                                      : "Tippen: Minuten einstellen";
        text(&font_med_26, C_INK2, hint, 180, 258, 260, LV_TEXT_ALIGN_CENTER);
        break;
    }
    default:
        break;
    }
    if (v->status[0]) {
        text(&font_med_20, v->status_error ? COLOR_RED : C_INK2, v->status, 180, 314, 220, LV_TEXT_ALIGN_CENTER);
    }
}

static void rebuild(void)
{
    s_eye[0] = s_eye[1] = s_lid[0] = s_lid[1] = s_zz = NULL;  // deleted with s_root
    lv_obj_clean(s_root);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(C_BG), 0);
    s_media_used = false;
    s_icon_used = false;
    s_scene_used = false;
    if (M.overlay.kind != OVERLAY_NONE) {
        ui_media_release();
        icon_release();
        scene_release();
        lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
        overlay_card();
        return;
    }
    if (s_standby) {
        ui_media_release();
        icon_release();
        scene_release();
        lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
        page_eyes();
        return;
    }
    if (s_page >= page_count()) {
        s_page = page_count() - 1;  // a widget was removed
    }
    switch (kind()) {
    case PAGE_WATCH: page_watch(); break;
    case PAGE_CLAUDE: page_claude(); break;
    case PAGE_TIMELINE: page_timeline(); break;
    case PAGE_WIDGET: page_widget(); break;
    case PAGE_DECK: page_deck(); break;
    case PAGE_VOLUME: page_volume(); break;
    default: page_settings(); break;
    }
    if (!s_focus) {
        page_dots();
    }
    if (!s_media_used) {
        ui_media_release();
    }
    if (!s_icon_used) {
        icon_release();
    }
    if (!s_scene_used) {
        scene_release();
    }
    lv_obj_set_style_bg_opa(s_root, s_media_used || s_scene_used ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
}

// ---- input ------------------------------------------------------------------------

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void go(int page)
{
    s_page = (page + page_count()) % page_count();
    s_focus = false;
    s_sel = 0;
    s_dial = -1;
}

static void decide(bool allow)
{
    proto_send_decision(M.overlay.ask_id, allow);
    M.overlay.kind = OVERLAY_NONE;
    haptics_play(1);
}

static void open_detail(uint32_t color, const char *cap, const char *title, const char *body, const char *foot)
{
    overlay_t *o = &M.overlay;
    memset(o, 0, sizeof *o);
    o->kind = OVERLAY_DETAIL;
    s_read_off = 0;
    o->color = color;
    model_copy(o->cap, cap, sizeof o->cap);
    model_copy(o->title, title, sizeof o->title);
    model_copy(o->body, body, sizeof o->body);
    model_copy(o->foot, foot, sizeof o->foot);
    if (s_read_text) {  // the whole text, not just what fits the overlay
        if (body != s_read_text) {
            model_copy(s_read_text, body, READ_TEXT_SIZE);
        }
        o->long_body = true;
    }
    s_read_gen++;  // an article still loading belongs to the reader before
}

// A list row: its whole text now, the article behind its link when it has loaded.
static void open_row(int w, int row, uint32_t color, const char *cap, const char *title, const char *fallback,
                     const char *foot)
{
    char link[320] = "";
    char *text = s_read_text;
    if (!text || !widget_row_detail(w, row, text, READ_TEXT_SIZE, link, sizeof link) || !text[0]) {
        text = (char *)fallback;
    }
    bool article = !strncmp(link, "http://", 7) || !strncmp(link, "https://", 8);
    model_copy(s_read_foot, foot, sizeof s_read_foot);
    open_detail(color, cap, title, text, article ? "Lade den ganzen Artikel …" : foot);
    if (article && net_state() == NET_ONLINE) {
        article_load(link, s_read_gen);
    } else {
        model_copy(M.overlay.foot, foot, sizeof M.overlay.foot);
    }
}

void ui_reader_article(int gen, const char *text)
{
    ui_lock();
    overlay_t *o = &M.overlay;
    if (o->kind == OVERLAY_DETAIL && o->long_body && gen == s_read_gen && s_read_text) {
        if (text && strlen(text) > strlen(s_read_text)) {  // the article; a feed with the whole text stays
            model_copy(s_read_text, text, READ_TEXT_SIZE);
        }
        model_copy(o->foot, s_read_foot, sizeof o->foot);
        s_dirty = true;
    }
    ui_unlock();
}

static void rotate(int d)
{
    if (M.overlay.kind == OVERLAY_ASK) {
        M.overlay.choice = !M.overlay.choice;
        return;
    }
    if (M.overlay.kind != OVERLAY_NONE) {  // reader: scroll; a note stays while it is read
        s_read_off += d * (s_read_max > 900 ? 120 : 45);  // long articles: four lines a step
        s_read_off = s_read_off < 0 ? 0 : s_read_off > s_read_max ? s_read_max : s_read_off;
        M.overlay.until_ms = 0;
        return;
    }
    if (kind() == PAGE_VOLUME && s_focus) {
        if (usb_send_media(d > 0 ? "vol_up" : "vol_down")) {
            s_volume = clampi(s_volume + d * 6, 0, 100);  // macOS moves in 1/16 steps
            s_muted = false;
        }
        return;
    }
    if (kind() == PAGE_DECK && s_dial >= 0 && s_dial < M.n_actions) {
        const action_t *a = &M.actions[s_dial];
        for (int i = 0; i < (d < 0 ? -d : d); i++) {
            proto_press(d > 0 ? a->right : a->left);
        }
        s_dial_pos += d;
        return;
    }
    if (!s_focus) {
        go(s_page + d);
        return;
    }
    if (kind() == PAGE_CONNECTION) {
        settings_rotate(d);
        return;
    }
    if (kind() == PAGE_WIDGET) {
        if (widget_type(cur_widget()) == VIEW_IMAGE) {  // picture alone: turning moves on
            go(s_page + d);
        } else if (widget_type(cur_widget()) == VIEW_TIMER) {
            widget_timer_adjust(cur_widget(), d);
        } else {
            widget_view(cur_widget(), &s_view);
            s_sel = clampi(s_sel + d, 0, s_view.n_rows > 0 ? s_view.n_rows - 1 : 0);
        }
        return;
    }
    int n = kind() == PAGE_CLAUDE ? model_session_count() : kind() == PAGE_TIMELINE ? M.n_timeline : M.n_actions;
    s_sel = clampi(s_sel + d, 0, n > 0 ? n - 1 : 0);
}

// Timer: tap starts (first tap while stopped selects minutes with the knob), pauses and resumes.
// Lists: tap selects rows, a second tap opens the row. Images: tap hides the caption.
// Big and gauge: tap fetches again.
static void tap_widget(int x)
{
    int w = cur_widget();
    widget_view(w, &s_view);
    switch (s_view.type) {
    case VIEW_TIMER:
        if (s_view.timer == TIMER_STOPPED && !s_focus) {
            s_focus = true;
        } else {
            s_focus = false;
            widget_timer_tap(w);
        }
        break;
    case VIEW_IMAGE:
        if (s_view.media) {  // music: left back, right forward, centre play/pause (USB media keys)
            if (usb_send_media(x < 120 ? "prev" : x > 240 ? "next" : "play_pause")) {
                haptics_play(1);
            }
        } else if (s_view.label[0] || s_view.sub[0]) {  // the whole caption to read
            open_detail(s_view.accent, s_view.name, s_view.label, s_view.sub, s_view.status);
        }
        break;
    case VIEW_LIST:
        if (!s_focus) {
            if (s_view.n_rows > 0) {
                s_focus = true;
                s_sel = 0;
            }
        } else if (s_sel < s_view.n_rows) {
            const widget_row_t *r = &s_view.rows[s_sel];
            open_row(w, s_sel, r->color, s_view.name, r->title, r->text[0] ? r->text : r->sub,
                     r->text[0] ? r->sub : s_view.status);
        }
        break;
    default:
        widget_refresh(w);
        haptics_play(1);
        break;
    }
}

static void tap(int x, int y)
{
    overlay_t *o = &M.overlay;
    if (o->kind == OVERLAY_ASK) {
        if (y >= 230 && y <= 300) {
            o->choice = x >= 180;  // tapping a button picks it directly
        }
        decide(o->choice == 1);
        return;
    }
    if (o->kind != OVERLAY_NONE) {
        o->kind = OVERLAY_NONE;
        return;
    }
    if (kind() == PAGE_WIDGET) {
        tap_widget(x);
        return;
    }
    if (kind() == PAGE_DECK) {
        deck_tap(x, y);
        return;
    }
    if (!s_focus) {
        switch (kind()) {
        case PAGE_WATCH: go(PAGE_CLAUDE); return;
        case PAGE_CONNECTION: s_set = SET_MENU; s_set_sel = 0; break;
        case PAGE_TIMELINE: s_sel = model_timeline_now_index(); break;
        case PAGE_VOLUME:
            if (!keys_ok()) {
                return;
            }
            break;
        default: s_sel = 0; break;
        }
        s_focus = true;
        return;
    }
    if (kind() == PAGE_CONNECTION) {
        settings_tap(x, y);
        return;
    }
    char foot[48], dur[16];
    switch (kind()) {
    case PAGE_CLAUDE: {
        session_t *s = model_session_at(s_sel);
        if (s) {
            duration(dur, sizeof dur, s->since);
            snprintf(foot, sizeof foot, "%s%s%s", state_word(s), dur[0] ? " seit " : "", dur);
            open_detail(s->state == SESSION_DONE || s->state == SESSION_IDLE ? C_G1 : model_session_color(s),
                        s->cloud ? "Claude Code · Cloud" : "Claude Code · lokal", s->name, s->text, foot);
        }
        break;
    }
    case PAGE_TIMELINE:
        if (s_sel < M.n_timeline) {
            const timeline_item_t *e = &M.timeline[s_sel];
            open_detail(e->color, "Timeline", e->title, e->sub, "");
        }
        break;
    case PAGE_VOLUME:
        if (usb_send_media("mute")) {
            s_muted = !s_muted;
        }
        break;
    }
}

static void back(void)
{
    if (M.overlay.kind == OVERLAY_ASK) {
        M.overlay.kind = OVERLAY_NONE;  // no answer: knobd falls back to the terminal prompt
    } else if (M.overlay.kind != OVERLAY_NONE) {
        M.overlay.kind = OVERLAY_NONE;
    } else if (s_focus && kind() == PAGE_CONNECTION && settings_back()) {
        // one step back inside the settings
    } else if (kind() == PAGE_DECK && s_dial >= 0) {
        s_dial = -1;  // out of the dial, the key stays chosen
    } else if (s_focus) {
        s_focus = false;
    } else if (kind() == PAGE_WIDGET && widget_type(cur_widget()) == VIEW_TIMER) {
        widget_view(cur_widget(), &s_view);
        if (s_view.timer == TIMER_PAUSED || s_view.timer == TIMER_DONE) {
            widget_timer_reset(cur_widget());
        } else {
            go(PAGE_WATCH);
        }
    } else {
        go(PAGE_WATCH);
    }
}

// Which input keeps the knob awake, at most every 10 s, to knobd's log (no serial console here).
static void input_log(const char *what)
{
    static int64_t last;
    int64_t now = model_uptime_ms();
    if (now - last > 10000) {
        last = now;
        char msg[48];
        snprintf(msg, sizeof msg, "Eingabe: %s", what);
        proto_send_log("info", msg);
    }
}

// Any input ends the standby; the input that woke the knob does nothing else.
static bool wake_by(const char *what)
{
    input_log(what);
    s_input_ms = model_uptime_ms();
    if (!s_standby) {
        return false;
    }
    s_standby = false;
    display_set_backlight(SETTINGS.brightness);
    s_dirty = true;
    return true;
}

static void touch_event(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        s_press = p;
        return;
    }
    if (wake_by("Touch")) {
        return;
    }
    int dx = p.x - s_press.x, dy = p.y - s_press.y;
    if (dx > 60 && dx > 2 * (dy < 0 ? -dy : dy)) {
        back();  // swipe right
    } else if (dx * dx + dy * dy < 24 * 24) {
        tap(p.x, p.y);
    } else {
        return;
    }
    s_dirty = true;
}

static void tick(lv_timer_t *t)
{
    int steps = knob_take_steps();
    if (steps && s_standby) {  // the eyes follow the knob; only a tap wakes
        input_log("Knopf");
        eyes_turn(steps);
        steps = 0;
    }
    while (steps) {
        rotate(steps > 0 ? 1 : -1);
        steps += steps > 0 ? -1 : 1;
        s_dirty = true;
    }
    int64_t now_ms = model_uptime_ms();
    if (s_standby && M.overlay.kind != OVERLAY_NONE) {
        wake_by("Meldung");  // a notification or an approval request
    } else if (!s_standby && SETTINGS.standby_min && M.overlay.kind == OVERLAY_NONE && !settings_busy() &&
               now_ms - s_input_ms > SETTINGS.standby_min * 60000LL) {
        s_standby = true;
        s_standby_ms = now_ms;
        proto_send_log("info", "Standby");
        go(PAGE_WATCH);
        display_set_backlight(SETTINGS.brightness / 3 > 12 ? SETTINGS.brightness / 3 : 12);
        s_dirty = true;
    }
    if (M.overlay.until_ms && M.overlay.kind != OVERLAY_NONE && now_ms > M.overlay.until_ms) {
        M.overlay.kind = OVERLAY_NONE;
        s_dirty = true;
    }
    int64_t second = now_ms / 1000;
    if (second != s_last_second) {  // clock, countdowns, durations
        s_last_second = second;
        widget_tick();
        // A rebuild redraws the whole screen, which stalls animations (weather, GIFs). So: once a
        // minute for the clock and the ages of widget data; every second only where seconds show.
        bool seconds = M.overlay.kind == OVERLAY_ASK || kind() == PAGE_CONNECTION ||
                       (kind() == PAGE_WIDGET && widget_type(cur_widget()) == VIEW_TIMER);
        int64_t minute = (model_now() ? model_now() : second) / 60;
        if (seconds || minute != s_last_minute) {
            s_last_minute = minute;
            s_dirty = true;
        }
    }
    if (s_flash_ms && now_ms - s_flash_ms > 700 && now_ms - s_flash_ms < 760) {
        s_dirty = true;
    }
    if (s_dirty) {
        s_dirty = false;
        rebuild();
    }
}

// How long drawing takes, to knobd's log every 30 s: frames per second and milliseconds per frame.
static int64_t s_refr_start, s_refr_sum, s_refr_max, s_refr_window;
static int s_refr_n;

static void refr_event(lv_event_t *e)
{
    int64_t now = esp_timer_get_time();
    if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
        s_refr_start = now;
        return;
    }
    if (!s_refr_start) {
        return;
    }
    int64_t us = now - s_refr_start;
    s_refr_sum += us;
    s_refr_max = us > s_refr_max ? us : s_refr_max;
    s_refr_n++;
    if (!s_refr_window) {
        s_refr_window = now;
    } else if (now - s_refr_window > 30000000) {
        static const char *const PAGES[] = {"Uhr", "Claude", "Timeline", "Widget", "Deck", "Lautstärke", "Einstellungen"};
        char msg[120];
        snprintf(msg, sizeof msg, "Zeichnen auf %s: %.1f Bilder/s, Ø %lld ms, max %lld ms", PAGES[kind()],
                 s_refr_n * 1e6 / (double)(now - s_refr_window), s_refr_sum / s_refr_n / 1000, s_refr_max / 1000);
        proto_send_log("info", msg);
        s_refr_window = now;
        s_refr_sum = s_refr_max = 0;
        s_refr_n = 0;
    }
}

void ui_debug_input(const char *what, int n, int x, int y)
{
    if (strcmp(what, "standby") && !s_standby) {
        s_input_ms = model_uptime_ms();  // counts as use: no standby in the middle of a check
    }
    if (!strcmp(what, "rotate")) {
        if (s_standby) {
            eyes_turn(n);
        } else {
            for (int i = 0; i < (n < 0 ? -n : n); i++) {
                rotate(n < 0 ? -1 : 1);
            }
        }
    } else if (!strcmp(what, "tap")) {
        if (!wake_by("Test")) {
            tap(x, y);
        }
    } else if (!strcmp(what, "back")) {
        if (!wake_by("Test")) {
            back();
        }
    } else if (!strcmp(what, "standby")) {
        s_input_ms = model_uptime_ms() - SETTINGS.standby_min * 60000LL - 1000;
        if (!SETTINGS.standby_min) {  // standby off: go now anyway
            s_standby = true;
            s_standby_ms = model_uptime_ms();
            go(PAGE_WATCH);
        }
    } else if (!strcmp(what, "wake")) {
        wake_by("Test");
    } else if (!strcmp(what, "page")) {  // straight to page n (0 = watch face)
        wake_by("Test");
        M.overlay.kind = OVERLAY_NONE;
        go(n);
    }
    s_dirty = true;
}

void ui_init(void)
{
    s_read_text = heap_caps_malloc(READ_TEXT_SIZE, MALLOC_CAP_SPIRAM);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BLACK), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_root = lv_obj_create(scr);
    lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_root, 360, 360);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_root, 0, 0);
    lv_obj_set_style_border_width(s_root, 0, 0);
    lv_obj_set_style_radius(s_root, 0, 0);

    // one transparent layer on top takes all touches, so rebuilding never loses a press
    lv_obj_t *touch = lv_obj_create(lv_layer_top());
    lv_obj_set_size(touch, 360, 360);
    lv_obj_set_style_bg_opa(touch, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(touch, 0, 0);
    lv_obj_remove_flag(touch, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(touch, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(touch, touch_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(touch, touch_event, LV_EVENT_RELEASED, NULL);

    lv_timer_create(tick, 20, NULL);
    lv_display_add_event_cb(lv_display_get_default(), refr_event, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(lv_display_get_default(), refr_event, LV_EVENT_REFR_READY, NULL);
    lv_timer_create(icon_animate, 40, NULL);   // 25 frames a second for the icon
    lv_timer_create(scene_animate, 40, NULL);  // and for the weather scene
    lv_timer_create(eyes_animate, 33, NULL);   // the eyes in standby, 30 a second
    rebuild();
}
