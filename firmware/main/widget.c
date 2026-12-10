#include "widget.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "display.h"
#include "feed.h"
#include "image.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "haptics.h"
#include "model.h"
#include "net.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "proto.h"
#include "ui.h"
#include "widget_tpl.h"

static const char *TAG = "widget";

#define PARTITION "widgets"
#define NS "w"
#define ORDER_KEY "_order"
#define MAX_RESPONSE (96 * 1024)
#define MAX_IMAGE (3 * 1024 * 1024)  // GIFs (GIPHY fixed_height: up to ~3 MB); JPEGs are far smaller

typedef struct {
    char id[16];
    char name[32];
    bool off;  // installed but switched off: no page, no fetching (stored as "_off" in the spec)
    uint32_t accent;
    view_type_t type;
    cJSON *spec;
    cJSON *cfg;     // setting values (strings)
    cJSON *data;    // last response
    bool push;      // data comes from knobd
    char local[16]; // data comes from the board itself ("energie")
    bool has_url;
    int every_s;
    int64_t fetched;   // epoch seconds of the last good data (0: none)
    int64_t next_ms;   // uptime of the next fetch
    char error[40];
    char alert_last[64];
    bool primed;       // first result seen: alerts fire only on later changes
    // timer
    timer_state_t timer;
    int timer_total_s;
    int timer_left_s;
    int64_t timer_end_ms;
    // image
    char img_want[512];  // src rendered from the last data
    char img_have[512];  // src of the picture held (or that failed)
    image_kind_t img_kind;
    void *img;  // RGB565 pixels (JPEG) or the GIF file
    size_t img_len;
    uint32_t img_seq;
    char img_error[40];
    int64_t img_retry_ms;  // uptime of the next try after a failed picture
} widget_t;

static widget_t *W;  // MAX_WIDGETS entries in PSRAM (internal RAM is kept for Wi-Fi and TLS)
static int s_count;
static nvs_handle_t s_nvs;
static bool s_nvs_ok;

static void *psram_malloc(size_t size) { return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT); }

// ---- helpers --------------------------------------------------------------------------

static const char *jstr(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static int find(const char *id)
{
    for (int i = 0; i < s_count; i++) {
        if (strcmp(W[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

static tpl_ctx_t ctx_of(const widget_t *w)
{
    return (tpl_ctx_t){.root = w->data, .cfg = w->cfg, .now = model_now()};
}

static uint32_t color_of(const cJSON *field, const tpl_ctx_t *ctx, uint32_t fallback)
{
    char name[16];
    tpl_render_json(field, ctx, name, sizeof name);
    return model_color(name, fallback);
}

static view_type_t type_of(const char *s)
{
    if (s && strcmp(s, "list") == 0) {
        return VIEW_LIST;
    }
    if (s && strcmp(s, "gauge") == 0) {
        return VIEW_GAUGE;
    }
    if (s && strcmp(s, "timer") == 0) {
        return VIEW_TIMER;
    }
    if (s && strcmp(s, "image") == 0) {
        return VIEW_IMAGE;
    }
    return VIEW_BIG;
}

static const char *TYPE_NAMES[] = {"big", "list", "gauge", "timer", "image"};

// Setting defaults, then the entered "values".
static cJSON *build_cfg(const cJSON *spec)
{
    cJSON *cfg = cJSON_CreateObject();
    const cJSON *s;
    cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(spec, "settings"))
    {
        const char *key = jstr(s, "key");
        if (!key) {
            continue;
        }
        const cJSON *d = cJSON_GetObjectItemCaseSensitive(s, "default");
        char buf[128] = "";
        tpl_render_json(d, &(tpl_ctx_t){0}, buf, sizeof buf);  // strings and numbers as text
        cJSON_DeleteItemFromObjectCaseSensitive(cfg, key);
        cJSON_AddStringToObject(cfg, key, buf);
    }
    const cJSON *v;
    cJSON_ArrayForEach(v, cJSON_GetObjectItemCaseSensitive(spec, "values"))
    {
        char buf[256] = "";
        if (cJSON_IsString(v)) {
            snprintf(buf, sizeof buf, "%s", v->valuestring);
        } else {
            tpl_render_json(v, &(tpl_ctx_t){0}, buf, sizeof buf);
        }
        cJSON_DeleteItemFromObjectCaseSensitive(cfg, v->string);
        cJSON_AddStringToObject(cfg, v->string, buf);
    }
    return cfg;
}

static bool valid_id(const char *id)
{
    size_t n = id ? strlen(id) : 0;
    if (n < 1 || n > 15) {
        return false;
    }
    for (const char *c = id; *c; c++) {
        if (!(islower((unsigned char)*c) || isdigit((unsigned char)*c) || *c == '-')) {
            return false;
        }
    }
    return true;
}

// Same checks as validate() in widgets/engine.js, in German.
static bool check(const cJSON *spec, char *err, size_t size)
{
#define FAIL(...) do { snprintf(err, size, __VA_ARGS__); return false; } while (0)
    if (!cJSON_IsObject(spec)) FAIL("Kein JSON-Objekt.");
    const cJSON *ver = cJSON_GetObjectItemCaseSensitive(spec, "knobbi_widget");
    if (!cJSON_IsNumber(ver) || ver->valueint != 1) FAIL("\"knobbi_widget\": 1 fehlt.");
    if (!valid_id(jstr(spec, "id"))) FAIL("\"id\": 1–15 Zeichen aus a–z, 0–9 und -.");
    const char *name = jstr(spec, "name");
    if (!name || !name[0] || strlen(name) > 96) FAIL("\"name\" fehlt.");
    const cJSON *view = cJSON_GetObjectItemCaseSensitive(spec, "view");
    const char *type = jstr(view, "type");
    if (!type || (strcmp(type, "big") && strcmp(type, "list") && strcmp(type, "gauge") && strcmp(type, "timer") &&
                  strcmp(type, "image")))
        FAIL("\"view.type\" muss big, list, gauge, image oder timer sein.");
    if (!strcmp(type, "image") && !jstr(view, "src")) FAIL("\"view.src\": Adresse des Bildes fehlt.");
    if (!strcmp(type, "list") && !jstr(view, "items")) FAIL("\"view.items\": Pfad zum Array fehlt.");
    if ((!strcmp(type, "big") || !strcmp(type, "gauge")) && !cJSON_GetObjectItemCaseSensitive(view, "value"))
        FAIL("\"view.value\" fehlt.");
    const cJSON *src = cJSON_GetObjectItemCaseSensitive(spec, "source");
    const char *format = jstr(src, "format");
    if (format && strcmp(format, "json") && strcmp(format, "rss")) FAIL("\"source.format\" muss json oder rss sein.");
    const char *local = jstr(src, "local");
    if (local && strcmp(local, "energie")) FAIL("\"source.local\": nur \"energie\" gibt es.");
    if (src && !local) {
        if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(src, "push"))) {
            cJSON *cfg = build_cfg(spec);
            char url[16];
            tpl_ctx_t ctx = {.cfg = cfg};
            tpl_render(jstr(src, "url"), &ctx, url, sizeof url);
            cJSON_Delete(cfg);
            if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7) && !strchr(url, '.'))
                FAIL("\"source.url\" muss mit https:// oder http:// beginnen.");
        }
    } else if (!src && strcmp(type, "timer")) {  // local sources ("energie") need no url
        FAIL("\"source\" fehlt.");
    }
    return true;
#undef FAIL
}

static void free_image(widget_t *w)
{
    if (w->img) {
        ui_media_release();
        free(w->img);
    }
    w->img = NULL;
    w->img_kind = IMAGE_NONE;
    w->img_len = 0;
}

static void apply_local(widget_t *w);

static void load_into(widget_t *w, cJSON *spec)
{
    free_image(w);
    cJSON_Delete(w->spec);
    cJSON_Delete(w->cfg);
    cJSON_Delete(w->data);
    memset(w, 0, sizeof *w);
    w->spec = spec;
    w->cfg = build_cfg(spec);
    snprintf(w->id, sizeof w->id, "%s", jstr(spec, "id"));
    w->off = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(spec, "_off"));
    model_copy(w->name, jstr(spec, "name"), sizeof w->name);
    w->accent = model_color(jstr(spec, "color") ? jstr(spec, "color") : "", COLOR_WHITE);
    const cJSON *view = cJSON_GetObjectItemCaseSensitive(spec, "view");
    w->type = type_of(jstr(view, "type"));
    const cJSON *src = cJSON_GetObjectItemCaseSensitive(spec, "source");
    w->push = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(src, "push"));
    snprintf(w->local, sizeof w->local, "%s", jstr(src, "local") ? jstr(src, "local") : "");
    w->has_url = !w->push && !w->local[0] && jstr(src, "url");
    const cJSON *every = cJSON_GetObjectItemCaseSensitive(src, "every");
    w->every_s = cJSON_IsNumber(every) && every->valueint >= 60 ? every->valueint : 300;
    if (w->type == VIEW_TIMER) {
        tpl_ctx_t ctx = ctx_of(w);
        char buf[16];
        tpl_render_json(cJSON_GetObjectItemCaseSensitive(view, "minutes"), &ctx, buf, sizeof buf);
        int m = atoi(buf);
        w->timer_total_s = (m >= 1 && m <= 180 ? m : 25) * 60;
        w->timer_left_s = w->timer_total_s;
    }
}

