#pragma once
#include <jansson.h>
#include <stdbool.h>

// Automatic error/crash reports (no buttons, nothing to tap): at start-up the app gathers the log's error lines
// since the last report, the last error code Badge Arcade showed (game patch), a log tail and Luma crash dumps it hasn't sent before. The background check posts them to
// /api/app/diagnostics/auto with this 3DS's app login; tools/error_reports.py groups them on the server.
//
// autoreport_prepare (main thread): the request body, or NULL when nothing is new / no app login yet.
// autoreport_commit (any thread): the server took it; remember what was sent so it never goes twice.
char *autoreport_prepare(json_t *state, const char *game);  // game: Badge Arcade's region, or NULL
void autoreport_commit(void);
