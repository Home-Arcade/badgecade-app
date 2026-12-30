// Host test: Badge Arcade badges and Anemone3DS badges merged into one HOME Menu badge index.
// Files are built the way each writes them (Anemone3DS source/badges.c; Badge Arcade 1.3.1 files from
// the emulator). Optional argv[1]: a real Badge Arcade BadgeMngFile.dat, which must come back unchanged.
#include "../source/badge_merge.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t r32(const uint8_t *m, size_t at) { uint32_t v; memcpy(&v, m + at, 4); return v; }
static uint16_t r16(const uint8_t *m, size_t at) { uint16_t v; memcpy(&v, m + at, 2); return v; }
static void w32(uint8_t *m, size_t at, uint32_t v) { memcpy(m + at, &v, 4); }
static void w16(uint8_t *m, size_t at, uint16_t v) { memcpy(m + at, &v, 2); }
#define REC(i) (0x3E8 + (size_t)(i) * 0x28)
#define SET(i) (0xA028 + (size_t)(i) * 0x30)

static void empty_sets(uint8_t *m, int from) {
    for (int i = from; i < 100; i++) {
        uint8_t *p = m + SET(i);
        memset(p, 0, 0x30); memset(p, 0xFF, 8); p[0xC] = 0x10; p[0xD] = 0x27;
        memset(p + 0x10, 0xFF, 0xC); memset(p + 0x24, 0xFF, 4);
    }
}

// Badge Arcade: `nsets` sets of `per` badges, ids 25, 100, 105..., slots scattered, places 0, 1, 2...
static void official_file(uint8_t *m, int nsets, int per, uint32_t owner) {
    memset(m, 0, BM_MNG_SIZE);
    static const uint32_t ids[] = {1, 25, 100, 105, 106, 107, 110, 113, 120, 200};
    int n = 0;
    uint32_t sum = 0;
    for (int s = 0; s < nsets; s++) {
        uint8_t *p = m + SET(s);
        memset(p, 0xFF, 8); p[0xC] = 0x10; p[0xD] = 0x27;
        w32(m, SET(s) + 0x10, ids[s % 10] + (uint32_t)(s / 10) * 1000);
        w32(m, SET(s) + 0x14, (uint32_t)s);
        w32(m, SET(s) + 0x18, 0xFFFFFFFF);
        uint32_t tot = 0;
        for (int b = 0; b < per; b++, n++) {
            w32(m, REC(n), 3108619199u + (uint32_t)b);
            w32(m, REC(n) + 4, 10100 + (uint32_t)b);
            w32(m, REC(n) + 8, ids[s % 10] + (uint32_t)(s / 10) * 1000);
            w16(m, REC(n) + 0xC, (uint16_t)((n * 7 + 3) % (nsets * per)));  // a permutation, not record order
            w16(m, REC(n) + 0xE, 4352);
            w16(m, REC(n) + 0x12, (uint16_t)(1 + b % 3));
            memset(m + REC(n) + 0x18, 0xFF, 0x10);
            tot += 1 + b % 3;
        }
        w32(m, SET(s) + 0x1C, (uint32_t)per);
        w32(m, SET(s) + 0x20, tot);
        w32(m, SET(s) + 0x24, (uint32_t)(n - per));
        sum += tot;
    }
    empty_sets(m, nsets);
    for (int i = n; i < 1000; i++) {  // Badge Arcade's unused records
        memset(m + REC(i) + 4, 0xFF, 0xA); memset(m + REC(i) + 0x18, 0xFF, 8);
    }
    w32(m, 0x04, (uint32_t)nsets); w32(m, 0x08, (uint32_t)n); w32(m, 0x10, 0xFFFFFFFF);
    w32(m, 0x18, sum); w32(m, 0x1C, owner);
    for (int i = 0; i < n; i++) m[0x358 + i / 8] |= (uint8_t)(1u << (i % 8));
    for (int i = 0; i < nsets; i++) m[0x3D8 + i / 8] |= (uint8_t)(1u << (i % 8));
    for (int i = 0xB2E8; i < BM_MNG_SIZE; i += 0x18) m[i] = 0x5A;  // a layout to keep
}

