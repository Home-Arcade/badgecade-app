#pragma once
#include <jansson.h>
#include <stdbool.h>

// Sends the latest redacted-by-server BadgeCade app log using the saved device token.
bool diagnostics_send_report(json_t *state);
