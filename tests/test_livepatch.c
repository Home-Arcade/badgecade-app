// cc -Wall -Werror -o T tests/test_livepatch.c && ./T ssl.code act.code nim.code OTHERS
// (the three modules' plain .code, and a folder with other programs' own patch files, which aren't in this project:
// nimbus-ssl.ips, nimbus-act.ips, roseverse-act.ips)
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
    memcpy(code, plain, size);  // stopped halfway: finishes the rest
    memcpy(code + r[0].at, r[0].after, r[0].size);
    assert(live_check(code, size, r, n, NULL) == (n == 1 ? LIVE_ON : LIVE_OFF));
    assert(live_check(plain, r[0].at + 1, r, n, NULL) == LIVE_UNKNOWN);  // a shorter module
    printf("PASS %s: %zu records, %zu of %zu bytes change\n", path, n, changed, allowed);
}
static void check_over(const char *path, const char *folder, const char *name, const struct live_record *r, size_t n) {
    static uint8_t code[0x100000], ours[0x100000], ips[4096];
    char ips_path[512]; snprintf(ips_path, sizeof ips_path, "%s/%s", folder, name);
    FILE *f = fopen(path, "rb"); assert(f);
    size_t size = fread(code, 1, sizeof code, f); fclose(f);
    memcpy(ours, code, size); live_write(ours, r, n);
    f = fopen(ips_path, "rb"); assert(f);
    size_t length = fread(ips, 1, sizeof ips, f); fclose(f);
    static bool theirs[0x100000]; memset(theirs, 0, sizeof theirs);
    for (size_t i = 5; i + 5 < length && memcmp(ips + i, "EOF", 3);) {
        size_t at = ips[i] << 16 | ips[i + 1] << 8 | ips[i + 2], k = ips[i + 3] << 8 | ips[i + 4];
        assert(k && at + k <= size);
        memcpy(code + at, ips + i + 5, k); memset(theirs + at, 1, k); i += 5 + k;
    }
    assert(live_check(code, size, r, n, NULL) == LIVE_OFF);
    for (size_t k = 0; k < n; k++) if (r[k].other[0] && live_print(code + r[k].at, r[k].size) == r[k].other[0]) {
        size_t stop = n;  // one bit of it different: hands off
        code[r[k].at + 3] ^= 1; assert(live_check(code, size, r, n, &stop) == LIVE_UNKNOWN && stop == k); code[r[k].at + 3] ^= 1;
    }
    live_write(code, r, n);
    assert(live_check(code, size, r, n, NULL) == LIVE_ON);
    size_t left = 0;
    for (size_t i = 0; i < size; i++) if (code[i] != ours[i]) { assert(theirs[i] && i >= 0x25A50 && i < 0x25A60); left++; }
    printf("PASS over %s: %zu unused bytes of it left\n", name, left);
}
int main(int c, char **v) {
    assert(c == 5);
    check(v[3], nim_records, N(nim_records));
    check(v[1], ssl_records, N(ssl_records)); check(v[2], act_records, N(act_records));
    check_over(v[1], v[4], "nimbus-ssl.ips", ssl_records, N(ssl_records));
    check_over(v[2], v[4], "nimbus-act.ips", act_records, N(act_records));
    check_over(v[2], v[4], "roseverse-act.ips", act_records, N(act_records));
}
