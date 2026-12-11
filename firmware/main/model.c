#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_timer.h"
#include "settings.h"

model_t M;

int64_t model_uptime_ms(void) { return esp_timer_get_time() / 1000; }

int64_t model_now(void)
{
    time_t t = time(NULL);
    return t > 1700000000 ? (int64_t)t : 0;
}

void model_set_time(int64_t epoch, int tz_min)
{
    struct timeval tv = {.tv_sec = (time_t)epoch};
    settimeofday(&tv, NULL);
    if (!SETTINGS.tz[0]) {
        char tz[24];  // POSIX: "<LOC>-01:00" means one hour east of UTC
        int a = abs(tz_min);
        snprintf(tz, sizeof tz, "<LOC>%c%02d:%02d", tz_min >= 0 ? '-' : '+', a / 60, a % 60);
        setenv("TZ", tz, 1);
        tzset();
    }
}

void model_copy(char *dst, const char *src, unsigned size)
{
    if (!size) {
        return;
    }
    if (!src) {
        src = "";
    }
    size_t n = strlen(src);
    if (n >= size) {
        n = size - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) {
            n--;  // do not cut a UTF-8 character in half
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

uint32_t model_color(const char *name, uint32_t fallback)
{
    static const struct {
        const char *name;
        uint32_t rgb;
    } colors[] = {
        {"orange", COLOR_ORANGE}, {"blue", COLOR_BLUE}, {"green", COLOR_GREEN}, {"red", COLOR_RED},
        {"yellow", COLOR_YELLOW}, {"gray", COLOR_GRAY}, {"white", COLOR_WHITE},
    };
    if (!name || !*name) {
        return fallback;
    }
    for (size_t i = 0; i < sizeof colors / sizeof colors[0]; i++) {
        if (strcmp(name, colors[i].name) == 0) {
            return colors[i].rgb;
        }
    }
    return fallback;
}

uint32_t model_session_color(const session_t *s)
{
    switch (s->state) {
    case SESSION_WORKING: return COLOR_ORANGE;
    case SESSION_WAITING: return COLOR_BLUE;
    default: return COLOR_GRAY;
    }
}

int model_session_count(void)
{
    int n = 0;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        n += M.sessions[i].used;
    }
    return n;
}

session_t *model_session_at(int index)
{
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (M.sessions[i].used && index-- == 0) {
            return &M.sessions[i];
        }
    }
    return NULL;
}

static session_t *find_session(const char *id)
{
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (M.sessions[i].used && strcmp(M.sessions[i].id, id) == 0) {
            return &M.sessions[i];
        }
    }
    return NULL;
}

session_t *model_session_upsert(const char *id)
{
    session_t *s = find_session(id);
    if (s) {
        return s;
    }
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (!M.sessions[i].used) {
            s = &M.sessions[i];
            break;
        }
    }
    if (!s) {  // full: replace the oldest finished session, or else the oldest one
        for (int i = 0; i < MAX_SESSIONS; i++) {
            session_t *c = &M.sessions[i];
            bool c_done = c->state == SESSION_DONE || c->state == SESSION_IDLE;
            bool s_done = s && (s->state == SESSION_DONE || s->state == SESSION_IDLE);
            if (!s || (c_done && !s_done) || (c_done == s_done && c->since < s->since)) {
                s = c;
            }
        }
    }
    memset(s, 0, sizeof *s);
    s->used = true;
    model_copy(s->id, id, sizeof s->id);
    s->since = model_now();
    return s;
}

void model_session_remove(const char *id)
{
    session_t *s = find_session(id);
    if (!s) {
        return;
    }
    // keep insertion order: shift the following sessions down
    int i = s - M.sessions;
    memmove(&M.sessions[i], &M.sessions[i + 1], (MAX_SESSIONS - i - 1) * sizeof(session_t));
    memset(&M.sessions[MAX_SESSIONS - 1], 0, sizeof(session_t));
}

bool model_status_set(const char *key, const char *label, uint32_t color)
{
    for (int i = 0; i < M.n_status; i++) {
        if (strcmp(M.status[i].key, key) == 0) {
            if (!color) {
                memmove(&M.status[i], &M.status[i + 1], (M.n_status - i - 1) * sizeof(status_t));
                M.n_status--;
                return true;
            }
            bool same = M.status[i].color == color && strncmp(M.status[i].label, label, sizeof M.status[i].label - 1) == 0;
            M.status[i].color = color;
            model_copy(M.status[i].label, label, sizeof M.status[i].label);
            return !same;
        }
    }
    if (!color || M.n_status >= MAX_STATUS) {
        return false;
    }
    status_t *st = &M.status[M.n_status++];
    model_copy(st->key, key, sizeof st->key);
    model_copy(st->label, label, sizeof st->label);
    st->color = color;
    return true;
}

void model_timeline_add(int64_t at, uint32_t color, const char *title, const char *sub)
{
    if (M.n_timeline >= MAX_TIMELINE) {  // drop the oldest
        memmove(&M.timeline[0], &M.timeline[1], (MAX_TIMELINE - 1) * sizeof(timeline_item_t));
        M.n_timeline--;
    }
    int i = M.n_timeline;
    while (i > 0 && M.timeline[i - 1].at > at) {  // keep sorted by time
        M.timeline[i] = M.timeline[i - 1];
        i--;
    }
    timeline_item_t *t = &M.timeline[i];
    t->at = at;
    t->color = color;
    model_copy(t->title, title, sizeof t->title);
    model_copy(t->sub, sub, sizeof t->sub);
    M.n_timeline++;
}

void model_timeline_clear_future(void)
{
    int64_t now = model_now();
    int keep = 0;
    for (int i = 0; i < M.n_timeline; i++) {
        if (M.timeline[i].at <= now) {
            M.timeline[keep++] = M.timeline[i];
        }
    }
    M.n_timeline = keep;
}

int model_timeline_now_index(void)
{
    int64_t now = model_now();
    for (int i = 0; i < M.n_timeline; i++) {
        if (M.timeline[i].at > now) {
            return i;
        }
    }
    return M.n_timeline > 0 ? M.n_timeline - 1 : 0;
}

void model_forget_host(void)
{
    memset(M.sessions, 0, sizeof M.sessions);
    M.n_status = 0;
    M.n_timeline = 0;
    M.n_actions = 0;
    M.app[0] = '\0';
}
