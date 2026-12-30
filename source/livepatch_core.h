// The decisions of livepatch.c, without 3DS code: tests/test_livepatch.c runs them on the real modules.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct live_record {
    uint32_t at;  // from the start of the module's code
    uint32_t size;
    const uint8_t *before, *after;
    uint64_t other[2];  // or 0: live_print() of other programs' patches here that ours takes the place of (Nimbus, Roseverse)
};

enum live_state {
    LIVE_ON,       // every patch is in the running module already
    LIVE_OFF,      // the module is the one we know, so the patches can go in
    LIVE_UNKNOWN,  // something else is there (another version, another app's patch): hands off
};

static inline uint64_t live_print(const uint8_t *data, size_t size) {
    uint64_t print = 14695981039346656037ULL;
    for (size_t i = 0; i < size; i++) print = (print ^ data[i]) * 1099511628211ULL;
    return print;
}

static inline bool live_known(const uint8_t *there, const struct live_record *r) {
    if (!memcmp(there, r->before, r->size)) return true;
    uint64_t print = live_print(there, r->size);
    for (size_t i = 0; i < sizeof r->other / sizeof *r->other; i++)
        if (r->other[i] && r->other[i] == print) return true;
    return false;
}

// unknown: which record it stopped at (may be NULL)
static inline enum live_state live_check(const uint8_t *code, size_t code_size, const struct live_record *r, size_t count,
                                         size_t *unknown) {
    bool all_on = true;
    for (size_t i = 0; i < count; i++) {
        if (unknown) *unknown = i;
        if (r[i].size > code_size || r[i].at > code_size - r[i].size) return LIVE_UNKNOWN;
        if (!memcmp(code + r[i].at, r[i].after, r[i].size)) continue;
        all_on = false;
        if (!live_known(code + r[i].at, &r[i])) return LIVE_UNKNOWN;
    }
    return all_on ? LIVE_ON : LIVE_OFF;
}

// only after live_check said LIVE_OFF; the records come with the code first and the branches to it last
static inline void live_write(uint8_t *code, const struct live_record *r, size_t count) {
    for (size_t i = 0; i < count; i++) memcpy(code + r[i].at, r[i].after, r[i].size);
}
