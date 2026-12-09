// Widgets on the board (docs/widgets.md): stored in their own NVS partition, fetched over Wi-Fi,
// rendered as pages. All functions except widget_init must be called with the UI lock held.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#define MAX_WIDGETS 8
#define WIDGET_MAX_JSON 6144   // stored size: spec (max 4096 by the format) plus entered values
#define WIDGET_ROWS 6

typedef enum { VIEW_BIG, VIEW_LIST, VIEW_GAUGE, VIEW_TIMER } view_type_t;
typedef enum { TIMER_STOPPED, TIMER_RUNNING, TIMER_PAUSED, TIMER_DONE } timer_state_t;

typedef struct {
    uint32_t color;
    char title[96];
    char sub[128];
} widget_row_t;

// Everything a widget page shows, rendered from spec + data.
typedef struct {
    view_type_t type;
    char name[32];
    uint32_t accent;
    uint32_t color;
    char label[64];
    char value[32];   // big: value, gauge: displayed text
    char unit[16];
    char sub[128];
    float fraction;   // gauge 0..1
    int n_rows;
    widget_row_t rows[WIDGET_ROWS];
    char empty[64];
    char status[48];  // footer: age of the data or the error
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

// Install or replace (same id). json is the widget, optionally with "values". err gets a German reason.
bool widget_install(const char *json, char *err, size_t err_size);
bool widget_remove(const char *id);
bool widget_set_data(const char *id, const cJSON *data);  // for "source": {"push": true}
void widget_refresh(int index);                            // fetch again now

// The list as JSON for knobd and the board's web page: [{"id","name","type","status"}]
cJSON *widget_list_json(void);

// Timer widgets: tap and knob.
void widget_timer_tap(int index);
void widget_timer_adjust(int index, int delta_minutes);
void widget_timer_reset(int index);
void widget_tick(void);  // once a second: timers that ran out
