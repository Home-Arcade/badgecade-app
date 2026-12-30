#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Luma 10 to 12 keep their settings in a binary /luma/config.bin: "CONF", format version (2 x u16), then the
// settings word (u32, little endian) that svcGetSystemInfo(0x10000, 3) hands back while that Luma runs.
#define LUMA_BIN_PATCHING_BIT 3  // "Enable game patching" (Luma 10-12)
#define LUMA_BIN_EXTERNAL_BIT 2  // "Enable loading external FIRMs and modules" (Luma 10-12)

// Turns bit on in config.bin's settings word, only when the file is Luma's (magic, size) and its settings word is
// the one Luma is running with (running), so a file of another format or version is never touched.
// Returns false when it must not be changed; *changed says whether the word was different.
bool luma_bin_set(uint8_t *data, size_t size, uint32_t running, unsigned bit, bool *changed);
