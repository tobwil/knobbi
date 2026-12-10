// Knobbi line protocol (docs/protocol.md), board side.
#pragma once

#include <stdbool.h>

#include "cJSON.h"
#include "model.h"

#define FIRMWARE_VERSION "0.2.0"

// Apply one line from knobd. Call with ui_lock() held.
void proto_handle_line(const char *line);

void proto_send_hello(void);
void proto_send_decision(const char *ask_id, bool allow);
void proto_send_action(const action_t *action);
void proto_send_log(const char *level, const char *msg);
void proto_send_wifi_status(void);
void proto_send_shot_token(void);
bool proto_shot_token_ok(const char *token);

// Show a notification card (fields as in the "notify" message). Call with ui_lock() held.
void proto_show_notify(const cJSON *msg);
