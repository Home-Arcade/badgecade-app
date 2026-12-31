#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <3ds/types.h>

#define SITE "https://badgecade.com"
#define ACCOUNTS "https://accounts.badgecade.com"
#define PROXY_HOST "proxy.badgecade.com"   // the defaults; badgecade.com/app/setup.json can say another
#define PROXY_PORT 8080

bool net_init(void);
void net_exit(void);
// whole body in memory (free() it); NULL on failure. status may be NULL
char *net_get(const char *url, size_t *size, long *status);
// to a file on the SD card, with a progress bar
bool net_download(const char *url, const char *path, const char *what);
// POST a JSON body, answer in memory (free() it)
char *net_post_json(const char *url, const char *json, long *status);
// the 3DS connection test through the BadgeCade proxy with this login: 200 = all good
// the connection test through a BadgeCade proxy with this login: 200 = all good, 407 = login refused, <=0 = no answer
long net_proxy_test(const char *host, int port, const char *username, const char *password, long connect_seconds);
const char *net_error(void);  // (this thread's last error)
// the start-up check's own thread: net_background(true) at its start, (false) at its end (frees its connection)
void net_background(bool on);
void net_stop_background(bool stop);  // true: the background thread's transfers end now (the app is closing)
bool net_stopping(void);              // (in the background thread) told to stop
bool net_stop_requested(void);  // the app is closing (any thread)
bool net_post_json_alone(const char *url, const char *json);  // own connection, for a background thread
bool net_own_dns_failed(void);
bool net_dns_better(const u8 typed[8], u8 better[8]);  // the typed DNS can't find BadgeCade: servers that can
