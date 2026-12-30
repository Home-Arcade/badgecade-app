#define _DEFAULT_SOURCE
#include "luma_dumps.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <utime.h>
#include <unistd.h>

int main(void) {
    char dir[] = "/tmp/luma-dumps-test-XXXXXX";
    assert(mkdtemp(dir));
    char path[2048], latest[64];
    unsigned long long bytes = 0;
    const char *names[] = {
        "crash_dump_00000001.dmp", "not-a-dump.txt",
        "crash_dump_00000002.dmp", "other-file.dmp",
        "crash_dump_.dmp", "crash_dump_notnumeric.dmp"
    };
    for (int i = 0; i < 6; i++) {
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        FILE *f = fopen(path, "wb");
        assert(f);
        fputs("dump", f);
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/crash_dump_00000001.dmp", dir);
    struct utimbuf t1 = {100, 100};
    assert(!utime(path, &t1));
    snprintf(path, sizeof path, "%s/crash_dump_00000002.dmp", dir);
    struct utimbuf t2 = {200, 200};
    assert(!utime(path, &t2));

    unsigned count = luma_dump_scan(dir, latest, sizeof latest, &bytes);
    assert(count == 2);
    assert(!strcmp(latest, "crash_dump_00000002.dmp"));
    assert(bytes == 4);
    assert(luma_dump_scan(dir, latest, sizeof latest, &bytes) == 2);
    LumaDumpInfo listed[4];
    assert(luma_dump_list(dir, listed, 4) == 2);
    assert(!strcmp(listed[0].filename, "crash_dump_00000002.dmp"));
    assert(!strcmp(listed[1].filename, "crash_dump_00000001.dmp"));
    assert(listed[0].bytes == 4 && listed[0].modified == 200);
    LumaDumpInfo newest_only[1];
    assert(luma_dump_list(dir, newest_only, 1) == 1);
    assert(!strcmp(newest_only[0].filename, "crash_dump_00000002.dmp"));
    assert(luma_dump_list(dir, newest_only, 0) == 0);

    snprintf(path, sizeof path, "%s/crash_dump_00000002.dmp", dir);
    assert(!unlink(path));
    assert(luma_dump_scan(dir, latest, sizeof latest, &bytes) == 1);
    assert(!strcmp(latest, "crash_dump_00000001.dmp"));
    assert(luma_dump_scan(dir, NULL, 0, &bytes) == 0);

    char export_dir[1024];
    snprintf(export_dir, sizeof export_dir, "%s/export", dir);
    assert(!mkdir(export_dir, 0700));
    snprintf(path, sizeof path, "%s/crash_dump_00000001.dmp", dir);
    FILE *source = fopen(path, "wb");
    assert(source && fwrite("private-dump", 1, 12, source) == 12);
    fclose(source);
    unsigned long long copied = 0;
    assert(luma_dump_export(dir, "crash_dump_00000001.dmp", export_dir, &copied));
    assert(copied == 12);
    snprintf(path, sizeof path, "%s/crash_dump_00000001.dmp", export_dir);
    FILE *exported = fopen(path, "rb");
    assert(exported);
    char contents[16] = {0};
    assert(fread(contents, 1, 12, exported) == 12);
    fclose(exported);
    assert(!memcmp(contents, "private-dump", 12));
    assert(!luma_dump_export(dir, "crash_dump_00000001.dmp", export_dir, &copied)); // no overwrite
    assert(!luma_dump_export(dir, "crash_dump_notnumeric.dmp", export_dir, &copied));

    // equal file times (as on a real 3DS, whose SD card lists files oldest first): order by Luma's dump number,
    // and a full list keeps the newest. Made in both orders, so it can't pass by the file system's listing order.
    for (int order = 0; order < 2; order++) {
        char tied[] = "/tmp/luma-dumps-tied-XXXXXX";
        assert(mkdtemp(tied));
        for (int k = 0; k < 25; k++) {
            int i = order ? 24 - k : k;
            snprintf(path, sizeof path, "%s/crash_dump_%08d.dmp", tied, i);
            FILE *f = fopen(path, "wb");
            assert(f);
            fputs("dump", f);
            fclose(f);
            struct utimbuf same = {500, 500};
            assert(!utime(path, &same));
        }
        assert(luma_dump_scan(tied, latest, sizeof latest, &bytes) == 25);
        assert(!strcmp(latest, "crash_dump_00000024.dmp"));
        LumaDumpInfo fifteen[15];
        assert(luma_dump_list(tied, fifteen, 15) == 15);
        assert(!strcmp(fifteen[0].filename, "crash_dump_00000024.dmp"));
        assert(!strcmp(fifteen[14].filename, "crash_dump_00000010.dmp"));
    }

    puts("Luma dump scanner/export: PASS");
    return 0;
}
