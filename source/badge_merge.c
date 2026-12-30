#include "badge_merge.h"
#include <string.h>

#define MNG_BADGES 0x3E8
#define MNG_SETS 0xA028
#define REC(m, i) ((m) + MNG_BADGES + (size_t)(i) * 0x28)
#define SET(m, i) ((m) + MNG_SETS + (size_t)(i) * 0x30)

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void wr16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }

static int badge_count(const uint8_t *mng) {
    uint32_t n = rd32(mng + 0x08);
    return n > BM_MAX_BADGES ? BM_MAX_BADGES : (int)n;
}

static int set_used(const uint8_t *mng, int s) {
    uint32_t id = rd32(SET(mng, s) + 0x10);
    return id != 0 && id != 0xFFFFFFFFu;
}

int bm_is_homebrew(const uint8_t *mng, int r) {
    return rd16(REC(mng, r) + 0x12) == 0xFFFF;
}

// 1 = a homebrew set (its badges are all homebrew), 0 = Badge Arcade's (or no badges), -1 = empty record
static int set_kind(const uint8_t *mng, int s) {
    if (!set_used(mng, s)) return -1;
    uint32_t id = rd32(SET(mng, s) + 0x10);
    int hb = 0, off = 0, n = badge_count(mng);
    for (int r = 0; r < n; r++) {
        if (rd32(REC(mng, r) + 0x08) != id) continue;
        if (bm_is_homebrew(mng, r)) hb++; else off++;
    }
    return hb && !off;
}

void bm_scan(const uint8_t *mng, bm_scan_t *out) {
    memset(out, 0, sizeof *out);
    int n = badge_count(mng);
    uint8_t slot[BM_MAX_BADGES] = {0};
    for (int r = 0; r < n; r++) {
        if (bm_is_homebrew(mng, r)) continue;
        out->official++;
        uint16_t sl = rd16(REC(mng, r) + 0x0C);
        if (sl < BM_MAX_BADGES) slot[sl] = 1;
    }
    for (int r = 0; r < n; r++) {
        if (!bm_is_homebrew(mng, r)) continue;
        out->homebrew++;
        uint16_t sl = rd16(REC(mng, r) + 0x0C);
        if (sl >= BM_MAX_BADGES || slot[sl]) out->clobbered = 1;
        else slot[sl] = 2;
        uint32_t id = rd32(REC(mng, r) + 0x08);
        int own = 0;
        for (int s = 0; s < BM_MAX_SETS && !own; s++)
            own = set_kind(mng, s) == 1 && rd32(SET(mng, s) + 0x10) == id;
        if (!own) out->orphans++;
    }
    for (int s = 0; s < BM_MAX_SETS; s++) {
        int k = set_kind(mng, s);
        if (k == 1) out->homebrew_sets++;
        else if (k == 0) out->official_sets++;
    }
    out->empty = rd32(mng + 0x04) == 0 && rd32(mng + 0x08) == 0 && rd32(mng + 0x18) == 0;
}

int bm_homebrew_set_position(const uint8_t *mng, int set) {
    if (set < 0 || set >= BM_MAX_SETS || set_kind(mng, set) != 1) return -1;
    int pos = 0;
    for (int s = 0; s < set; s++) pos += set_kind(mng, s) == 1;
    return pos;
}

int bm_homebrew_badge_position(const uint8_t *mng, int record) {
    if (record < 0 || record >= badge_count(mng) || !bm_is_homebrew(mng, record)) return -1;
    int pos = 0;
    for (int r = 0; r < record; r++) pos += bm_is_homebrew(mng, r);
    return pos;
}

int bm_homebrew_run(const uint8_t *mng, int *record, int max, uint16_t *slot) {
    uint32_t n;
    memcpy(&n, mng + 0x08, 4);
    if (n > BM_MAX_BADGES) n = BM_MAX_BADGES;
    int count = 0;
    for (; *record < (int)n && count < max; (*record)++) {
        if (!bm_is_homebrew(mng, *record)) continue;
        uint16_t at;
        memcpy(&at, mng + 0x3E8 + *record * 0x28 + 0x0C, 2);
        if (at >= BM_MAX_BADGES) return count ? count : -1;
        if (!count) *slot = at;
        else if (at != *slot + count) break;
        count++;
    }
    return count;
}

static uint32_t fnv(uint32_t h, const uint8_t *p, size_t n) {
    while (n--) { h ^= *p++; h *= 16777619u; }
    return h;
}

