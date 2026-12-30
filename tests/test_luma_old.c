// Runs in an empty folder: "sdmc:" is a folder there
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>
#include "../source/luma_old.h"
void log_line(const char *f, ...) { (void)f; }
#define SYS "sdmc:/luma/sysmodules/"
#define ACT "0004013000003802"
#define SSL "0004013000002F02"
#define COPY(id) "sdmc:/luma/titles/" id "/code.ips"
#define A "PATCH\0\0\1\0\1AEOF"
#define B "PATCH\0\0\1\0\1BEOF"
#define T "PATCH\0\0\1\0\1TEOF"
#define N 14
static void put(const char *p, const char *d, size_t n) { FILE *f = fopen(p, "wb"); assert(f); fwrite(d, 1, n, f); fclose(f); }
static bool is(const char *p, const char *d) {
    char b[64]; FILE *f = fopen(p, "rb"); if (!f) return false;
    size_t n = fread(b, 1, sizeof b, f); fclose(f); return n == N && !memcmp(b, d, N);
}
static bool gone(const char *p) { struct stat s; return stat(p, &s) != 0; }
int main(void) {
    mkdir("sdmc:", 0777); mkdir("sdmc:/luma", 0777); mkdir("sdmc:/luma/sysmodules", 0777);
    json_t *st = json_object(); LumaOldResult r;
    put(SYS SSL ".ips", A, N); put(SYS ACT ".ips", A, N);
    r = luma_old_sync(st, 0); assert(!r.copied && gone(COPY(SSL)));    // version unknown
    r = luma_old_sync(st, 13); assert(!r.copied && gone(COPY(SSL)) && !json_object_size(st));
    r = luma_old_sync(st, 12); assert(r.copied == 2 && r.account_new && is(COPY(SSL), A) && is(COPY(ACT), A));
    r = luma_old_sync(st, 12); assert(!r.copied && !r.account_new);    // nothing new
    put(SYS ACT ".ips", B, N);                                          // our patch got updated: its old one ran already
    r = luma_old_sync(st, 11); assert(r.copied == 1 && !r.account_new && is(COPY(ACT), B));
    put(SYS SSL ".ips", "PATCH\0\0\1\0", 9);                            // cut short: Luma would not start with it
    r = luma_old_sync(st, 10); assert(!r.copied && !r.removed && is(COPY(SSL), A));
    remove(SYS SSL ".ips");
    r = luma_old_sync(st, 12); assert(r.removed == 1 && gone(COPY(SSL)) && is(COPY(ACT), B));
    r = luma_old_sync(st, 13); assert(r.removed == 1 && gone(COPY(ACT)) && !json_object_size(st));  // Luma updated
    // someone else's patch there: kept, and back afterwards
    put(COPY(ACT), T, N);
    r = luma_old_sync(st, 12); assert(r.account_new && is(COPY(ACT), B) && is(COPY(ACT) ".badgecade-original", T));
    r = luma_old_remove(st); assert(r.removed == 1 && is(COPY(ACT), T) && gone(COPY(ACT) ".badgecade-original"));
    // changed by someone after we put it on: theirs, stays
    r = luma_old_sync(st, 12); put(COPY(ACT), A, N);
    r = luma_old_remove(st); assert(!r.removed && is(COPY(ACT), A) && !json_object_size(st));
    // the same file was there already: not taken off
    put(SYS ACT ".ips", A, N); remove(COPY(ACT) ".badgecade-original");
    r = luma_old_sync(st, 12); assert(!r.copied); luma_old_remove(st); assert(is(COPY(ACT), A));
    assert(gone(COPY(ACT) ".part"));
    puts("PASS");
}