static void save_order(void)
{
    char order[MAX_WIDGETS * 17] = "";
    for (int i = 0; i < s_count; i++) {
        strcat(order, W[i].id);
        strcat(order, ",");
    }
    nvs_set_str(s_nvs, ORDER_KEY, order);
    nvs_commit(s_nvs);
}

static void save_spec(const widget_t *w)
{
    char *text = s_nvs_ok ? cJSON_PrintUnformatted(w->spec) : NULL;
    if (text) {
        nvs_set_str(s_nvs, w->id, text);
        nvs_commit(s_nvs);
    }
    cJSON_free(text);
}

// The pages show only switched-on widgets: index i of the public API is the i-th of those.
static int vis(int i)
{
    for (int k = 0; k < s_count; k++) {
        if (!W[k].off && i-- == 0) {
            return k;
        }
    }
    return -1;
}

static void timer_reset_at(int i);
static void view_at(int i, widget_view_t *v);

// ---- public API (UI lock held) ----------------------------------------------------------

int widget_count(void)
{
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        n += !W[i].off;
    }
    return n;
}
const char *widget_id(int i)
{
    i = vis(i);
    return i >= 0 ? W[i].id : "";
}
view_type_t widget_type(int i)
{
    i = vis(i);
    return i >= 0 ? W[i].type : VIEW_BIG;
}

bool widget_set_enabled(const char *id, bool on)
{
    int i = find(id);
    if (i < 0) {
        return false;
    }
    W[i].off = !on;
    cJSON_DeleteItemFromObjectCaseSensitive(W[i].spec, "_off");
    if (!on) {
        cJSON_AddBoolToObject(W[i].spec, "_off", true);
        timer_reset_at(i);
        model_status_set(W[i].id, "", 0);
    } else {
        W[i].next_ms = 0;  // fetch now
    }
    save_spec(&W[i]);
    ui_changed();
    return true;
}

bool widget_reorder(const cJSON *ids)
{
    widget_t *sorted = heap_caps_malloc(sizeof(widget_t) * MAX_WIDGETS, MALLOC_CAP_SPIRAM);
    if (!sorted) {
        return false;
    }
    bool taken[MAX_WIDGETS] = {0};
    int n = 0;
    const cJSON *id;
    cJSON_ArrayForEach(id, ids)
    {
        int i = cJSON_IsString(id) ? find(id->valuestring) : -1;
        if (i >= 0 && !taken[i]) {
            sorted[n++] = W[i];
            taken[i] = true;
        }
    }
    for (int i = 0; i < s_count; i++) {  // widgets missing from the list keep their place at the end
        if (!taken[i]) {
            sorted[n++] = W[i];
        }
    }
    memcpy(W, sorted, sizeof W[0] * (size_t)s_count);
    free(sorted);
    if (s_nvs_ok) {
        save_order();
    }
    ui_changed();
    return true;
}

