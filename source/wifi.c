// Wi-Fi slot layout (3dbrew, Config Savegame, blocks 0x00080000-2, 0xC00 bytes each):
//   0x002 CRC-16 of 0x004..0x413   0x004 first network (0x88): 0x00 set, 0x04 SSID, 0x24 SSID length
//   0x368 proxy on  0x369 basic auth on  0x36A port  0x36C host[0x30]  0x3D0 user[0x20]  0x3F0 password[0x20]
// The CRC variant isn't documented, so it's learned from a slot the system wrote itself:
// a slot is only ever written when its stored CRC matches one we can reproduce.
#include "wifi.h"
#include "net.h"
#include "log.h"
#include <3ds.h>
#include <stdio.h>
#include <string.h>

#define SLOT_SIZE 0xC00
#define BLOCK(slot) (0x00080000u + (slot))
#define CRC_FROM 0x004
#define CRC_LEN 0x410

static char error_text[96];
const char *wifi_error(void) { return error_text; }

typedef struct { u16 poly; u16 init; bool reflected; u16 xorout; bool big_endian; } CrcKind;
static const CrcKind KINDS[] = {
    {0xA001, 0x0000, true, 0x0000, false},  // CRC-16/ARC
    {0xA001, 0xFFFF, true, 0x0000, false},  // CRC-16/MODBUS
    {0x8408, 0xFFFF, true, 0xFFFF, false},  // CRC-16/X-25
    {0x1021, 0xFFFF, false, 0x0000, false}, // CRC-16/CCITT-FALSE
    {0x1021, 0x0000, false, 0x0000, false}, // CRC-16/XMODEM
    {0xA001, 0x0000, true, 0x0000, true},
    {0xA001, 0xFFFF, true, 0x0000, true},
    {0x1021, 0xFFFF, false, 0x0000, true},
    {0x1021, 0x0000, false, 0x0000, true},
};
static int learned = -1;

static u16 crc16(const CrcKind *k, const u8 *data, size_t len) {
    u16 crc = k->init;
    for (size_t i = 0; i < len; i++) {
        if (k->reflected) {
            crc ^= data[i];
            for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ k->poly : crc >> 1;
        } else {
            crc ^= (u16)data[i] << 8;
            for (int b = 0; b < 8; b++) crc = (crc & 0x8000) ? (crc << 1) ^ k->poly : crc << 1;
        }
    }
    return crc ^ k->xorout;
}

static u16 stored(const CrcKind *k, const u8 *slot) {
    return k->big_endian ? (slot[2] << 8) | slot[3] : slot[2] | (slot[3] << 8);
}

static void store(const CrcKind *k, u8 *slot, u16 crc) {
    if (k->big_endian) { slot[2] = crc >> 8; slot[3] = crc & 0xFF; }
    else { slot[2] = crc & 0xFF; slot[3] = crc >> 8; }
}

static bool read_block(int slot, u8 *buf) {
    Result r = CFG_GetConfigInfoBlk8(SLOT_SIZE, BLOCK(slot), buf);
    if (R_FAILED(r)) {
        log_result("CFG_GetConfigInfoBlk8", (u32)r);
        snprintf(error_text, sizeof error_text, "can't read Wi-Fi connection %d (%08lX)", slot + 1, r);
        return false;
    }
    return true;
}

// which CRC this console's slots use: the one that matches a slot as the system saved it
static bool learn(void) {
    if (learned >= 0) return true;
    static u8 buf[SLOT_SIZE];
    for (int slot = 0; slot < 3; slot++) {
        if (!read_block(slot, buf) || !buf[0x004]) continue;  // only a slot with a saved network
        for (size_t k = 0; k < sizeof KINDS / sizeof *KINDS; k++)
            if (crc16(&KINDS[k], buf + CRC_FROM, CRC_LEN) == stored(&KINDS[k], buf)) {
                learned = (int)k;
                log_line("wifi: checksum kind %d learned from connection %d", learned, slot + 1);
                return true;
            }
    }
    snprintf(error_text, sizeof error_text, "couldn't check the Wi-Fi settings' checksum");
    return false;
}

