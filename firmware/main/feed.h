// RSS / Atom → {"title", "items": [{"title", "link", "date", "summary"}]} for widgets with
// "source": {"format": "rss"}. Same rules as parseFeed() in widgets/engine.js. Pure C + cJSON.
#pragma once

#include <stddef.h>

#include "cJSON.h"

// text must be NUL-terminated; len is its length. Never returns NULL (empty feed on garbage).
cJSON *feed_parse(const char *text, size_t len);
