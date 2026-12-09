// Round Pebble-style UI: watchface, Claude sessions, timeline, deck, volume, connection.
#pragma once

void ui_init(void);

// Something in the model changed; the screen is rebuilt on the next UI tick.
void ui_changed(void);

// A note or approval card was just put into M.overlay.
void ui_overlay_opened(void);
