// RSS / Atom → {"title", "items": [{"title", "link", "date", "summary"}]} for widgets with
// "source": {"format": "rss"}. Same rules as parseFeed() in widgets/engine.js. Pure C + cJSON.
#pragma once

#include <stddef.h>

#include "cJSON.h"

// text must be NUL-terminated; len is its length. Never returns NULL (empty feed on garbage).
cJSON *feed_parse(const char *text, size_t len);

// HTML or feed text to plain text: CDATA and tags out, entities decoded, whitespace collapsed,
// at most max characters. malloc'd, NULL without memory.
char *feed_clean_text(const char *raw, size_t len, size_t max);
