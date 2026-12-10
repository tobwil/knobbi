// Widgets on the board (docs/widgets.md): stored in their own NVS partition, fetched over Wi-Fi,
// rendered as pages. All functions except widget_init must be called with the UI lock held.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#define MAX_WIDGETS 24  // the table lives in PSRAM; 24 x 6 KB fit the 256 KB widget partition
#define WIDGET_MAX_JSON 6144   // stored size: spec (max 4096 by the format) plus entered values
#define WIDGET_ROWS 6
#define WIDGET_IMAGE_SIDE 360  // decoded JPEGs fill the screen

typedef enum { VIEW_BIG, VIEW_LIST, VIEW_GAUGE, VIEW_TIMER, VIEW_IMAGE } view_type_t;
typedef enum { TIMER_STOPPED, TIMER_RUNNING, TIMER_PAUSED, TIMER_DONE } timer_state_t;

typedef struct {
    uint32_t color;
    char title[160];
    char sub[128];
    char text[512];  // "text": what the reader shows when the row is opened (e.g. a feed's summary)
} widget_row_t;

// Everything a widget page shows, rendered from spec + data.
typedef struct {
    view_type_t type;
    char name[32];
    uint32_t accent;
    uint32_t color;
    char label[160];
    char icon[24];    // big, gauge: animated icon (icons.h), "" for none
    char details[128];  // big: a line of details under the value ("Gefühlt 3° · Wind 18 km/h")
    char scene[24];   // big: animated weather over the whole page ("regen", "schnee-nacht", ...), "" for none
    char value[32];   // big: value, gauge: displayed text
    char unit[16];
    char sub[256];
    float fraction;   // gauge 0..1
    int n_rows;
    widget_row_t rows[WIDGET_ROWS];
    char empty[64];
    char status[48];  // footer: age of the data or the error
    bool media;       // image: "controls": "media" (tap left/centre/right: prev, play/pause, next)
    bool has_progress;  // image: ring from "progress" (in fraction); time text in value
    bool status_error;
    // timer
    timer_state_t timer;
    int timer_left_s;
    int timer_total_s;
} widget_view_t;

esp_err_t widget_init(void);  // loads the installed widgets and starts the fetch task

int widget_count(void);
const char *widget_id(int index);
view_type_t widget_type(int index);
void widget_view(int index, widget_view_t *out);
// A list row's whole "text" and its "link" (the article to load), unshortened. UI lock held.
bool widget_row_detail(int index, int row, char *text, size_t text_size, char *link, size_t link_size);

// Picture of an image widget. kind is IMAGE_NONE until one has loaded. JPEG: data is
// WIDGET_IMAGE_SIDE² RGB565 pixels; GIF: data is the file. seq changes with every new picture.
// Valid until ui_media_release() is called (from the widget code, UI lock held).
typedef struct {
    int kind;  // image_kind_t
    const void *data;
    size_t len;
    uint32_t seq;
} widget_image_t;
bool widget_image(int index, widget_image_t *out);

// Install or replace (same id). json is the widget, optionally with "values". err gets a German reason.
bool widget_install(const char *json, char *err, size_t err_size);
bool widget_remove(const char *id);
bool widget_set_enabled(const char *id, bool on);  // off: no page, no fetching; stays installed
bool widget_reorder(const cJSON *ids);              // array of ids, first = first page
// The installed widget with its values, without secret values; "_secret_set" lists the secret
// settings that have one. Caller deletes. NULL if not installed.
cJSON *widget_spec_json(const char *id);
// View of an installed, switched-on widget that has data, by id (the watch face takes the weather).
bool widget_view_of(const char *id, widget_view_t *out);
// A true/false field of a widget's last data (e.g. "playing" of spotify). False if absent.
bool widget_data_true(const char *id, const char *key);
bool widget_set_data(const char *id, const cJSON *data);  // for "source": {"push": true}
void widget_refresh(int index);
// Values of a board source ("energie") for widgets with "source": {"local": name}. UI lock held.
void widget_set_local(const char *name, const cJSON *data);                            // fetch again now

// The list as JSON for knobd and the board's web page: [{"id","name","type","off","color","status","error"}]
cJSON *widget_list_json(void);

// Timer widgets: tap and knob.
void widget_timer_tap(int index);
void widget_timer_adjust(int index, int delta_minutes);
void widget_timer_reset(int index);
void widget_tick(void);  // once a second: timers that ran out
