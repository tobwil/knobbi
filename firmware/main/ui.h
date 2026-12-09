// Round Pebble-style UI: watchface, Claude sessions, timeline, deck, volume, connection.
#pragma once

#include <stdbool.h>

void ui_init(void);

// Something in the model changed; the screen is rebuilt on the next UI tick.
void ui_changed(void);

// A note or approval card was just put into M.overlay.
void ui_overlay_opened(void);

// The Mac's output volume (from knobd), shown on the volume page. Call with the UI lock held.
void ui_set_volume(int level, bool muted);

// Drops the picture shown by an image widget page (its memory is about to be freed). UI lock held.
void ui_media_release(void);