// Anemone3DS install_badges: calloc'd index, sets 1..n at places 0..n-1, badges 1..k in slots 0..k-1
static void anemone_file(uint8_t *m, int nsets, int per, uint32_t owner) {
    memset(m, 0, BM_MNG_SIZE);
    int n = 0;
    for (int s = 0; s < nsets; s++) {
        uint32_t id = (uint32_t)s + 1;
        for (int b = 0; b < per; b++, n++) {
            w32(m, REC(n) + 4, (uint32_t)n + 1);
            w32(m, REC(n) + 8, id);
            w16(m, REC(n) + 0xC, (uint16_t)n);
            m[REC(n) + 0x12] = 0xFF; m[REC(n) + 0x13] = 0xFF;
            memset(m + REC(n) + 0x18, 0xFF, 0x10);
            m[0x358 + n / 8] |= (uint8_t)(1u << (n % 8));
        }
        uint8_t *p = m + SET(s);
        memset(p, 0xFF, 8); p[0xC] = 0x10; p[0xD] = 0x27;
        w32(m, SET(s) + 0x10, id); w32(m, SET(s) + 0x14, (uint32_t)s); w32(m, SET(s) + 0x18, 0xFFFFFFFF);
        w32(m, SET(s) + 0x1C, (uint32_t)per); w32(m, SET(s) + 0x20, 0xFFFFu * (uint32_t)per);
        w32(m, SET(s) + 0x24, (uint32_t)(n - per));
    }
    empty_sets(m, nsets);
    m[0x4] = (uint8_t)nsets; w32(m, 0x8, (uint32_t)n); w32(m, 0x10, 0xFFFFFFFF);
    w32(m, 0x18, 0xFFFFu * (uint32_t)n); w32(m, 0x1C, owner);
    for (int i = 0xB2E8; i < BM_MNG_SIZE; i += 0x18) m[i] = 0x5A;
}

static uint8_t off[BM_MNG_SIZE], hb[BM_MNG_SIZE], out[BM_MNG_SIZE], again[BM_MNG_SIZE];
static bm_plan_t plan, plan2;

static void real_file(const char *path) {
    FILE *f = fopen(path, "rb");
    assert(f);
    static uint8_t real[BM_MNG_SIZE];
    assert(fread(real, 1, sizeof real, f) == sizeof real);
    fclose(f);
    bm_scan_t sc;
    bm_scan(real, &sc);
    assert(sc.homebrew == 0 && !sc.clobbered);
    assert(bm_merge(out, real, real, NULL, &plan) == 0);
    for (size_t i = 0; i < sizeof real; i++)
        if (out[i] != real[i]) { fprintf(stderr, "real file differs at 0x%zx\n", i); abort(); }
    printf("real file: %d badges, %d sets, unchanged by the merge\n", sc.official, sc.official_sets);
}

