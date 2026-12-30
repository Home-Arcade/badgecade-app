// Runs in an empty folder: "sdmc:" and "nand/rw" are folders there (host_nand/3ds.h)
#include <assert.h>
#include <stdarg.h>
#include <stdlib.h>
#include "../source/luma_nand.h"
#include "sys_ini.inc"  // sys.c's own set_key_value (test_luma_nand.py)
int no_space;
void log_line(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); }
void log_result(const char *w, u32 r) { (void)w; (void)r; }
#define ACT "/luma/sysmodules/0004013000003802.ips"
#define SSL "/luma/sysmodules/0004013000002F02.ips"
#define GAME "/luma/titles/0004000000153500/code.ips"
#define INI "enable_external_firm_and_modules = 0\nenable_game_patching = 0\nsplash_position = 1\n"
static void put(const char *p, const void *d, size_t n) {
    char c[300]; snprintf(c, sizeof c, "%s", p);
    for (char *s = c + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(c, 0777); *s = '/'; }
    FILE *f = fopen(p, "wb"); assert(f); fwrite(d, 1, n, f); fclose(f); }
#define PUT(p, d) put(p, d, strlen(d))
static bool is(const char *p, const char *d) {
    char b[600] = {0}; FILE *f = fopen(p, "rb"); if (!f) return false;
    size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); return n == strlen(d) && !memcmp(b, d, n); }
static bool gone(const char *p) { struct stat s; return stat(p, &s) != 0; }
int main(void) {
    json_error_t e;
    json_t *man = json_loads("{\"fixes\":[{\"install\":[{\"path\":\"" ACT "\"},{\"path\":\"" SSL "\"},{\"path\":\"" GAME "\"}]}]}", 0, &e);
    // a console as 3.1.15 left it: copies one folder too deep, Luma's settings untouched
    json_t *st = json_loads("{\"nand_luma\":{\"" ACT "\":true,\"" GAME "\":true}}", 0, &e); assert(man && st);
    PUT("nand/rw/rw" ACT, "old"); PUT("nand/rw/rw" GAME, "old"); PUT("nand/rw/luma/config.ini", INI);
    PUT("nand/rw/sys/SecureInfo_C", "x");
    PUT("nand/rw" GAME, "their own"); PUT("nand/rw" SSL, "ssl");
    PUT("sdmc:" ACT, "act"); PUT("sdmc:" SSL, "ssl"); PUT("sdmc:" GAME, "game");
    LumaNandResult r = luma_nand_sync(man, st, false, 13, 0);
    assert(gone("nand/rw/rw") && !json_object_get(st, "nand_luma") && is("nand/rw/sys/SecureInfo_C", "x"));
    assert(r.copied == 2 && !r.failed && r.account_new && r.needs_restart && r.settings_changed);
    assert(is("nand/rw" ACT, "act") && is("nand/rw" SSL, "ssl") && is("nand/rw" GAME, "game"));
    assert(is("nand/rw" GAME ".badgecade-kept", "their own") && gone("nand/rw" SSL ".badgecade-kept"));
    assert(is("nand/rw/luma/config.ini", "enable_external_firm_and_modules = 1\nenable_game_patching = 1\nsplash_position = 1\n"));
    assert(is("nand/rw/luma/config.ini.badgecade-backup", INI));
    r = luma_nand_sync(man, st, false, 13, 0); assert(!r.copied && !r.removed && !r.failed && !r.needs_restart && !r.account_new);
    PUT("sdmc:" ACT, "act2"); PUT("sdmc:" GAME, "game2");          // updates: ours, nothing more to keep
    r = luma_nand_sync(man, st, false, 13, 0); assert(r.copied == 2 && !r.account_new && is("nand/rw" GAME, "game2"));
    assert(is("nand/rw" GAME ".badgecade-kept", "their own") && gone("nand/rw" ACT ".badgecade-kept"));
    unlink("sdmc:" ACT); unlink("sdmc:" GAME);                     // uninstall: ours off, theirs back, settings stay
    r = luma_nand_sync(NULL, st, false, 0, 0); assert(r.removed == 2 && !r.failed && gone("nand/rw" ACT));
    assert(is("nand/rw" GAME, "their own") && gone("nand/rw" GAME ".badgecade-kept"));
    // no room to keep the player's file: it stays, ours doesn't go over it
    PUT("sdmc:" GAME, "game3"); no_space = 1;
    r = luma_nand_sync(man, st, false, 13, 0); assert(r.failed == 1 && is("nand/rw" GAME, "their own")); no_space = 0;
    // Luma 12: config.bin, both bits in one go
    unsigned char bin[12] = {'C','O','N','F',2,0,8,0, 0x40,0,0,0}, want[12]; memcpy(want, bin, 12); want[8] |= 1 << 3 | 1 << 2;
    put("nand/rw/luma/config.bin", bin, 12);
    r = luma_nand_sync(man, st, false, 12, 0x40); assert(r.settings_changed && !r.failed);
    unsigned char now[12]; FILE *f = fopen("nand/rw/luma/config.bin", "rb"); assert(f && fread(now, 1, 12, f) == 12); fclose(f);
    assert(!memcmp(now, want, 12));
    // settings of another Luma: left alone
    put("nand/rw/luma/config.bin", bin, 12); r = luma_nand_sync(man, st, false, 12, 0x99); assert(r.failed == 1);
    f = fopen("nand/rw/luma/config.bin", "rb"); assert(f && fread(now, 1, 12, f) == 12); fclose(f); assert(!memcmp(now, bin, 12));
    puts("PASS"); return 0;
}
