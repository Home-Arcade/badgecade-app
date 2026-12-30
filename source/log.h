#pragma once
#include <3ds.h>
// sdmc:/3ds/BadgeCade/log.txt: what the app did and what the 3DS answered (never passwords)
void log_line(const char *fmt, ...);
// Record a raw 3DS Result and its standard bit fields; never reinterpret it as a displayed game code.
void log_result(const char *source, u32 result);
void log_close(void);  // before reading the log file back or leaving the app
