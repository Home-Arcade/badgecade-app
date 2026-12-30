#include "luma_dumps.h"
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>

// Luma numbers its dumps in the order they happen (crash_dump_00000000, 00000001, ...). The SD card's file times
// can't be trusted for order: on a 3DS they were all the same (25 dumps, only the first 15 by
// directory order were ever listed, so new crashes never got reported). Newer = later time, or the higher number
// when the times are equal.
static unsigned long dump_number(const char *name) {
    return strtoul(name + 11, NULL, 10);
}

static bool dump_newer(long long a_time, const char *a_name, long long b_time, const char *b_name) {
    if (a_time != b_time) return a_time > b_time;
    return dump_number(a_name) > dump_number(b_name);
}

unsigned luma_dump_scan(const char *directory, char *latest, size_t latest_size,
                        unsigned long long *latest_bytes) {
    if (latest_bytes) *latest_bytes = 0;
    if (!directory || !latest || !latest_size) return 0;
    latest[0] = 0;

    DIR *dir = opendir(directory);
    if (!dir) return 0;
    unsigned count = 0;
    time_t newest = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        size_t n = strlen(entry->d_name);
        if (n <= 15 || n >= latest_size || strncasecmp(entry->d_name, "crash_dump_", 11)
            || strcasecmp(entry->d_name + n - 4, ".dmp")) continue;
        // Luma names ARM11 dumps crash_dump_<numeric-id>.dmp. Ignore similarly named junk files.
        bool numeric_id = true;
        for (size_t i = 11; i < n - 4; i++)
            if (entry->d_name[i] < '0' || entry->d_name[i] > '9') { numeric_id = false; break; }
        if (!numeric_id) continue;
        char path[512];
        int written = snprintf(path, sizeof path, "%s/%s", directory, entry->d_name);
        if (written < 0 || (size_t)written >= sizeof path) continue;
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (count < 255) count++;
        if (!latest[0] || dump_newer((long long)st.st_mtime, entry->d_name, (long long)newest, latest)) {
            newest = st.st_mtime;
            snprintf(latest, latest_size, "%s", entry->d_name);
            if (latest_bytes) *latest_bytes = st.st_size < 0 ? 0 : (unsigned long long)st.st_size;
        }
    }
    closedir(dir);
    return count;
}


unsigned luma_dump_list(const char *directory, LumaDumpInfo *items, unsigned capacity) {
    if (!directory || !items || !capacity) return 0;
    DIR *dir = opendir(directory);
    if (!dir) return 0;
    unsigned used = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        size_t n = strlen(entry->d_name);
        if (n <= 15 || n >= sizeof items[0].filename || strncasecmp(entry->d_name, "crash_dump_", 11)
            || strcasecmp(entry->d_name + n - 4, ".dmp")) continue;
        bool numeric_id = true;
        for (size_t i = 11; i < n - 4; i++)
            if (entry->d_name[i] < '0' || entry->d_name[i] > '9') { numeric_id = false; break; }
        if (!numeric_id) continue;
        char path[512];
        int written = snprintf(path, sizeof path, "%s/%s", directory, entry->d_name);
        if (written < 0 || (size_t)written >= sizeof path) continue;
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) continue;
        LumaDumpInfo item = {0};
        memcpy(item.filename, entry->d_name, n + 1);
        item.bytes = (unsigned long long)st.st_size;
        item.modified = (long long)st.st_mtime;
        unsigned at = used;
        if (at == capacity && !dump_newer(item.modified, item.filename, items[used - 1].modified, items[used - 1].filename))
            continue;
        if (at == capacity) at--;
        else used++;
        while (at > 0 && dump_newer(item.modified, item.filename, items[at - 1].modified, items[at - 1].filename)) {
            if (at < capacity) items[at] = items[at - 1];
            at--;
        }
        items[at] = item;
    }
    closedir(dir);
    return used;
}


bool luma_dump_export(const char *source_directory, const char *filename,
                      const char *destination_directory, unsigned long long *copied_bytes) {
    if (copied_bytes) *copied_bytes = 0;
    if (!source_directory || !filename || !destination_directory) return false;
    size_t n = strlen(filename);
    if (n <= 15 || n >= 64 || strncasecmp(filename, "crash_dump_", 11)
        || strcasecmp(filename + n - 4, ".dmp")) return false;
    for (size_t i = 11; i < n - 4; i++)
        if (filename[i] < '0' || filename[i] > '9') return false;

    char src[512], dst[512];
    int a = snprintf(src, sizeof src, "%s/%s", source_directory, filename);
    int b = snprintf(dst, sizeof dst, "%s/%s", destination_directory, filename);
    if (a < 0 || (size_t)a >= sizeof src || b < 0 || (size_t)b >= sizeof dst) return false;
    struct stat st;
    if (stat(src, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) return false;
    FILE *in = fopen(src, "rb");
    if (!in) return false;
    FILE *out = fopen(dst, "wbx"); // exclusive create: never replace an earlier export
    if (!out) { fclose(in); return false; }

    // static: the app's main stack is only 32 KB (__stacksize__), and 32 KB here overflowed it at once

    static unsigned char buffer[32 * 1024];
    unsigned long long total = 0;
    bool ok = true;
    for (;;) {
        size_t got = fread(buffer, 1, sizeof buffer, in);
        if (got && fwrite(buffer, 1, got, out) != got) { ok = false; break; }
        total += got;
        if (got < sizeof buffer) {
            if (ferror(in)) ok = false;
            break;
        }
    }
    if (fflush(out) != 0) ok = false;
    if (fclose(out) != 0) ok = false;
    if (fclose(in) != 0) ok = false;
    if (total != (unsigned long long)st.st_size) ok = false;
    if (!ok) { remove(dst); return false; }
    if (copied_bytes) *copied_bytes = total;
    return true;
}