bool wifi_read(int slot, WifiSlot *out) {
    static u8 buf[SLOT_SIZE];
    memset(out, 0, sizeof *out);
    if (!read_block(slot, buf)) return false;
    out->set = buf[0x004] != 0;
    int len = buf[0x004 + 0x24];
    if (len > 32) len = 32;
    memcpy(out->ssid, buf + 0x004 + 0x04, len);
    out->ssid[len] = 0;
    out->proxy_on = buf[0x368];
    out->auth_on = buf[0x369];
    out->proxy_port = buf[0x36A] | (buf[0x36B] << 8);
    memcpy(out->proxy_host, buf + 0x36C, 0x30);
    out->proxy_host[48] = 0;
    memcpy(out->proxy_user, buf + 0x3D0, 0x20);
    out->proxy_user[32] = 0;
    memcpy(out->proxy_pass, buf + 0x3F0, 0x20);
    out->proxy_pass[32] = 0;
    return true;
}

bool wifi_backup(const char *folder) {
    static u8 buf[SLOT_SIZE];
    for (int slot = 0; slot < 3; slot++) {
        char path[128];
        snprintf(path, sizeof path, "%s/wifi-slot-%d.bin", folder, slot + 1);
        FILE *exists = fopen(path, "rb");
        if (exists) { fclose(exists); continue; }
        if (!read_block(slot, buf)) return false;
        FILE *f = fopen(path, "wb");
        if (!f || fwrite(buf, 1, SLOT_SIZE, f) != SLOT_SIZE) {
            if (f) fclose(f);
            snprintf(error_text, sizeof error_text, "can't save a backup on the SD card");
            return false;
        }
        fclose(f);
    }
    return true;
}

static bool change(int slot, void (*edit)(u8 *buf, const void *arg), const void *arg) {
    static u8 buf[SLOT_SIZE];
    if (!learn() || !read_block(slot, buf)) return false;
    const CrcKind *k = &KINDS[learned];
    if (crc16(k, buf + CRC_FROM, CRC_LEN) != stored(k, buf)) {
        snprintf(error_text, sizeof error_text, "Wi-Fi connection %d looks damaged, not touched", slot + 1);
        return false;
    }
    edit(buf, arg);
    store(k, buf, crc16(k, buf + CRC_FROM, CRC_LEN));
    int bits = 0;
    for (int i = 0x004 + 0x28; i < 0x004 + 0x28 + 0x60; i++) bits += buf[i] != 0;
    log_line("wifi: writing connection %d (network set %d, key bytes present %d, proxy flags %d/%d)", slot + 1, buf[0x004], bits, buf[0x368], buf[0x369]);
    Result r = CFG_SetConfigInfoBlk8(SLOT_SIZE, BLOCK(slot), buf);
    log_line("wifi: write result %08lX", r);
    if (R_FAILED(r)) log_result("CFG_SetConfigInfoBlk8", (u32)r);
    if (R_SUCCEEDED(r)) r = CFG_UpdateConfigSavegame();
    log_line("wifi: save result %08lX", r);
    if (R_FAILED(r)) log_result("CFG_UpdateConfigSavegame", (u32)r);
    if (R_FAILED(r)) {
        snprintf(error_text, sizeof error_text, "can't save Wi-Fi connection %d (%08lX)", slot + 1, r);
        return false;
    }
    return true;
}

struct login { const char *host; int port; const char *user, *password; };

static void put_text(u8 *at, size_t size, const char *s) {
    memset(at, 0, size);
    strncpy((char *)at, s ? s : "", size - 1);
}

static void edit_set(u8 *buf, const void *arg) {
    const struct login *l = arg;
    buf[0x368] = 1;
    buf[0x369] = 1;
    buf[0x36A] = l->port & 0xFF;
    buf[0x36B] = l->port >> 8;
    put_text(buf + 0x36C, 0x30, l->host);
    put_text(buf + 0x3D0, 0x20, l->user);
    put_text(buf + 0x3F0, 0x20, l->password);
}

bool wifi_set_proxy(int slot, const char *host, int port, const char *user, const char *password) {
    struct login l = {host, port, user, password};
    return change(slot, edit_set, &l);
}

// A new login or password only: the proxy stays on or off as it was. On a 3DS that is on BadgeCade without the proxy,
// a password change used to switch the proxy back on, and the next start turned it off again (one player:
// "it consistently turns off proxy settings").
static void edit_login(u8 *buf, const void *arg) {
    u8 enabled = buf[0x368];
    edit_set(buf, arg);
    buf[0x368] = enabled;
}

bool wifi_set_proxy_login(int slot, const char *host, int port, const char *user, const char *password) {
    struct login l = {host, port, user, password};
    return change(slot, edit_login, &l);
}