cJSON *widget_spec_json(const char *id)
{
    int i = find(id);
    if (i < 0) {
        return NULL;
    }
    cJSON *spec = cJSON_Duplicate(W[i].spec, true);
    cJSON *values = cJSON_GetObjectItemCaseSensitive(spec, "values");
    cJSON *set = cJSON_AddArrayToObject(spec, "_secret_set");
    const cJSON *s;
    cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(spec, "settings"))
    {
        const char *key = jstr(s, "key");
        if (key && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "secret"))) {
            const char *v = jstr(W[i].cfg, key);
            if (v && v[0]) {
                cJSON_AddItemToArray(set, cJSON_CreateString(key));
            }
            cJSON_DeleteItemFromObjectCaseSensitive(values, key);  // secrets never leave the board
        }
    }
    return spec;
}

bool widget_install(const char *json, char *err, size_t err_size)
{
    if (strlen(json) > WIDGET_MAX_JSON) {
        snprintf(err, err_size, "Zu groß (höchstens %d Byte).", WIDGET_MAX_JSON);
        return false;
    }
    cJSON *spec = cJSON_Parse(json);
    if (!spec) {
        snprintf(err, err_size, "Kein gültiges JSON.");
        return false;
    }
    if (!check(spec, err, err_size)) {
        cJSON_Delete(spec);
        return false;
    }
    const char *id = jstr(spec, "id");
    int i = find(id);
    cJSON_DeleteItemFromObjectCaseSensitive(spec, "_secret_set");
    if (i >= 0 && !cJSON_GetObjectItemCaseSensitive(spec, "values")) {
        // An update of the widget without values (knobctl widget add file.json) keeps the settings.
        const cJSON *old = cJSON_GetObjectItemCaseSensitive(W[i].spec, "values");
        if (old) {
            cJSON_AddItemToObject(spec, "values", cJSON_Duplicate(old, true));
        }
    }
    if (i >= 0) {
        // Editing: a secret left empty keeps the stored value (the board never shows it), and a
        // switched-off widget stays off.
        const cJSON *s;
        cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(spec, "settings"))
        {
            const char *key = jstr(s, "key");
            const char *old = key ? jstr(W[i].cfg, key) : NULL;
            if (!old || !old[0] || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(s, "secret"))) {
                continue;
            }
            cJSON *values = cJSON_GetObjectItemCaseSensitive(spec, "values");
            if (!cJSON_IsObject(values)) {
                cJSON_DeleteItemFromObjectCaseSensitive(spec, "values");
                values = cJSON_AddObjectToObject(spec, "values");
            }
            const char *now = jstr(values, key);
            if (!now || !now[0]) {
                cJSON_DeleteItemFromObjectCaseSensitive(values, key);
                cJSON_AddStringToObject(values, key, old);
            }
        }
        if (W[i].off && !cJSON_GetObjectItemCaseSensitive(spec, "_off")) {
            cJSON_AddBoolToObject(spec, "_off", true);
        }
    }
    if (i < 0) {
        if (s_count >= MAX_WIDGETS) {
            snprintf(err, err_size, "Schon %d Widgets installiert.", MAX_WIDGETS);
            cJSON_Delete(spec);
            return false;
        }
        i = s_count++;
    } else {
        timer_reset_at(i);
        model_status_set(W[i].id, "", 0);
    }
    char *text = cJSON_PrintUnformatted(spec);
    if (s_nvs_ok && text) {
        nvs_set_str(s_nvs, id, text);
    }
    cJSON_free(text);
    load_into(&W[i], spec);
    apply_local(&W[i]);
    if (s_nvs_ok) {
        save_order();
    }
    ESP_LOGI(TAG, "installed %s", W[i].id);
    ui_changed();
    return true;
}

bool widget_remove(const char *id)
{
    int i = find(id);
    if (i < 0) {
        return false;
    }
    model_status_set(W[i].id, "", 0);
    if (s_nvs_ok) {
        nvs_erase_key(s_nvs, W[i].id);
    }
    free_image(&W[i]);
    cJSON_Delete(W[i].spec);
    cJSON_Delete(W[i].cfg);
    cJSON_Delete(W[i].data);
    memmove(&W[i], &W[i + 1], sizeof W[0] * (size_t)(s_count - i - 1));
    s_count--;
    memset(&W[s_count], 0, sizeof W[0]);
    if (s_nvs_ok) {
        save_order();
    }
    ui_changed();
    return true;
}

