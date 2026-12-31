#pragma once
#include <stdbool.h>
#include <3ds/types.h>

// The three Wi-Fi connections in System Settings (config blocks 0x00080000-2).
typedef struct {
    bool set;          // a network is saved in this slot
    char ssid[33];
    bool proxy_on, auth_on;
    char proxy_host[49];
    int proxy_port;
    char proxy_user[33];
    char proxy_pass[33];  // the BadgeCade password typed into the proxy settings (for "My password")
} WifiSlot;

bool wifi_read(int slot, WifiSlot *out);
// back up all three slots to the SD card (once: an existing backup is kept)
bool wifi_backup(const char *folder);
// BadgeCade's proxy (and login) on this slot; false if the slot can't be written safely
bool wifi_set_proxy(int slot, const char *host, int port, const char *user, const char *password);
// the same, keeping the proxy on or off as it is (a new login or password only)
bool wifi_set_proxy_login(int slot, const char *host, int port, const char *user, const char *password);
// proxy on/off without touching the rest
bool wifi_proxy_enable(int slot, bool on);
// remove BadgeCade's proxy and login from the slot
bool wifi_clear_proxy(int slot);
const char *wifi_error(void);
int wifi_typed_dns(u8 dns[8]);  // the connection in use if its DNS was typed in by hand (first and second server), or -1
bool wifi_set_dns(int slot, const u8 tested[8], const u8 dns[8]);
void wifi_reconnect(void);
