#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

// Count regular .dmp files and return the newest filename/size. Does not read dump contents.
unsigned luma_dump_scan(const char *directory, char *latest, size_t latest_size,
                        unsigned long long *latest_bytes);
typedef struct {
    char filename[64];
    unsigned long long bytes;
    long long modified;
} LumaDumpInfo;
// Return up to capacity dumps, newest first. The return value is the number stored.
unsigned luma_dump_list(const char *directory, LumaDumpInfo *items, unsigned capacity);
// Copy one validated Luma dump to BadgeCade's diagnostics folder. Never overwrites.
bool luma_dump_export(const char *source_directory, const char *filename,
                      const char *destination_directory, unsigned long long *copied_bytes);
