// Template engine for Knobbi widgets (format 1); mirrors widgets/engine.js. See docs/widgets.md.
// Pure C + cJSON so it can be tested on the host (firmware/test).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

typedef struct {
    const cJSON *root;  // API response (may be NULL)
    const cJSON *item;  // current list row, or NULL
    const cJSON *cfg;   // object of setting values (strings), may be NULL
    int64_t now;        // epoch seconds
} tpl_ctx_t;

// Render a template (string) into out; returns the length written. Never overflows.
size_t tpl_render(const char *tpl, const tpl_ctx_t *ctx, char *out, size_t size);

// Render a JSON field that may be a template string or a number; missing gives "".
size_t tpl_render_json(const cJSON *field, const tpl_ctx_t *ctx, char *out, size_t size);

// Resolve a path ("a.b.0", "$.x", "cfg.k" is not handled here) against ctx; NULL if missing.
const cJSON *tpl_lookup_json(const char *path, const tpl_ctx_t *ctx);

// Strict number parse ("  12.5 " yes, "12abc" no).
bool tpl_parse_num(const char *s, double *out);

// Epoch seconds from ISO-8601 text only (no numbers).
bool tpl_parse_iso(const char *s, double *out);

// Epoch seconds from a number/numeric string (ms if > 1e11) or ISO-8601 text.
bool tpl_to_epoch(const char *s, double *out);