// Ring segment and alert after new data.
static void after_data(widget_t *w)
{
    if (w->type == VIEW_IMAGE) {  // the fetch task loads the picture as soon as the address changes
        tpl_ctx_t c = ctx_of(w);
        tpl_render_json(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(w->spec, "view"), "src"), &c,
                        w->img_want, sizeof w->img_want);
    }
    if (w->off) {
        return;  // a switched-off widget keeps its data but shows nothing, not even ring or alert
    }
    tpl_ctx_t ctx = ctx_of(w);
    const cJSON *ring = cJSON_GetObjectItemCaseSensitive(w->spec, "ring");
    if (ring) {
        char label[48];
        tpl_render_json(cJSON_GetObjectItemCaseSensitive(ring, "label"), &ctx, label, sizeof label);
        if (model_status_set(w->id, label[0] ? label : w->name, color_of(cJSON_GetObjectItemCaseSensitive(ring, "color"), &ctx, 0))) {
            ui_changed();  // the ring on the watch face changed
        }
    }
    const cJSON *alert = cJSON_GetObjectItemCaseSensitive(w->spec, "alert");
    if (alert) {
        char on[64];
        tpl_render_json(cJSON_GetObjectItemCaseSensitive(alert, "on"), &ctx, on, sizeof on);
        if (w->primed && on[0] && strcmp(on, w->alert_last) != 0) {
            char title[96], body[240], color[16];
            tpl_render_json(cJSON_GetObjectItemCaseSensitive(alert, "title"), &ctx, title, sizeof title);
            tpl_render_json(cJSON_GetObjectItemCaseSensitive(alert, "body"), &ctx, body, sizeof body);
            tpl_render_json(cJSON_GetObjectItemCaseSensitive(alert, "color"), &ctx, color, sizeof color);
            const cJSON *haptic = cJSON_GetObjectItemCaseSensitive(alert, "haptic");
            cJSON *n = cJSON_CreateObject();
            cJSON_AddStringToObject(n, "color", color[0] ? color : "red");
            cJSON_AddStringToObject(n, "cap", w->name);
            cJSON_AddStringToObject(n, "title", title[0] ? title : w->name);
            cJSON_AddStringToObject(n, "body", body);
            cJSON_AddNumberToObject(n, "haptic", cJSON_IsNumber(haptic) ? haptic->valueint : 12);
            proto_show_notify(n);
            cJSON_Delete(n);
        }
        snprintf(w->alert_last, sizeof w->alert_last, "%s", on);
    }
    w->primed = true;
    if (w->type == VIEW_IMAGE) {  // the fetch task loads it when it differs from the one held
        tpl_render_json(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(w->spec, "view"), "src"),
                        &ctx, w->img_want, sizeof w->img_want);
    }
}

bool widget_set_data(const char *id, const cJSON *data)
{
    int i = find(id);
    if (i < 0 || !data) {
        return false;
    }
    cJSON_Delete(W[i].data);
    W[i].data = cJSON_Duplicate(data, true);
    W[i].fetched = model_now() ? model_now() : 1;
    W[i].error[0] = '\0';
    after_data(&W[i]);
    ui_widget_changed(W[i].id);
    return true;
}

// Last values of the board's own sources, for widgets installed later.
static cJSON *s_local;

static void apply_local(widget_t *w)
{
    if (!s_local || strcmp(w->local, "energie")) {
        return;
    }
    cJSON_Delete(w->data);
    w->data = cJSON_Duplicate(s_local, true);
    w->fetched = model_now() ? model_now() : 1;
    // the source reports its own trouble in "fehler"; it shows in the footer
    const char *e = jstr(s_local, "fehler");
    snprintf(w->error, sizeof w->error, "%s", e ? e : "");
    after_data(w);
}

void widget_set_local(const char *name, const cJSON *data)
{
    if (strcmp(name, "energie") || !data) {
        return;
    }
    cJSON_Delete(s_local);
    s_local = cJSON_Duplicate(data, true);
    for (int i = 0; i < s_count; i++) {
        apply_local(&W[i]);
        if (!strcmp(W[i].local, "energie")) {
            ui_widget_changed(W[i].id);
        }
    }
}

void widget_refresh(int i)
{
    i = vis(i);
    if (i >= 0 && i < s_count) {
        W[i].next_ms = 0;
    }
}

cJSON *widget_list_json(void)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < s_count; i++) {
        widget_view_t *v = malloc(sizeof *v);
        if (!v) {
            break;
        }
        view_at(i, v);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", W[i].id);
        cJSON_AddStringToObject(o, "name", W[i].name);
        cJSON_AddStringToObject(o, "type", TYPE_NAMES[W[i].type]);
        cJSON_AddBoolToObject(o, "off", W[i].off);
        char hex[8];
        snprintf(hex, sizeof hex, "#%06lX", (unsigned long)W[i].accent);
        cJSON_AddStringToObject(o, "color", hex);
        cJSON_AddStringToObject(o, "status", v->status);
        cJSON_AddBoolToObject(o, "error", v->status_error);
        cJSON_AddItemToArray(arr, o);
        free(v);
    }
    return arr;
}

// ---- view ---------------------------------------------------------------------------

static void status_line(const widget_t *w, widget_view_t *v)
{
    int64_t now = model_now();
    char age[24] = "";
    if (w->fetched && now && now >= w->fetched) {
        int64_t m = (now - w->fetched) / 60;
        if (m < 1) {
            snprintf(age, sizeof age, "gerade eben");
        } else if (m < 60) {
            snprintf(age, sizeof age, "vor %d min", (int)m);
        } else {
            snprintf(age, sizeof age, "vor %d h", (int)(m / 60));
        }
    }
    v->status_error = w->error[0] != '\0';
    if (w->type == VIEW_TIMER) {
        v->status[0] = '\0';
    } else if (w->error[0]) {
        snprintf(v->status, sizeof v->status, "%s%s%s", w->error, age[0] ? " · " : "", age);
    } else if (w->type == VIEW_IMAGE && w->data && w->img_error[0] && !strcmp(w->img_want, w->img_have)) {
        snprintf(v->status, sizeof v->status, "%s", w->img_error);
        v->status_error = true;
    } else if (w->type == VIEW_IMAGE && w->data && !w->img && w->img_want[0]) {
        snprintf(v->status, sizeof v->status, "Bild lädt …");
    } else if (!w->data) {
        snprintf(v->status, sizeof v->status, "%s",
                 w->push ? "wartet auf Daten" : w->local[0] ? "wartet auf Messwerte" : net_state() == NET_ONLINE ? "lädt …" : "kein WLAN");
    } else {
        snprintf(v->status, sizeof v->status, "%s", age);
    }
}

void widget_view(int i, widget_view_t *v) { view_at(vis(i), v); }

bool widget_data_true(const char *id, const char *key)
{
    int i = find(id);
    return i >= 0 && W[i].data && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(W[i].data, key));
}