uint32_t bm_homebrew_signature(const uint8_t *mng, uint32_t extra) {
    uint32_t h = 2166136261u;
    int n = badge_count(mng);
    for (int r = 0; r < n; r++) {
        if (!bm_is_homebrew(mng, r)) continue;
        const uint8_t *b = REC(mng, r);
        h = fnv(h, b, 8);            // uid, badge id (not the set id or slot: the merge changes those)
        h = fnv(h, b + 0x0E, 2);     // sub id
        h = fnv(h, b + 0x18, 0x10);  // shortcut
    }
    for (int s = 0; s < BM_MAX_SETS; s++) {
        if (set_kind(mng, s) != 1) continue;
        uint32_t id = rd32(SET(mng, s) + 0x10), cnt = 0;
        for (int r = 0; r < n; r++) cnt += bm_is_homebrew(mng, r) && rd32(REC(mng, r) + 0x08) == id;
        h = fnv(h, (const uint8_t *)&cnt, 4);
    }
    return fnv(h, (const uint8_t *)&extra, 4);
}

static const uint8_t BUILTIN_APPS[7] = {0x20, 0x21, 0x22, 0x22, 0x26, 0x27, 0x28};  // JPN USA EUR AUS CHN KOR TWN

int bm_fix_shortcut_regions(uint8_t *mng, int cfg_region) {
    if (cfg_region < 0 || cfg_region > 6) return 0;
    int n = badge_count(mng), fixed = 0;
    for (int r = 0; r < n; r++) {
        uint8_t *b = REC(mng, r);
        uint64_t id = 0;
        for (int i = 7; i >= 0; i--) id = id << 8 | b[0x18 + i];
        uint32_t high = (uint32_t)(id >> 32), low = (uint32_t)id;
        if (high != 0x00040010u || (low & 0xFFF00000u) != 0 || (low & 0xFF) != 0) continue;
        uint8_t app_region = (uint8_t)(low >> 12), want = BUILTIN_APPS[cfg_region];
        int builtin = 0;
        for (int k = 0; k < 7; k++) builtin |= app_region == BUILTIN_APPS[k];
        if (!builtin || app_region == want) continue;
        low = (low & ~0xFF000u) | (uint32_t)want << 12;
        for (int i = 0; i < 4; i++) b[0x18 + i] = (uint8_t)(low >> (8 * i));
        fixed++;
    }
    return fixed;
}

uint32_t bm_official_signature(const uint8_t *mng) {
    uint32_t h = 2166136261u;
    int n = badge_count(mng);
    for (int r = 0; r < n; r++)
        if (!bm_is_homebrew(mng, r)) h = fnv(h, REC(mng, r), 0x10);  // uid, id, set, slot, sub
    for (int s = 0; s < BM_MAX_SETS; s++)
        if (set_kind(mng, s) == 0) h = fnv(h, SET(mng, s) + 0x10, 8);  // id, place
    return h;
}

// an unused set record, as Badge Arcade and Anemone3DS both leave them
static void empty_set(uint8_t *p) {
    memset(p, 0, 0x30);
    memset(p, 0xFF, 8);
    p[0x0C] = 0x10;
    p[0x0D] = 0x27;
    memset(p + 0x10, 0xFF, 0x0C);
    memset(p + 0x24, 0xFF, 4);
}

// an unused badge record, as Badge Arcade leaves them
static void empty_badge(uint8_t *p) {
    memset(p, 0, 0x28);
    memset(p + 0x04, 0xFF, 0x0A);  // badge id, set id, picture slot
    memset(p + 0x18, 0xFF, 0x08);
}