static void edit_enable(u8 *buf, const void *arg) { buf[0x368] = *(const bool *)arg ? 1 : 0; }

bool wifi_proxy_enable(int slot, bool on) { return change(slot, edit_enable, &on); }

static void edit_clear(u8 *buf, const void *arg) {
    buf[0x368] = 0;
    buf[0x369] = 0;
    buf[0x36A] = 1;
    buf[0x36B] = 0;
    put_text(buf + 0x36C, 0x30, "");
    put_text(buf + 0x3D0, 0x20, "");
    put_text(buf + 0x3F0, 0x20, "");
}

bool wifi_clear_proxy(int slot) {
    static u8 buf[SLOT_SIZE];
    if (!change(slot, edit_clear, NULL)) return false;

    // Don't let the helper remove itself until the cleared settings are really
    // visible from CFG again. A successful write call alone is not enough to
    // tell the user that the console saved the change.
    if (!read_block(slot, buf)) return false;
    bool fields_empty = true;
    for (int i = 0x36C; i < 0x3C0; i++) fields_empty &= buf[i] == 0;
    for (int i = 0x3D0; i < 0x410; i++) fields_empty &= buf[i] == 0;
    if (buf[0x368] || buf[0x369] || buf[0x36A] != 1 || buf[0x36B] || !fields_empty) {
        snprintf(error_text, sizeof error_text,
                 "Wi-Fi connection %d still has proxy settings", slot + 1);
        return false;
    }
    return true;
}

static bool connected_ssid(char *ssid, size_t size) {
    u32 len = 0;
    char now[0x21] = "";
    if (R_FAILED(acInit())) return false;
    bool ok = R_SUCCEEDED(ACU_GetSSIDLength(&len)) && len > 0 && len <= 0x20 && R_SUCCEEDED(ACU_GetSSID(now));
    acExit();
    if (!ok) return false;
    now[len] = 0;
    snprintf(ssid, size, "%s", now);
    return true;
}

// the connection in use, when its DNS was typed in by hand; -1: automatic, or not known which one is in use
int wifi_typed_dns(u8 dns[8]) {
    static u8 buf[SLOT_SIZE];
    char ssid[0x21];
    WifiSlot w;
    if (!connected_ssid(ssid, sizeof ssid)) return -1;
    for (int slot = 0; slot < 3; slot++) {
        if (!wifi_read(slot, &w) || !w.set || strcmp(w.ssid, ssid)) continue;
        if (!read_block(slot, buf) || buf[0x341] != 0) return -1;  // (the first match is the one the 3DS joins)
        memcpy(dns, buf + 0x350, 8);
        return slot;
    }
    return -1;
}

static void edit_dns(u8 *buf, const void *arg) { memcpy(buf + 0x350, arg, 8); }

// only the two servers change, and only if they are still the ones that were tested
bool wifi_set_dns(int slot, const u8 tested[8], const u8 dns[8]) {
    static u8 buf[SLOT_SIZE];
    if (slot < 0 || slot > 2 || !read_block(slot, buf)) return false;
    if (buf[0x341] != 0 || memcmp(buf + 0x350, tested, 8)) {
        snprintf(error_text, sizeof error_text, "Wi-Fi connection %d was changed meanwhile", slot + 1);
        return false;
    }
    return change(slot, edit_dns, dns) && read_block(slot, buf) && buf[0x341] == 0 && !memcmp(buf + 0x350, dns, 8);
}

// the 3DS reads its Wi-Fi settings when it connects: offline and on again, as the mode switcher does it, no restart
void wifi_reconnect(void) {
    Result r = ndmuInit();
    if (R_FAILED(r)) { log_result("ndmuInit", (u32)r); return; }
    r = NDMU_EnterExclusiveState(NDM_EXCLUSIVE_STATE_LOCAL_COMMUNICATIONS);
    if (R_SUCCEEDED(r)) {
        u64 from = osGetTime();
        u32 status = 0;
        bool ac = R_SUCCEEDED(acInit());
        while (ac && osGetTime() - from < 3000 && R_SUCCEEDED(ACU_GetStatus(&status)) && status == 3) svcSleepThread(50000000LL);
        if (ac) acExit();
        Result left = NDMU_LeaveExclusiveState();
        log_line("wifi: reconnecting (status %lu after %llu ms, %08lX)", status, (unsigned long long)(osGetTime() - from), left);
    } else {
        log_result("NDMU_EnterExclusiveState", (u32)r);
    }
    ndmuExit();
}