int main(int argc, char **argv) {
    bm_scan_t sc;
    // Badge Arcade's own file comes back byte for byte
    official_file(off, 10, 12, 1234);
    assert(bm_merge(out, off, off, NULL, &plan) == 0);
    assert(memcmp(out, off, BM_MNG_SIZE) == 0);
    bm_scan(off, &sc);
    assert(sc.official == 120 && sc.homebrew == 0 && sc.official_sets == 10 && !sc.clobbered && !sc.empty);

    // Anemone's file: homebrew only, its sets own their badges, nothing clobbered
    anemone_file(hb, 3, 5, 1234);
    bm_scan(hb, &sc);
    assert(sc.official == 0 && sc.homebrew == 15 && sc.homebrew_sets == 3 && !sc.clobbered && !sc.orphans);
    assert(bm_homebrew_badge_position(hb, 7) == 7 && bm_homebrew_set_position(hb, 2) == 2);

    // Anemone wiped Badge Arcade's badges: both back, Anemone's out of Badge Arcade's way
    assert(bm_merge(out, hb, off, hb, &plan) == 15);
    assert(plan.sets == 3 && plan.dropped == 0);
    assert(r32(out, 0x04) == 13 && r32(out, 0x08) == 135 && r32(out, 0x1C) == 1234);
    assert(memcmp(out + REC(0), off + REC(0), 120 * 0x28) == 0);  // Badge Arcade's records as they were
    assert(memcmp(out + 0xB2E8, hb + 0xB2E8, BM_MNG_SIZE - 0xB2E8) == 0);  // layout kept
    assert(plan.set_place[0] == 99 && plan.set_place[2] == 97);
    assert(plan.badge_slot[0] == 999 && plan.badge_slot[14] == 985);
    assert(r32(out, SET(10) + 0x10) != 1);  // Anemone's set 1 clashed with Badge Arcade's set 1: renumbered
    assert(r32(out, SET(11) + 0x10) == 2 && r32(out, SET(11) + 0x24) == 125 && r32(out, SET(11) + 0x1C) == 5);
    for (int i = 120; i < 135; i++) assert(r32(out, REC(i) + 8) == r32(out, SET(10 + (i - 120) / 5) + 0x10));
    bm_scan(out, &sc);
    assert(sc.official == 120 && sc.homebrew == 15 && sc.official_sets == 10 && sc.homebrew_sets == 3);
    assert(!sc.clobbered && !sc.orphans);
    assert(out[0x358 + 134 / 8] & (1 << (134 % 8)) && !(out[0x358 + 135 / 8] & (1 << (135 % 8))));
    assert(out[0x3D8 + 1] == 0x1F);  // 13 sets
    // the merge moves homebrew badges but doesn't change what they are
    assert(bm_homebrew_signature(out, 7) == bm_homebrew_signature(hb, 7));
    assert(bm_homebrew_signature(out, 7) != bm_homebrew_signature(out, 8));
    assert(bm_official_signature(out) == bm_official_signature(off));
    // merging the merged file again changes nothing
    assert(bm_merge(again, out, out, out, &plan2) == 15);
    assert(memcmp(again, out, BM_MNG_SIZE) == 0);

    // Badge Arcade put its pictures over Anemone's: told apart
    memcpy(again, out, BM_MNG_SIZE);
    w16(again, REC(125) + 0xC, r16(again, REC(3) + 0xC));
    bm_scan(again, &sc);
    assert(sc.clobbered);
    memcpy(again, out, BM_MNG_SIZE);
    w16(again, REC(125) + 0xC, 1000);
    bm_scan(again, &sc);
    assert(sc.clobbered);

    // a full badge box (1,000 Badge Arcade badges): homebrew left out, Badge Arcade's untouched
    official_file(off, 50, 20, 1234);
    assert(bm_merge(out, off, off, hb, &plan) == 0 && plan.dropped == 15);
    assert(memcmp(out, off, BM_MNG_SIZE) == 0);
    // room for one set of five only
    official_file(off, 99, 10, 1234);
    assert(bm_merge(out, off, off, hb, &plan) == 5 && plan.dropped == 10 && r32(out, 0x04) == 100);

    // an empty index (Anemone with no badges)
    anemone_file(hb, 0, 0, 1234);
    bm_scan(hb, &sc);
    assert(sc.empty && sc.homebrew == 0);

    // shortcut badges with another region's built-in app id get this console's
    official_file(off, 1, 5, 1234);
    {
        const uint64_t ids[5] = {0x0004001000021400ULL, 0x0004001000022000ULL, 0x0004000000153500ULL,
                                 0xFFFFFFFFFFFFFFFFULL, 0x0004001000020200ULL};
        for (int i = 0; i < 5; i++) memcpy(off + REC(i) + 0x18, &ids[i], 8);
        assert(bm_fix_shortcut_regions(off, 2) == 2);  // EUR: the USA and JPN ones
        uint64_t v;
        memcpy(&v, off + REC(0) + 0x18, 8); assert(v == 0x0004001000022400ULL);
        memcpy(&v, off + REC(1) + 0x18, 8); assert(v == 0x0004001000022000ULL);
        memcpy(&v, off + REC(2) + 0x18, 8); assert(v == 0x0004000000153500ULL);
        memcpy(&v, off + REC(3) + 0x18, 8); assert(v == 0xFFFFFFFFFFFFFFFFULL);
        memcpy(&v, off + REC(4) + 0x18, 8); assert(v == 0x0004001000022200ULL);
        assert(bm_fix_shortcut_regions(off, 2) == 0);  // nothing left to do
        assert(bm_fix_shortcut_regions(off, 3) == 0);  // AUS uses the EUR apps
        assert(bm_fix_shortcut_regions(off, 1) == 3);  // and back to USA
        assert(bm_fix_shortcut_regions(off, 9) == 0);
    }

    if (argc > 1) real_file(argv[1]);
    puts("badge merge: ok");
    return 0;
}
