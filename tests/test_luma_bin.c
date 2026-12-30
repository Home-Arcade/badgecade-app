#include "luma_bin.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    uint8_t cfg[20] = {'C', 'O', 'N', 'F', 2, 0, 3, 0, 0x01, 0x00, 0x00, 0x00, 0x55};
    bool changed;
    // running word differs from the file: never touched
    assert(!luma_bin_set(cfg, sizeof cfg, 0x02, LUMA_BIN_PATCHING_BIT, &changed) && !changed && cfg[8] == 0x01);
    // matching word: patching bit set, nothing else
    assert(luma_bin_set(cfg, sizeof cfg, 0x01, LUMA_BIN_PATCHING_BIT, &changed) && changed);
    assert(cfg[8] == 0x09 && cfg[9] == 0 && cfg[12] == 0x55 && !memcmp(cfg, "CONF", 4));
    // already on: no change
    assert(luma_bin_set(cfg, sizeof cfg, 0x09, LUMA_BIN_PATCHING_BIT, &changed) && !changed);
    // external modules then game patching, as luma_check does (second call gets the word now in the file)
    uint8_t ext[12] = {'C', 'O', 'N', 'F', 2, 0, 3, 0, 0x01, 0x00, 0x00, 0x00};
    assert(luma_bin_set(ext, sizeof ext, 0x01, LUMA_BIN_EXTERNAL_BIT, &changed) && changed && ext[8] == 0x05);
    assert(!luma_bin_set(ext, sizeof ext, 0x01, LUMA_BIN_PATCHING_BIT, &changed) && ext[8] == 0x05);
    assert(luma_bin_set(ext, sizeof ext, 0x05, LUMA_BIN_PATCHING_BIT, &changed) && changed && ext[8] == 0x0D);
    // not Luma's file, or too short
    uint8_t bad[12] = {'C', 'O', 'N', 'X'};
    assert(!luma_bin_set(bad, sizeof bad, 0, LUMA_BIN_PATCHING_BIT, &changed));
    assert(!luma_bin_set(cfg, 11, 0x09, LUMA_BIN_PATCHING_BIT, &changed));
    assert(!luma_bin_set(NULL, 0, 0, LUMA_BIN_PATCHING_BIT, &changed));
    puts("luma_bin: ok");
    return 0;
}
