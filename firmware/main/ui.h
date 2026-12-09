// Round Pebble-style UI: watchface, Claude sessions, timeline, deck, volume, connection.
#pragma once

void ui_init(void);

// Something in the model changed; the screen is rebuilt on the next UI tick.
void ui_changed(void);

// A note or approval card was just put into M.overlay.
void ui_overlay_opened(void);

// Drops the picture shown by an image widget page (its memory is about to be freed). UI lock held.
void ui_media_release(void);