bool widget_view_of(const char *id, widget_view_t *out)
{
    int i = find(id);
    if (i < 0 || W[i].off || !W[i].data) {
        return false;
    }
    view_at(i, out);
    return true;
}

bool widget_row_detail(int index, int row, char *text, size_t text_size, char *link, size_t link_size)
{
    text[0] = link[0] = '\0';
    int i = vis(index);
    if (i < 0 || i >= s_count || W[i].type != VIEW_LIST || !W[i].data) {
        return false;
    }
    widget_t *w = &W[i];
    tpl_ctx_t ctx = ctx_of(w);
    const cJSON *view = cJSON_GetObjectItemCaseSensitive(w->spec, "view");
    const char *path = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(view, "items"));
    const cJSON *items = tpl_lookup_json(path ? path : "", &ctx), *item;
    int n = 0;
    cJSON_ArrayForEach(item, items)  // the same rows as view_at() (same "where")
    {
        tpl_ctx_t ic = ctx;
        ic.item = item;
        const cJSON *where = cJSON_GetObjectItemCaseSensitive(view, "where");
        if (where) {
            char keep[8];
            if (!tpl_render_json(where, &ic, keep, sizeof keep)) {
                continue;
            }
        }
        if (n++ == row) {
            tpl_render_json(cJSON_GetObjectItemCaseSensitive(view, "text"), &ic, text, text_size);
            tpl_render_json(cJSON_GetObjectItemCaseSensitive(view, "link"), &ic, link, link_size);
            return true;
        }
    }
    return false;
}

static void view_at(int i, widget_view_t *v)
{
    memset(v, 0, sizeof *v);
    if (i < 0 || i >= s_count) {
        return;
    }
    widget_t *w = &W[i];
    tpl_ctx_t ctx = ctx_of(w);
    const cJSON *view = cJSON_GetObjectItemCaseSensitive(w->spec, "view");
#define F(k) cJSON_GetObjectItemCaseSensitive(view, k)
    v->type = w->type;
    v->accent = w->accent;
    snprintf(v->name, sizeof v->name, "%s", w->name);
    v->color = color_of(F("color"), &ctx, w->accent);
    status_line(w, v);
    switch (w->type) {
    case VIEW_BIG:
    case VIEW_GAUGE: {
        tpl_render_json(F("label"), &ctx, v->label, sizeof v->label);
        tpl_render_json(F("icon"), &ctx, v->icon, sizeof v->icon);
        tpl_render_json(F("scene"), &ctx, v->scene, sizeof v->scene);
        tpl_render_json(F("details"), &ctx, v->details, sizeof v->details);
        const cJSON *fixed;  // "rows": fixed lines under the value (a forecast), title and sub each
        cJSON_ArrayForEach(fixed, F("rows"))
        {
            if (v->n_rows >= WIDGET_ROWS) {
                break;
            }
            widget_row_t *r = &v->rows[v->n_rows++];
            tpl_render_json(cJSON_GetObjectItemCaseSensitive(fixed, "title"), &ctx, r->title, sizeof r->title);
            tpl_render_json(cJSON_GetObjectItemCaseSensitive(fixed, "sub"), &ctx, r->sub, sizeof r->sub);
            r->color = w->accent;
        }
        tpl_render_json(F("unit"), &ctx, v->unit, sizeof v->unit);
        tpl_render_json(F("sub"), &ctx, v->sub, sizeof v->sub);
        char value[32];
        tpl_render_json(F("value"), &ctx, value, sizeof value);
        if (w->type == VIEW_GAUGE && F("text")) {
            tpl_render_json(F("text"), &ctx, v->value, sizeof v->value);
        } else {
            snprintf(v->value, sizeof v->value, "%s", value);
        }
        if (w->type == VIEW_GAUGE) {
            char lo_s[24] = "0", hi_s[24] = "100";
            if (F("min")) {
                tpl_render_json(F("min"), &ctx, lo_s, sizeof lo_s);
            }
            if (F("max")) {
                tpl_render_json(F("max"), &ctx, hi_s, sizeof hi_s);
            }
            double lo, hi, x;
            if (tpl_parse_num(value, &x) && tpl_parse_num(lo_s, &lo) && tpl_parse_num(hi_s, &hi) && hi != lo) {
                double f = (x - lo) / (hi - lo);
                v->fraction = (float)(f < 0 ? 0 : f > 1 ? 1 : f);
            }
        }
        if (!w->data) {
            v->value[0] = '\0';
        }
        break;
    }
    case VIEW_LIST: {
        tpl_render_json(F("empty"), &ctx, v->empty, sizeof v->empty);
        const cJSON *items = w->data ? tpl_lookup_json(jstr(view, "items") ? jstr(view, "items") : "", &ctx) : NULL;
        const cJSON *mx = F("max");
        int max = cJSON_IsNumber(mx) ? mx->valueint : 5;
        max = max < 1 ? 1 : max > WIDGET_ROWS ? WIDGET_ROWS : max;
        const cJSON *item;
        if (cJSON_IsArray(items)) {
            cJSON_ArrayForEach(item, items)
            {
                if (v->n_rows >= max) {
                    break;
                }
                tpl_ctx_t ic = ctx;
                ic.item = item;
                if (F("where")) {
                    char keep[8];
                    if (!tpl_render_json(F("where"), &ic, keep, sizeof keep)) {
                        continue;
                    }
                }
                widget_row_t *r = &v->rows[v->n_rows++];
                tpl_render_json(F("title"), &ic, r->title, sizeof r->title);
                tpl_render_json(F("sub"), &ic, r->sub, sizeof r->sub);
                tpl_render_json(F("text"), &ic, r->text, sizeof r->text);
                r->color = color_of(F("color"), &ic, w->accent);
            }
        }
        if (!v->empty[0]) {
            snprintf(v->empty, sizeof v->empty, "%s", w->data ? "Keine Einträge" : "");
        }
        break;
    }
    case VIEW_IMAGE: {
        tpl_render_json(F("label"), &ctx, v->label, sizeof v->label);
        tpl_render_json(F("sub"), &ctx, v->sub, sizeof v->sub);
        tpl_render_json(F("time"), &ctx, v->value, sizeof v->value);
        if (F("progress")) {
            char buf[24];
            tpl_render_json(F("progress"), &ctx, buf, sizeof buf);
            float f = strtof(buf, NULL);
            v->fraction = f < 0 ? 0 : f > 1 ? 1 : f;
            v->has_progress = true;
        }
        const char *controls = jstr(view, "controls");
        v->media = controls && strcmp(controls, "media") == 0;
        break;
    }
    case VIEW_TIMER:
        v->timer = w->timer;
        v->timer_total_s = w->timer_total_s;
        v->timer_left_s = w->timer == TIMER_RUNNING ? (int)((w->timer_end_ms - model_uptime_ms() + 999) / 1000)
                                                     : w->timer_left_s;
        if (v->timer_left_s < 0) {
            v->timer_left_s = 0;
        }
        break;
    }
#undef F
}

