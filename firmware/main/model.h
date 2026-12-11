// What the board shows. Changed by the protocol task and the UI; guard with ui_lock().
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MAX_SESSIONS 8
#define MAX_STATUS 8
#define MAX_TIMELINE 24
#define MAX_ACTIONS 8

#define COLOR_ORANGE 0xFF5500
#define COLOR_BLUE 0x00AAFF
#define COLOR_GREEN 0x00AA55
#define COLOR_RED 0xFF0055
#define COLOR_YELLOW 0xFFAA00
#define COLOR_GRAY 0x555555
#define COLOR_WHITE 0xFFFFFF

typedef enum { SESSION_IDLE, SESSION_WORKING, SESSION_WAITING, SESSION_DONE } session_state_t;

typedef struct {
    bool used;
    char id[40];
    char name[44];
    bool cloud;
    session_state_t state;
    int64_t since;  // epoch seconds
    char text[200];
} session_t;

typedef struct {
    char key[24];
    char label[48];
    uint32_t color;
} status_t;

typedef struct {
    int64_t at;  // epoch seconds
    uint32_t color;
    char title[48];
    char sub[64];
} timeline_item_t;

// keys, media and dial the board does itself (USB keyboard); ACTION_MAC: knobd does it on the Mac
typedef enum { ACTION_KEYS, ACTION_MEDIA, ACTION_MAC, ACTION_DIAL } action_kind_t;

typedef struct {
    char id[24];
    char label[36];
    action_kind_t kind;
    char kind_name[12];  // as knobd named it ("run", "open", …), sent back with the action
    char arg[24];        // keys spec or media name
    char left[24];       // dial: one step to the left / right (keys spec or media name)
    char right[24];
    char icon[12];       // deck symbol (ui.c deck_icon), "" = the label's first letters
    uint32_t color;
    // live state from knobd ("deck_state"); has_state false = none known
    bool has_state, on;
    char st_icon[12];
    char st_label[36];
    uint32_t st_color;   // 0 = keep color
} action_t;

typedef enum { OVERLAY_NONE, OVERLAY_NOTE, OVERLAY_ASK, OVERLAY_DETAIL } overlay_kind_t;

typedef struct {
    overlay_kind_t kind;
    uint32_t color;
    char cap[48];
    char title[160];
    char body[640];
    bool long_body;     // the reader's text is in ui.c's long buffer (feeds, articles)
    char foot[48];
    char ask_id[16];
    char detail[200];
    int choice;         // ask: 0 = deny, 1 = allow
    int64_t until_ms;   // auto close (uptime ms), 0 = stays
} overlay_t;

typedef struct {
    session_t sessions[MAX_SESSIONS];
    status_t status[MAX_STATUS];
    int n_status;
    timeline_item_t timeline[MAX_TIMELINE];
    int n_timeline;
    action_t actions[MAX_ACTIONS];
    int n_actions;
    char app[32];
    overlay_t overlay;
} model_t;

extern model_t M;

int64_t model_uptime_ms(void);
int64_t model_now(void);                 // epoch seconds from the system clock, 0 while unknown
// Clock from knobd. The time zone comes from the settings, else from tz_min (minutes east of UTC).
void model_set_time(int64_t epoch, int tz_min);

uint32_t model_color(const char *name, uint32_t fallback);

// Another Mac took the knob: drop what the last one sent (sessions, status, timeline, deck).
void model_forget_host(void);
uint32_t model_session_color(const session_t *s);
int model_session_count(void);
session_t *model_session_at(int index);  // index among used sessions, in insertion order
session_t *model_session_upsert(const char *id);
void model_session_remove(const char *id);

bool model_status_set(const char *key, const char *label, uint32_t color);  // color 0 removes; true if it changed
void model_timeline_add(int64_t at, uint32_t color, const char *title, const char *sub);
void model_timeline_clear_future(void);
int model_timeline_now_index(void);      // first item in the future, or the last one

// Copy with truncation; always terminates.
void model_copy(char *dst, const char *src, unsigned size);
