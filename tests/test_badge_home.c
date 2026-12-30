// Host test: HOME Menu's emptied badge index is told apart from Badge Arcade's own files.
// Fixtures are byte-exact files from the emulator when present.
#include "../source/badge_home.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned char m[BADGE_HOME_MNG_SIZE];

static void put(size_t at, uint32_t v) { memcpy(m + at, &v, 4); }

static int fixture(const char *path, int want) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char buf[BADGE_HOME_MNG_SIZE + 1];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    assert(badge_home_was_reset(buf, n) == want);
    return 1;
}

int main(void) {
    memset(m, 0, sizeof m);
    put(0x18, 1480);  // HOME Menu's reset: counts 0, picture counter kept
    assert(badge_home_was_reset(m, sizeof m) == 1);
    put(0x18, 0);     // Badge Arcade's file with no badges
    assert(badge_home_was_reset(m, sizeof m) == 0);
    put(0x04, 9); put(0x08, 41); put(0x18, 57);  // a normal file
    assert(badge_home_was_reset(m, sizeof m) == 0);
    put(0x04, 0); put(0x08, 0); put(0x18, 1480);
    assert(badge_home_was_reset(m, sizeof m - 1) == 0);  // wrong size: not ours to judge
    assert(badge_home_was_reset(NULL, sizeof m) == 0);
    int real = fixture("/opt/badgecade/emu/third/mng.homereset", 1)
             + fixture("/opt/badgecade/emu/third/mng.orig", 0)
             + fixture("/opt/badgecade/emu/third/mng.test41", 0);
    printf("badge_home: PASS (%d emulator files)\n", real);
    return 0;
}