bool widget_image(int i, widget_image_t *out)
{
    i = vis(i);
    memset(out, 0, sizeof *out);
    if (i < 0 || i >= s_count || !W[i].img) {
        return false;
    }
    out->kind = W[i].img_kind;
    out->data = W[i].img;
    out->len = W[i].img_len;
    out->seq = W[i].img_seq;
    return true;
}

// ---- timer --------------------------------------------------------------------------

void widget_timer_tap(int i)
{
    i = vis(i);
    if (i < 0 || i >= s_count || W[i].type != VIEW_TIMER) {
        return;
    }
    widget_t *w = &W[i];
    int64_t now = model_uptime_ms();
    switch (w->timer) {
    case TIMER_STOPPED:
    case TIMER_PAUSED:
        w->timer = TIMER_RUNNING;
        w->timer_end_ms = now + (int64_t)w->timer_left_s * 1000;
        model_status_set(w->id, w->name, w->accent);
        break;
    case TIMER_RUNNING:
        w->timer = TIMER_PAUSED;
        w->timer_left_s = (int)((w->timer_end_ms - now + 999) / 1000);
        break;
    case TIMER_DONE:
        widget_timer_reset(i);
        break;
    }
    haptics_play(1);
    ui_changed();
}

void widget_timer_adjust(int i, int delta)
{
    i = vis(i);
    if (i < 0 || i >= s_count || W[i].type != VIEW_TIMER || W[i].timer != TIMER_STOPPED) {
        return;
    }
    int m = W[i].timer_total_s / 60 + delta;
    m = m < 1 ? 1 : m > 180 ? 180 : m;
    W[i].timer_total_s = W[i].timer_left_s = m * 60;
}

void widget_timer_reset(int i) { timer_reset_at(vis(i)); }

static void timer_reset_at(int i)
{
    if (i < 0 || i >= s_count || W[i].type != VIEW_TIMER) {
        return;
    }
    W[i].timer = TIMER_STOPPED;
    W[i].timer_left_s = W[i].timer_total_s;
    model_status_set(W[i].id, "", 0);
}

void widget_tick(void)
{
    int64_t now = model_uptime_ms();
    for (int i = 0; i < s_count; i++) {
        widget_t *w = &W[i];
        if (w->type == VIEW_TIMER && w->timer == TIMER_RUNNING && now >= w->timer_end_ms) {
            w->timer = TIMER_DONE;
            w->timer_left_s = 0;
            model_status_set(w->id, "", 0);
            cJSON *n = cJSON_CreateObject();
            cJSON_AddStringToObject(n, "color", "orange");
            cJSON_AddStringToObject(n, "cap", w->name);
            cJSON_AddStringToObject(n, "title", "Zeit ist um");
            char body[48];
            snprintf(body, sizeof body, "%d Minuten geschafft.", w->timer_total_s / 60);
            cJSON_AddStringToObject(n, "body", body);
            cJSON_AddNumberToObject(n, "haptic", 10);
            proto_show_notify(n);
            cJSON_Delete(n);
        }
    }
}

// ---- fetching -----------------------------------------------------------------------

typedef struct {
    char id[16];
    bool rss;  // "format": "rss": feed text, converted by feed_parse()
    char url[512];
    int n_headers;
    char hname[4][48];
    char hvalue[4][256];
} request_t;

// Header whose placeholders all render empty is left out (optional tokens).
static bool header_value(const char *tpl, const tpl_ctx_t *ctx, char *out, size_t size)
{
    tpl_render(tpl, ctx, out, size);
    if (!strstr(tpl, "{{")) {
        return true;
    }
    char literal[256], *o = literal;
    for (const char *p = tpl; *p && o < literal + sizeof literal - 1;) {
        const char *a = strstr(p, "{{"), *b = a ? strstr(a + 2, "}}") : NULL;
        if (!a || !b) {
            while (*p && o < literal + sizeof literal - 1) {
                *o++ = *p++;
            }
            break;
        }
        while (p < a && o < literal + sizeof literal - 1) {
            *o++ = *p++;
        }
        p = b + 2;
    }
    *o = '\0';
    return strcmp(out, literal) != 0;
}

// Picks the widget that is due next and renders its request. UI lock held.
static bool next_due(request_t *req)
{
    if (net_state() != NET_ONLINE) {
        return false;  // nothing to fetch without Wi-Fi; avoids failed first tries after a start
    }
    int64_t now = model_uptime_ms();
    for (int i = 0; i < s_count; i++) {
        widget_t *w = &W[i];
        if (w->off || !w->has_url || now < w->next_ms) {
            continue;
        }
        w->next_ms = now + (int64_t)w->every_s * 1000;
        tpl_ctx_t ctx = ctx_of(w);
        const cJSON *src = cJSON_GetObjectItemCaseSensitive(w->spec, "source");
        snprintf(req->id, sizeof req->id, "%s", w->id);
        const char *format = jstr(src, "format");
        req->rss = format && strcmp(format, "rss") == 0;
        tpl_render(jstr(src, "url"), &ctx, req->url, sizeof req->url);
        req->n_headers = 0;
        const cJSON *h;
        cJSON_ArrayForEach(h, cJSON_GetObjectItemCaseSensitive(src, "headers"))
        {
            if (req->n_headers < 4 && cJSON_IsString(h) &&
                header_value(h->valuestring, &ctx, req->hvalue[req->n_headers], sizeof req->hvalue[0])) {
                snprintf(req->hname[req->n_headers], sizeof req->hname[0], "%s", h->string);
                req->n_headers++;
            }
        }
        return true;
    }
    return false;
}