int bm_merge(uint8_t *out, const uint8_t *current, const uint8_t *official, const uint8_t *homebrew, bm_plan_t *plan) {
    memset(plan, 0, sizeof *plan);
    memcpy(out, current, BM_MNG_SIZE);
    memset(out + 0x358, 0, MNG_SETS - 0x358);  // bitfields and badge records
    for (int s = 0; s < BM_MAX_SETS; s++) empty_set(SET(out, s));
    for (int r = 0; r < BM_MAX_BADGES; r++) empty_badge(REC(out, r));
    int n = 0, sets = 0;
    uint32_t sum = 0;
    uint8_t slot_used[BM_MAX_BADGES] = {0}, place_used[BM_MAX_SETS] = {0};

    if (official) {
        int nb = badge_count(official);
        for (int k = 0; k < BM_MAX_SETS && sets < BM_MAX_SETS; k++) {
            if (set_kind(official, k) != 0) continue;
            uint8_t *dst = SET(out, sets);
            memcpy(dst, SET(official, k), 0x30);
            uint32_t id = rd32(dst + 0x10), cnt = 0, start = (uint32_t)n;
            for (int r = 0; r < nb && n < BM_MAX_BADGES; r++) {
                if (bm_is_homebrew(official, r) || rd32(REC(official, r) + 0x08) != id) continue;
                memcpy(REC(out, n), REC(official, r), 0x28);
                uint16_t sl = rd16(REC(out, n) + 0x0C), q = rd16(REC(out, n) + 0x12);
                if (sl < BM_MAX_BADGES) slot_used[sl] = 1;
                sum += q;
                cnt++;
                n++;
            }
            // badges and total stay as Badge Arcade wrote them (its total isn't always the sum of the
            // records' quantities); only where the set's records start can change
            if (cnt) wr32(dst + 0x24, start);
            uint32_t place = rd32(dst + 0x14);
            if (place < BM_MAX_SETS) place_used[place] = 1;
            sets++;
        }
    }

    if (homebrew) {
        int nb = badge_count(homebrew), top_place = BM_MAX_SETS - 1, top_slot = BM_MAX_BADGES - 1, free_slots = 0;
        for (int i = 0; i < BM_MAX_BADGES; i++) free_slots += !slot_used[i];
        for (int k = 0; k < BM_MAX_SETS; k++) {
            if (set_kind(homebrew, k) != 1) continue;
            uint32_t id = rd32(SET(homebrew, k) + 0x10);
            int cnt = 0;
            for (int r = 0; r < nb; r++) cnt += bm_is_homebrew(homebrew, r) && rd32(REC(homebrew, r) + 0x08) == id;
            if (!cnt) continue;
            while (top_place >= 0 && place_used[top_place]) top_place--;
            if (sets >= BM_MAX_SETS || n + cnt > BM_MAX_BADGES || cnt > free_slots || top_place < 0) {
                plan->dropped += cnt;
                continue;
            }
            // a homebrew set id Badge Arcade also uses (Anemone numbers its sets 1, 2, 3...) gets a new one
            uint32_t new_id = id;
            for (int again = 1; again;) {
                again = 0;
                for (int o = 0; o < sets && !again; o++)
                    if (rd32(SET(out, o) + 0x10) == new_id) {
                        new_id = new_id < 0xB000u ? 0xB000u + (uint32_t)k : new_id + 1;
                        again = 1;
                    }
            }
            uint8_t *dst = SET(out, sets);
            memcpy(dst, SET(homebrew, k), 0x30);
            wr32(dst + 0x10, new_id);
            wr32(dst + 0x14, (uint32_t)top_place);
            wr32(dst + 0x1C, (uint32_t)cnt);
            wr32(dst + 0x20, 0xFFFFu * (uint32_t)cnt);
            wr32(dst + 0x24, (uint32_t)n);
            plan->set_src[plan->sets] = (uint8_t)k;
            plan->set_place[plan->sets] = (uint8_t)top_place;
            plan->sets++;
            place_used[top_place] = 1;
            sets++;
            for (int r = 0; r < nb; r++) {
                if (!bm_is_homebrew(homebrew, r) || rd32(REC(homebrew, r) + 0x08) != id) continue;
                while (slot_used[top_slot]) top_slot--;
                memcpy(REC(out, n), REC(homebrew, r), 0x28);
                wr32(REC(out, n) + 0x08, new_id);
                wr16(REC(out, n) + 0x0C, (uint16_t)top_slot);
                slot_used[top_slot] = 1;
                free_slots--;
                plan->badge_src[plan->badges] = (uint16_t)r;
                plan->badge_slot[plan->badges] = (uint16_t)top_slot;
                plan->badges++;
                sum += 0xFFFF;
                n++;
            }
        }
    }

    wr32(out + 0x04, (uint32_t)sets);
    wr32(out + 0x08, (uint32_t)n);
    wr32(out + 0x18, sum);
    for (int i = 0; i < n; i++) out[0x358 + i / 8] |= (uint8_t)(1u << (i % 8));
    for (int i = 0; i < sets; i++) out[0x3D8 + i / 8] |= (uint8_t)(1u << (i % 8));
    uint32_t selected = rd32(out + 0x10);
    if (selected != 0xFFFFFFFFu) {
        int found = 0;
        for (int s = 0; s < sets && !found; s++) found = rd32(SET(out, s) + 0x10) == selected;
        if (!found) wr32(out + 0x10, 0xFFFFFFFFu);
    }
    return plan->badges;
}
