#include "log.h"
#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>

// The log stays open: opening a file on the SD card for every line (and making its folders) cost real time at
// start-up, dozens of lines. Each line is flushed, so a crash still leaves everything before it.
static FILE *log_file;
static LightLock lock;  // the start-up check logs from its own thread
__attribute__((constructor)) static void log_lock_init(void) { LightLock_Init(&lock); }

void log_line(const char *fmt, ...) {
    LightLock_Lock(&lock);
    if (!log_file) {
        mkdir("sdmc:/3ds", 0777);
        mkdir("sdmc:/3ds/BadgeCade", 0777);
        log_file = fopen("sdmc:/3ds/BadgeCade/log.txt", "ab");
        if (!log_file) { LightLock_Unlock(&lock); return; }
    }
    time_t now = time(NULL);
    struct tm *t = gmtime(&now);
    fprintf(log_file, "[%02d:%02d:%02d.%03llu] ", t->tm_hour, t->tm_min, t->tm_sec, (unsigned long long)(osGetTime() % 1000));
    va_list args;
    va_start(args, fmt);
    vfprintf(log_file, fmt, args);
    va_end(args);
    fputc('\n', log_file);
    fflush(log_file);
    LightLock_Unlock(&lock);
}

void log_result(const char *source, u32 result) {
    if (!result) return;
    log_line("3DS_RESULT source=%s raw=%08lX level=%lu summary=%lu module=%lu description=%lu text=%s",
             source ? source : "unknown", (unsigned long)result,
             (unsigned long)((result >> 27) & 0x1F),
             (unsigned long)((result >> 21) & 0x3F),
             (unsigned long)((result >> 10) & 0xFF),
             (unsigned long)(result & 0x3FF), osStrError((Result)result));
}

void log_close(void) {
    LightLock_Lock(&lock);
    if (log_file) fclose(log_file);
    log_file = NULL;
    LightLock_Unlock(&lock);
}
