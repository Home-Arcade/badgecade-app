"""The SD card copy of homebrew badges (nnid.c homebrew_keep): read in big pieces, byte for byte the layout the merge reads."""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

APP = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "badge_merge.h"
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int Handle;
#define HB_DAT "homebrew.dat"
static u8 *data; static int reads, stop_after = -1; static double last;
static int ext_io(Handle f, int write, u64 at, void *buf, u32 n) {
    (void)f; assert(!write);
    if (at + n > BM_DATA_SIZE) return 0;
    reads++; memcpy(buf, data + at, n); return 1;
}
static bool ui_work_closed(void) { return stop_after >= 0 && reads > stop_after; }
static void ui_progress(const char *w, double done, double total, double s) { (void)w; (void)s; assert(done >= last && done <= total); last = done; }
%s
static void put(u8 *m, int r, u32 set, u16 slot) {
    u8 *p = m + 0x3E8 + r * 0x28;
    memset(p, 0, 0x28);
    u32 id = r + 1; u16 q = 0xFFFF;
    memcpy(p + 0x04, &id, 4); memcpy(p + 0x08, &set, 4); memcpy(p + 0x0C, &slot, 2); memcpy(p + 0x12, &q, 2);
}
static void check(const u8 *m, int n) {
    FILE *f = fopen(HB_DAT, "rb"); assert(f);
    static u8 got[BM_SET_DATA_SIZE + BM_BADGE_DATA_SIZE];
    for (int s = 0; s < BM_MAX_SETS; s++) {
        if (bm_homebrew_set_position(m, s) < 0) continue;
        u32 place; memcpy(&place, m + 0xA028 + s * 0x30 + 0x14, 4);
        assert(fread(got, 1, BM_SET_DATA_SIZE, f) == BM_SET_DATA_SIZE);
        assert(!memcmp(got, data + BM_SET_NAME_AT(place), BM_NAME_SIZE));
        assert(!memcmp(got + BM_NAME_SIZE, data + BM_SET_ICON_AT(place), BM_SET_ICON_SIZE));
    }
    int seen = 0;
    for (int r = 0; r < n; r++) {
        if (!bm_is_homebrew(m, r)) continue;
        u16 slot; memcpy(&slot, m + 0x3E8 + r * 0x28 + 0x0C, 2);
        assert(fread(got, 1, BM_BADGE_DATA_SIZE, f) == BM_BADGE_DATA_SIZE);
        assert(!memcmp(got, data + BM_NAME_AT(slot), BM_NAME_SIZE));
        assert(!memcmp(got + BM_NAME_SIZE, data + BM_BIG_AT(slot), BM_BIG_SIZE));
        assert(!memcmp(got + BM_NAME_SIZE + BM_BIG_SIZE, data + BM_SMALL_AT(slot), BM_SMALL_SIZE));
        seen++;
    }
    assert(fgetc(f) == EOF); fclose(f);
    printf("%%d badges, %%d reads\n", seen, reads);
}
int main(void) {
    static u8 m[BM_MNG_SIZE], block[0x10000];
    data = malloc(BM_DATA_SIZE);
    srand(7); for (u32 i = 0; i < BM_DATA_SIZE; i++) data[i] = (u8)rand();
    u32 n = 1000;
    memcpy(m + 0x08, &n, 4);
    for (int i = 0; i < 1000; i++) put(m, i, 1, (u16)i);
    { u8 *s = m + 0xA028; u32 one = 1, place = 0; memcpy(s + 0x10, &one, 4); memcpy(s + 0x14, &place, 4); u32 c = 1; memcpy(m + 0x04, &c, 4); }
    int homebrew = 0; for (int i = 0; i < 1000; i++) homebrew += bm_is_homebrew(m, i);
    assert(homebrew == 1000);
    reads = 0; last = 0; assert(homebrew_keep(0, m, block)); check(m, 1000); assert(reads < 110);
    // slots in any order, and some Badge Arcade badges in between
    for (int i = 0; i < 1000; i++) {
        put(m, i, 1, (u16)((i * 7) %% 1000));
        if (i %% 9 == 0) { u16 q = 1; memcpy(m + 0x3E8 + i * 0x28 + 0x12, &q, 2); }
    }
    for (int i = 400; i < 700; i++) put(m, i, 1, (u16)(1099 - i));
    for (int i = 700; i < 900; i++) put(m, i, 1, (u16)(i - 600));
    reads = 0; last = 0; assert(homebrew_keep(0, m, block)); check(m, 1000);
    // closing the app: no half copy, and the last good one stays
    FILE *f = fopen(HB_DAT, "rb"); fseek(f, 0, SEEK_END); long was = ftell(f); fclose(f);
    reads = 0; last = 0; stop_after = 20; assert(!homebrew_keep(0, m, block)); stop_after = -1;
    assert(reads < 30); assert(!fopen(HB_DAT ".tmp", "rb"));
    f = fopen(HB_DAT, "rb"); fseek(f, 0, SEEK_END); assert(ftell(f) == was); fclose(f);
    // a slot out of range is refused
    put(m, 999, 1, 1000); reads = 0; last = 0; assert(!homebrew_keep(0, m, block));
    return 0;
}
'''


class BadgeKeepTest(unittest.TestCase):
    def test_copy(self):
        source = (APP / "source" / "nnid.c").read_text()
        code = re.search(r"#define KEEP_BADGES.*?\n}\n", source, re.S).group(0)
        with tempfile.TemporaryDirectory() as folder:
            main = Path(folder) / "main.c"
            main.write_text(HARNESS % code)
            subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-g", "-I", str(APP / "source"),
                            str(main), str(APP / "source" / "badge_merge.c"), "-o", folder + "/t"], check=True)
            print(subprocess.run([folder + "/t"], cwd=folder, check=True, capture_output=True, text=True,
                                 env={"ASAN_OPTIONS": "detect_leaks=0"}).stdout)


if __name__ == "__main__":
    unittest.main()
