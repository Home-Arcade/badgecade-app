#include "luma_bin.h"
#include <string.h>

bool luma_bin_set(uint8_t *data, size_t size, uint32_t running, unsigned bit, bool *changed) {
    *changed = false;
    if (!data || size < 12 || bit > 31 || memcmp(data, "CONF", 4)) return false;
    uint32_t word = (uint32_t)data[8] | (uint32_t)data[9] << 8 | (uint32_t)data[10] << 16 | (uint32_t)data[11] << 24;
    if (word != running) return false;  // not the settings this Luma started with: unknown layout, leave it
    uint32_t want = word | 1u << bit;
    if (want == word) return true;
    for (int i = 0; i < 4; i++) data[8 + i] = (uint8_t)(want >> (8 * i));
    *changed = true;
    return true;
}