// GET url into a PSRAM buffer of at most max bytes (NUL-terminated, length in *out_len).
// Follows up to 5 redirects (Google Apps Script answers with one). cut_ok: a longer answer is
// cut instead of failing. err gets a short German reason.
// "https://https://x" (a setting that asked for the address without the scheme, filled with it)
// becomes "https://x"; an address without a scheme gets https://.
static void fix_url(const char *in, char *out, size_t size)
{
    while (!strncmp(in, "https://", 8) && (!strncmp(in + 8, "https://", 8) || !strncmp(in + 8, "http://", 7))) {
        in += 8;
    }
    snprintf(out, size, strstr(in, "://") ? "%s" : "https://%s", in);
}

static void fetch_log(const char *url, const char *what)
{
    char msg[160];
    int path = (int)strcspn(url, "?");  // never the query: it can hold API keys
    snprintf(msg, sizeof msg, "Abruf %.*s: %s", path < 80 ? path : 80, url, what);
    proto_send_log("warn", msg);
}

static char *fetch(const char *url_in, const request_t *hdr, size_t max, bool cut_ok, size_t *out_len, char *err,
                   size_t err_size)
{
    static char url[600];
    fix_url(url_in, url, sizeof url);
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,  // some CDNs send header lines longer than 2 KB
        .buffer_size_tx = 2048,  // long redirect targets
        .user_agent = "Knobbi/" FIRMWARE_VERSION,
        .max_redirection_count = 5,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        snprintf(err, err_size, "Adresse ungültig");
        return NULL;
    }
    for (int i = 0; hdr && i < hdr->n_headers; i++) {
        esp_http_client_set_header(c, hdr->hname[i], hdr->hvalue[i]);
    }
    char *body = NULL;
    int status = 0;
    for (int hop = 0; hop <= 5; hop++) {
        esp_err_t open_err = esp_http_client_open(c, 0);
        if (open_err != ESP_OK) {
            snprintf(err, err_size, "nicht erreichbar");
            char msg[160];
            snprintf(msg, sizeof msg, "Abruf %.*s: %s, intern frei %u (größter Block %u)", (int)strcspn(url, "?") < 60 ? (int)strcspn(url, "?") : 60, url, esp_err_to_name(open_err),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
            proto_send_log("warn", msg);
            break;
        }
        if (esp_http_client_fetch_headers(c) < 0) {
            snprintf(err, err_size, "keine Antwort");
            char what[48];
            snprintf(what, sizeof what, "keine Header, errno %d", esp_http_client_get_errno(c));
            fetch_log(url, what);
            break;
        }
        status = esp_http_client_get_status_code(c);
        if (status < 300 || status >= 400 || status == 304) {
            break;
        }
        if (hop == 5 || esp_http_client_set_redirection(c) != ESP_OK) {
            snprintf(err, err_size, "zu viele Weiterleitungen");
            status = 0;
            break;
        }
        esp_http_client_flush_response(c, NULL);
        esp_http_client_close(c);
    }
    if (status && status != 200) {
        snprintf(err, err_size, "HTTP %d", status);
    } else if (status == 200) {
        // As large as the server says, or growing in steps: reserving the maximum (3 MB for
        // pictures) up front fails while a GIF already fills the PSRAM.
        int64_t announced = esp_http_client_get_content_length(c);
        size_t cap = announced > 0 && (size_t)announced <= max ? (size_t)announced : (max < 65536 ? max : 65536);
        body = psram_malloc(cap + 1);
        size_t len = 0;
        int n = 1;
        while (body && len < max && n > 0) {
            if (len == cap) {
                size_t grown = cap * 2 < max ? cap * 2 : max;
                char *more = heap_caps_realloc(body, grown + 1, MALLOC_CAP_SPIRAM);
                if (!more) {
                    free(body);
                    body = NULL;
                    break;
                }
                body = more;
                cap = grown;
            }
            n = esp_http_client_read(c, body + len, (int)(cap - len));
            len += n > 0 ? (size_t)n : 0;
        }
        if (!body) {
            snprintf(err, err_size, "kein Speicher");
            esp_http_client_close(c);
            esp_http_client_cleanup(c);
            return NULL;
        }
        body[len] = '\0';
        *out_len = len;
        if (len >= max && !cut_ok) {
            snprintf(err, err_size, max == MAX_IMAGE ? "Bild zu groß" : "Antwort zu groß");
            free(body);
            body = NULL;
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return body;
}

// An image widget whose picture differs from the rendered src: load and decode it.
static bool image_job(void)
{
    static char url[512];
    char id[16] = "";
    if (net_state() != NET_ONLINE) {
        return false;  // pushed data (Spotify over USB) can come before the Wi-Fi is up
    }
    int64_t now = model_uptime_ms();
    ui_lock();
    for (int i = 0; i < s_count; i++) {
        widget_t *w = &W[i];
        bool retry = w->img_error[0] && !w->img && now >= w->img_retry_ms;
        if (!w->off && w->type == VIEW_IMAGE && w->img_want[0] && (strcmp(w->img_want, w->img_have) != 0 || retry)) {
            snprintf(id, sizeof id, "%s", w->id);
            snprintf(url, sizeof url, "%s", w->img_want);
            memcpy(w->img_have, w->img_want, sizeof w->img_have);  // tried; new data retries
            break;
        }
    }
    ui_unlock();
    if (!id[0]) {
        return false;
    }
    char err[40] = "";
    size_t len = 0;
    void *pic = NULL;
    image_kind_t kind = IMAGE_NONE;
    if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) {
        snprintf(err, sizeof err, "Bildadresse ungültig");
    } else {
        uint8_t *file = (uint8_t *)fetch(url, NULL, MAX_IMAGE, false, &len, err, sizeof err);
        kind = file ? image_kind(file, len) : IMAGE_NONE;
        if (file && kind == IMAGE_JPEG) {
            pic = image_jpeg_cover(file, len, WIDGET_IMAGE_SIDE, err, sizeof err);
            len = (size_t)WIDGET_IMAGE_SIDE * WIDGET_IMAGE_SIDE * 2;
            free(file);
        } else if (file && kind == IMAGE_GIF) {
            void *fit = heap_caps_realloc(file, len, MALLOC_CAP_SPIRAM);  // drop the unused rest
            pic = fit ? fit : file;  // lv_gif reads it while it plays
        } else if (file) {
            snprintf(err, sizeof err, "nur JPEG und GIF");
            free(file);
        }
    }
    ui_lock();
    int i = find(id);
    if (i >= 0 && pic && strcmp(W[i].img_have, url) == 0) {
        widget_t *w = &W[i];
        static uint32_t seq;
        free_image(w);
        w->img = pic;
        w->img_kind = kind;
        w->img_len = len;
        w->img_seq = ++seq;
        w->img_error[0] = '\0';
        pic = NULL;
    } else if (i >= 0) {
        snprintf(W[i].img_error, sizeof W[i].img_error, "%s", err[0] ? err : "Bild fehlt");
        W[i].img_retry_ms = model_uptime_ms() + 20000;
        if (W[i].img) {  // never keep showing the previous picture (the last song's cover)
            ui_media_release();
            free_image(&W[i]);
        }
        char msg[96];
        snprintf(msg, sizeof msg, "%s: Bild: %s", id, W[i].img_error);
        proto_send_log("warn", msg);
    }
    if (i >= 0) {
        ui_widget_changed(id);
    }
    ui_unlock();
    free(pic);  // widget changed meanwhile
    return true;
}

static void fetch_task(void *arg)
{
    static request_t req;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (net_state() != NET_ONLINE) {
            continue;
        }
        if (image_job()) {
            continue;
        }
        ui_lock();
        bool due = next_due(&req);
        ui_unlock();
        if (!due) {
            continue;
        }
        char err[40] = "";
        size_t len = 0;
        char *body = fetch(req.url, &req, MAX_RESPONSE, req.rss, &len, err, sizeof err);
        cJSON *data = !body ? NULL : req.rss ? feed_parse(body, len) : cJSON_Parse(body);
        if (body && !data) {
            snprintf(err, sizeof err, "Antwort ist kein JSON");
            char what[96];
            snprintf(what, sizeof what, "kein JSON (%u Byte): %.48s", (unsigned)len, body);
            fetch_log(req.url, what);
        }
        free(body);
        ui_lock();
        int i = find(req.id);
        if (i >= 0) {
            widget_t *w = &W[i];
            if (data) {
                cJSON_Delete(w->data);
                w->data = data;
                data = NULL;
                w->fetched = model_now() ? model_now() : 1;
                w->error[0] = '\0';
                if (w->type == VIEW_IMAGE && strcmp(w->img_want, w->img_have) == 0 && !w->img) {
                    w->img_have[0] = '\0';  // the last picture failed: try again with the new data
                }
                after_data(w);
            } else {
                snprintf(w->error, sizeof w->error, "%s", err);
                w->next_ms = model_uptime_ms() + (w->every_s < 120 ? w->every_s : 120) * 1000LL;
                ESP_LOGW(TAG, "%s: %s", w->id, err);
            }
            ui_widget_changed(w->id);
        }
        ui_unlock();
        cJSON_Delete(data);  // widget removed meanwhile
    }
}

