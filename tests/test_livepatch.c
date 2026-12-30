// cc -Wall -Werror -o T tests/test_livepatch.c && ./T ssl.code act.code tests/data/roseverse-act.ips   (the two modules' plain .code)
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../source/livepatch_data.h"
#define N(x) (sizeof x / sizeof *x)
static void check(const char *path, const struct live_record *r, size_t n) {
    static uint8_t code[0x100000], plain[0x100000];
    FILE *f = fopen(path, "rb"); assert(f);
    size_t size = fread(plain, 1, sizeof plain, f); fclose(f);
    memcpy(code, plain, size);
    assert(live_check(code, size, r, n, NULL) == LIVE_OFF);
    size_t changed = 0, allowed = 0;
    live_write(code, r, n);
    assert(live_check(code, size, r, n, NULL) == LIVE_ON);
    for (size_t i = 0; i < size; i++) {  // nothing outside the records changed
        bool in = false;
        for (size_t k = 0; k < n; k++) in |= i >= r[k].at && i < r[k].at + r[k].size;
        allowed += in; changed += code[i] != plain[i];
        assert(in || code[i] == plain[i]);
    }
    for (size_t k = 0; k < n; k++) {  // one foreign byte anywhere: hands off
        memcpy(code, plain, size);
        code[r[k].at + r[k].size - 1] ^= 0x55;
        if (memcmp(code + r[k].at, r[k].after, r[k].size)) assert(live_check(code, size, r, n, NULL) == LIVE_UNKNOWN);
        for (size_t j = 0; j < n; j++) assert(j == k || r[j].at + r[j].size <= r[k].at || r[k].at + r[k].size <= r[j].at);
    }
    static uint8_t ours[0x100000];
    memcpy(ours, plain, size); live_write(ours, r, n);
    for (size_t k = 0; k < n; k++) for (size_t o = 0; o < N(r[k].other); o++) if (r[k].other[o]) {
        // another program's patch (Nimbus, Roseverse): ours goes in, with the same result
        memcpy(code, plain, size); memcpy(code + r[k].at, r[k].other[o], r[k].size);
        assert(live_check(code, size, r, n, NULL) == LIVE_OFF);
        live_write(code, r, n);
        assert(live_check(code, size, r, n, NULL) == LIVE_ON && !memcmp(code, ours, size));
        memcpy(code + r[k].at, r[k].other[o], r[k].size); code[r[k].at + 3] ^= 1;
        size_t stop = n;
        assert(live_check(code, size, r, n, &stop) == LIVE_UNKNOWN && stop == k);
        printf("PASS record %zu over another program's (%zu)\n", k, o);
    }
    memcpy(code, plain, size);  // stopped halfway: finishes the rest
    memcpy(code + r[0].at, r[0].after, r[0].size);
    assert(live_check(code, size, r, n, NULL) == (n == 1 ? LIVE_ON : LIVE_OFF));
    assert(live_check(plain, r[0].at + 1, r, n, NULL) == LIVE_UNKNOWN);  // a shorter module
    printf("PASS %s: %zu records, %zu of %zu bytes change\n", path, n, changed, allowed);
}
// Roseverse's real patch file on the real module: ours goes in and nothing jumps into Roseverse's code any more
static void check_roseverse(const char *path, const char *ips_path) {
    static uint8_t code[0x100000], ours[0x100000], ips[4096];
    FILE *f = fopen(path, "rb"); assert(f);
    size_t size = fread(code, 1, sizeof code, f); fclose(f);
    memcpy(ours, code, size); live_write(ours, act_records, N(act_records));
    f = fopen(ips_path, "rb"); assert(f);
    size_t length = fread(ips, 1, sizeof ips, f); fclose(f);
    static bool rose[0x100000];
    for (size_t i = 5; i + 5 < length && memcmp(ips + i, "EOF", 3);) {
        size_t at = ips[i] << 16 | ips[i + 1] << 8 | ips[i + 2], n = ips[i + 3] << 8 | ips[i + 4];
        assert(n && at + n <= size);
        memcpy(code + at, ips + i + 5, n); memset(rose + at, 1, n); i += 5 + n;
    }
    assert(live_check(code, size, act_records, N(act_records), NULL) == LIVE_OFF);
    live_write(code, act_records, N(act_records));
    assert(live_check(code, size, act_records, N(act_records), NULL) == LIVE_ON);
    size_t left = 0;
    for (size_t i = 0; i < size; i++) if (code[i] != ours[i]) { assert(rose[i] && i >= 0x25A50 && i < 0x25A60); left++; }
    printf("PASS over Roseverse's file: %zu unused bytes of it left\n", left);
}
int main(int c, char **v) { assert(c == 4); check_roseverse(v[2], v[3]); check(v[1], ssl_records, N(ssl_records)); check(v[2], act_records, N(act_records)); }
