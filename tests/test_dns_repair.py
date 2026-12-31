"""..."""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

APP = Path(__file__).resolve().parents[1]

STUBS = r"""
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t Result;
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)
#define NDM_EXCLUSIVE_STATE_LOCAL_COMMUNICATIONS 2
static u8 flash[3][0xC00]; static int writes, entered, left_, refuse; static const char *joined = "home"; static u64 clock_;
static Result CFG_GetConfigInfoBlk8(u32 n, u32 id, void *b) { memcpy(b, flash[id - 0x80000], n); return 0; }
static Result CFG_SetConfigInfoBlk8(u32 n, u32 id, const void *b) { if (refuse) return -1; memcpy(flash[id - 0x80000], b, n); writes++; return 0; }
static Result CFG_UpdateConfigSavegame(void) { return 0; }
static Result acInit(void) { return 0; }
static void acExit(void) {}
static Result ACU_GetSSIDLength(u32 *n) { if (!joined) return -1; *n = strlen(joined); return 0; }
static Result ACU_GetSSID(char *s) { memcpy(s, joined, strlen(joined)); return 0; }
static Result ACU_GetStatus(u32 *s) { *s = entered && clock_ > 500 ? 1 : 3; return 0; }
static Result ndmuInit(void) { return 0; }
static void ndmuExit(void) {}
static Result NDMU_EnterExclusiveState(int s) { assert(s == 2); if (refuse) return -1; entered++; return 0; }
static Result NDMU_LeaveExclusiveState(void) { left_++; return 0; }
static u64 osGetTime(void) { return clock_ += 100; }
static void svcSleepThread(long long n) { (void)n; }
static void log_line(const char *f, ...) { (void)f; }
static void log_result(const char *f, u32 r) { (void)f; (void)r; }
"""

WIFI = r"""
static void save(int slot, const char *ssid, int automatic, const char *dns) {  // as System Settings would
    u8 *b = flash[slot]; memset(b, 0, 0xC00);
    b[4] = 1; strcpy((char *)b + 8, ssid); b[4 + 0x24] = strlen(ssid); b[0x2C] = 0x55;
    b[0x340] = 1; b[0x341] = automatic; memcpy(b + 0x350, dns, 8); b[0x36A] = 1; b[0x412] = 0x78; b[0x413] = 5;
    store(&KINDS[1], b, crc16(&KINDS[1], b + CRC_FROM, CRC_LEN));
}
int main(void) {
    const char *old = "\x58\xC6\x8C\x9A\0\0\0\0", *new_ = "\1\1\1\1\x08\x08\x08\x08";
    u8 dns[8], before[3][0xC00];
    save(0, "work", 0, old); save(1, "home", 0, old); save(2, "home", 1, "\0\0\0\0\0\0\0\0");
    memcpy(before, flash, sizeof flash);
    assert(wifi_typed_dns(dns) == 1 && !memcmp(dns, old, 8));
    assert(!wifi_set_dns(1, (const u8 *)new_, (const u8 *)new_) && !writes);   // not what was tested: hands off
    assert(wifi_set_dns(1, dns, (const u8 *)new_) && writes == 1);
    assert(!memcmp(flash[0], before[0], 0xC00) && !memcmp(flash[2], before[2], 0xC00));
    for (int i = 0; i < 0xC00; i++)                                           // only the servers and the checksum
        assert(flash[1][i] == before[1][i] || (i >= 0x350 && i < 0x358) || i == 2 || i == 3);
    assert(crc16(&KINDS[1], flash[1] + CRC_FROM, CRC_LEN) == stored(&KINDS[1], flash[1]));
    joined = "work"; assert(wifi_typed_dns(dns) == 0);
    refuse = 1; assert(!wifi_set_dns(0, dns, (const u8 *)new_)); refuse = 0;
    flash[0][0x40] ^= 1; assert(!wifi_set_dns(0, dns, (const u8 *)new_)); // damaged: not touched
    joined = "cafe"; assert(wifi_typed_dns(dns) == -1);
    joined = NULL; assert(wifi_typed_dns(dns) == -1);
    joined = "home"; save(1, "home", 1, old); assert(wifi_typed_dns(dns) == -1);  // automatic: the numbers don't count
    assert(!wifi_set_dns(1, (const u8 *)old, (const u8 *)new_));
    clock_ = 0; wifi_reconnect(); assert(entered == 1 && left_ == 1);
    refuse = 1; wifi_reconnect(); assert(entered == 1 && left_ == 1);
    return 0;
}
"""

CHOICE = r"""
static const char *up; static int asked;
static bool dns_ask(const char *server, const char *host, char *address, size_t size) {
    (void)address; (void)size; assert(!strcmp(host, "npdl.badgecade.com")); asked++;
    char s[20]; snprintf(s, sizeof s, " %%s ", server); return strstr(up, s) != NULL;
}
%s
int main(void) {
    const u8 typed[8] = {88, 198, 140, 154}; u8 b[8];
    up = " 1.1.1.1 8.8.8.8 "; up = " 1.1.1.1  8.8.8.8 ";
    assert(!net_dns_better(typed, b) && !asked);                              // the 3DS found us by itself
    own_dns_failed = true;
    assert(net_dns_better(typed, b) && !memcmp(b, "\1\1\1\1\x08\x08\x08\x08", 8));
    up = " 8.8.8.8 "; assert(net_dns_better(typed, b) && !memcmp(b, "\x08\x08\x08\x08\1\1\1\1", 8));
    up = " 88.198.140.154  1.1.1.1 "; assert(!net_dns_better(typed, b));      // it works again
    up = " "; assert(!net_dns_better(typed, b));                              // nothing works: the internet is down
    up = " 1.1.1.1 "; assert(net_dns_better((const u8[8]){0}, b));            // nothing typed at all
    assert(!net_dns_better((const u8[8]){1, 1, 1, 1, 8, 8, 8, 8}, b));
    return 0;
}
"""


def run(source: str) -> None:
    with tempfile.TemporaryDirectory() as folder:
        c = Path(folder) / "t.c"
        c.write_text(source)
        subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wno-unused-function", "-Wno-format", "-Wno-stringop-truncation", "-fsanitize=address,undefined",
                        "-o", folder + "/t", str(c)], check=True)
        subprocess.run([folder + "/t"], check=True, timeout=30)


class DnsRepair(unittest.TestCase):
    def test_wifi_settings(self):
        code = "".join(line for line in open(APP / "source/wifi.c") if not line.startswith("#include"))
        head = "".join(line for line in open(APP / "source/wifi.h") if not line.startswith(("#include", "#pragma")))
        run(STUBS + head + code + WIFI)

    def test_when_and_what(self):
        net = (APP / "source/net.c").read_text()
        part = re.search(r"static volatile bool own_dns_failed;.*?(?=static bool resolve_around)", net, re.S)[0]
        run(STUBS + CHOICE % part)


if __name__ == "__main__":
    unittest.main()