// ---- init ---------------------------------------------------------------------------

esp_err_t widget_init(void)
{
    W = heap_caps_calloc(MAX_WIDGETS, sizeof(widget_t), MALLOC_CAP_SPIRAM);
    if (!W) {
        return ESP_ERR_NO_MEM;
    }
    cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = psram_malloc, .free_fn = free});
    esp_err_t err = nvs_flash_init_partition(PARTITION);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase_partition(PARTITION);
        err = nvs_flash_init_partition(PARTITION);
    }
    if (err == ESP_OK) {
        err = nvs_open_from_partition(PARTITION, NS, NVS_READWRITE, &s_nvs);
    }
    s_nvs_ok = err == ESP_OK;
    if (!s_nvs_ok) {
        ESP_LOGE(TAG, "no widget storage: %s", esp_err_to_name(err));
    } else {
        char order[MAX_WIDGETS * 17] = "";
        size_t len = sizeof order;
        nvs_get_str(s_nvs, ORDER_KEY, order, &len);
        ui_lock();
        for (char *id = strtok(order, ","); id && s_count < MAX_WIDGETS; id = strtok(NULL, ",")) {
            size_t size = 0;
            if (nvs_get_str(s_nvs, id, NULL, &size) != ESP_OK) {
                continue;
            }
            char *text = psram_malloc(size);
            cJSON *spec = text && nvs_get_str(s_nvs, id, text, &size) == ESP_OK ? cJSON_Parse(text) : NULL;
            free(text);
            char why[64];
            if (spec && check(spec, why, sizeof why)) {
                load_into(&W[s_count++], spec);
            } else {
                cJSON_Delete(spec);
                ESP_LOGW(TAG, "skipping stored widget %s", id);
            }
        }
        ui_unlock();
        ESP_LOGI(TAG, "%d widgets", s_count);
    }
    xTaskCreatePinnedToCore(fetch_task, "widgets", 8192, NULL, 3, NULL, 0);
    return err;
}
