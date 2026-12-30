#include "autoreport.h"
#include <3ds.h>
#include "ips.h"
#include "log.h"
#include "luma_dumps.h"
#include "nnid.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <zlib.h>

#define LOG_PATH "sdmc:/3ds/BadgeCade/log.txt"
#define SENT_PATH "sdmc:/3ds/BadgeCade/reported.json"  // {"log_offset": N, "dumps": [names already sent]}
#define DUMP_DIR "sdmc:/luma/dumps/arm11"
#define MAX_DUMP_BYTES (192 * 1024)
#define MAX_ERROR_LINES 80
#define TAIL_BYTES 12000
#define SCAN_BYTES (256 * 1024)

static char *pending;  // what reported.json becomes once the server has the report
static u32 err_ext;    // Badge Arcade extdata whose shown error code goes in this report (cleared once it's sent)

// Badge Arcade's own extdata (its unique ID): the game patch (client-patches/badge-arcade-cancel-plays, cave.s
// err_hook) writes the code of each error screen it shows to BadgeCadeErr.dat there: "BCER", type, code, 0
static u32 game_extdata(const char *game) {
    if (!game) return 0;
    if (!strcmp(game, "USA")) return 0x1535;
    if (!strcmp(game, "EUR")) return 0x1536;
    if (!strcmp(game, "JPN")) return 0x1346;
    return 0;
}

// read the 16-byte record (rec), or clear it (rec NULL). The file is made here the first time: extdata files keep
// the size they're made with, and the game patch only writes into one that's there.
static bool err_file(u32 ext, u8 *rec) {
    FS_Archive archive;
    u32 path[3] = {MEDIATYPE_SD, ext, 0};
    if (R_FAILED(FSUSER_OpenArchive(&archive, ARCHIVE_EXTDATA, (FS_Path){PATH_BINARY, sizeof path, path}))) return false;
    FS_Path file = fsMakePath(PATH_ASCII, "/BadgeCadeErr.dat");
    Handle h = 0;
    bool ok = false;
    if (R_FAILED(FSUSER_OpenFile(&h, archive, file, FS_OPEN_READ | FS_OPEN_WRITE, 0))) {
        h = 0;
        Result made = FSUSER_CreateFile(archive, file, 0, 16);
        if (R_SUCCEEDED(made) && R_SUCCEEDED(FSUSER_OpenFile(&h, archive, file, FS_OPEN_READ | FS_OPEN_WRITE, 0)))
            log_line("report: made BadgeCadeErr.dat in Badge Arcade's extdata %04lX", (unsigned long)ext);
        else {
            h = 0;
            log_result("report: BadgeCadeErr.dat", (u32)made);
        }
    }
    if (h) {
        u32 n = 0;
        static const u8 zero[16];
        ok = rec ? R_SUCCEEDED(FSFILE_Read(h, &n, 0, rec, 16)) && n == 16
                 : R_SUCCEEDED(FSFILE_Write(h, &n, 0, zero, 16, FS_WRITE_FLUSH)) && n == 16;
        FSFILE_Close(h);
    }
    FSUSER_CloseArchive(archive);
    return ok;
}

static char *base64_of(const unsigned char *data, size_t size) {
    static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *out = malloc(4 * ((size + 2) / 3) + 1), *o = out;
    if (!out) return NULL;
    for (size_t i = 0; i < size; i += 3) {
        unsigned v = data[i] << 16 | (i + 1 < size ? data[i + 1] << 8 : 0) | (i + 2 < size ? data[i + 2] : 0);
        *o++ = abc[v >> 18 & 63];
        *o++ = abc[v >> 12 & 63];
        *o++ = i + 1 < size ? abc[v >> 6 & 63] : '=';
        *o++ = i + 2 < size ? abc[v & 63] : '=';
    }
    *o = 0;
    return out;
}

static bool has_word(const char *line, const char *word) {
    for (size_t n = strlen(word); *line; line++)
        if (!strncasecmp(line, word, n)) return true;
    return false;
}

static bool error_line(const char *line) {
    static const char *words[] = {"ERROR_REPORTED", "3DS_RESULT", "LUMA_CRASH", "fail", "error", "refused",
                                  "couldn't", "didn't work", "not read", "no answer"};
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
        if (has_word(line, words[i])) return true;
    return false;
}

// the log since `offset` (at most the last SCAN_BYTES): its error lines into `errors`, the tail into *tail
static long read_log(long offset, json_t *errors, char **tail) {
    *tail = NULL;
    FILE *f = fopen(LOG_PATH, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size < 0) { fclose(f); return 0; }
    if (offset > size) offset = 0;  // a new log
    long from = size - offset > SCAN_BYTES ? size - SCAN_BYTES : offset;
    char *text = malloc(size - from + 1);
    if (!text) { fclose(f); return size; }
    fseek(f, from, SEEK_SET);
    size_t n = fread(text, 1, size - from, f);
    fclose(f);
    text[n] = 0;
    for (char *line = text, *next; line && *line && json_array_size(errors) < MAX_ERROR_LINES; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (error_line(line)) {
            char cut[301];
            snprintf(cut, sizeof cut, "%s", line);
            json_array_append_new(errors, json_string(cut));
        }
        if (next) next[-1] = '\n';
    }
    *tail = strdup(n > TAIL_BYTES ? text + n - TAIL_BYTES : text);
    free(text);
    return size;
}

static unsigned char *read_file(const char *path, size_t *size);

// What a crash or error report needs to be understood: free memory, the patch files this 3DS has (their size and
// checksum say exactly which patches), and when each crash happened. Nothing about the player.
static void log_state(void) {
    static const char *const FILES[] = {
        "titles/0004000000153500/code.ips", "titles/0004000000153600/code.ips", "titles/0004000000134600/code.ips",
        "titles/0004003000008F02/code.ips", "titles/0004003000008202/code.ips", "titles/0004003000009802/code.ips",
        "titles/000400300000BC02/code.ips", "titles/000400300000BD02/code.ips", "titles/000400300000BE02/code.ips",
        "titles/000400300000C602/code.ips", "titles/000400300000CE02/code.ips", "titles/000400300000D602/code.ips",
        "titles/0004001000020900/code.ips", "titles/0004001000021900/code.ips", "titles/0004001000022900/code.ips",
        "sysmodules/0004013000002C02.ips", "sysmodules/0004013000002F02.ips", "sysmodules/0004013000003402.ips",
        "sysmodules/0004013000003802.ips", "titles/0004013000002F02/code.ips", "titles/0004013000003802/code.ips",
        "titles/0004013000002C02/code.ips", "titles/0004013000003402/code.ips"};  // (the last 4: Luma 10-12)
    log_line("state: free memory app %lu KB, system %lu KB, linear %lu KB",
             (unsigned long)(osGetMemRegionFree(MEMREGION_APPLICATION) / 1024),
             (unsigned long)(osGetMemRegionFree(MEMREGION_SYSTEM) / 1024), (unsigned long)(linearSpaceFree() / 1024));
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; i++) {
        char path[96];
        snprintf(path, sizeof path, "sdmc:/luma/%s", FILES[i]);
        size_t size = 0;
        unsigned char *data = read_file(path, &size);
        if (!data) continue;
        log_line("state: patch %.27s %u bytes %08lX%s", strchr(FILES[i], '/') + 1, (unsigned)size,
                 (unsigned long)crc32(0, data, size), ips_usable(data, size) ? "" : " BROKEN");
        free(data);
    }
    LumaDumpInfo list[8];
    unsigned count = luma_dump_list(DUMP_DIR, list, 8);
    for (unsigned i = 0; i < count; i++) {
        time_t when = (time_t)list[i].modified;
        struct tm *tm = gmtime(&when);
        if (tm) log_line("state: %.40s from %04d-%02d-%02d %02d:%02d", list[i].filename, tm->tm_year + 1900,
                         tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min);
    }
}

static unsigned char *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    unsigned char *data = n > 0 && n <= MAX_DUMP_BYTES ? malloc(n) : NULL;
    if (data) {
        fseek(f, 0, SEEK_SET);
        if (fread(data, 1, n, f) != (size_t)n) { free(data); data = NULL; }
    }
    fclose(f);
    *size = data ? (size_t)n : 0;
    return data;
}

char *autoreport_prepare(json_t *state, const char *game) {
    free(pending);
    pending = NULL;
    err_ext = 0;
    const char *user = json_string_value(json_object_get(state, "username"));
    const char *token = json_string_value(json_object_get(state, "app_token"));
    if (!user || !token) return NULL;  // no app login yet: the server couldn't tell whose 3DS it is

    json_t *sent = json_load_file(SENT_PATH, 0, NULL);
    if (!json_is_object(sent)) { json_decref(sent); sent = json_object(); }
    json_t *sent_dumps = json_object_get(sent, "dumps");
    if (!json_is_array(sent_dumps)) json_object_set_new(sent, "dumps", sent_dumps = json_array());

    log_state();
    json_t *errors = json_array();
    char *tail = NULL;
    long log_end = read_log((long)json_integer_value(json_object_get(sent, "log_offset")), errors, &tail);

    // the last error screen Badge Arcade showed (no typing it into the lookup)
    u32 ext = game_extdata(game);
    u8 rec[16];
    if (ext && err_file(ext, rec) && !memcmp(rec, "BCER", 4)) {
        u32 type, code;
        memcpy(&type, rec + 4, 4);
        memcpy(&code, rec + 8, 4);
        char line[128];
        snprintf(line, sizeof line, "ERROR_SHOWN origin=badge_arcade type=%lu code=%03lu-%04lu raw=%08lX",
                 (unsigned long)type, (unsigned long)(code / 10000 % 1000), (unsigned long)(code % 10000),
                 (unsigned long)code);
        json_array_append_new(errors, json_string(line));
        log_line("report: Badge Arcade showed %03lu-%04lu", (unsigned long)(code / 10000 % 1000),
                 (unsigned long)(code % 10000));
        err_ext = ext;
    }

    // crash dumps not sent yet (the newest first, three at most a start)
    json_t *dumps = json_array();
    LumaDumpInfo list[15];
    unsigned count = luma_dump_list(DUMP_DIR, list, 15);
    for (unsigned i = 0; i < count; i++) {
        bool known = false;
        size_t k;
        json_t *name;
        json_array_foreach(sent_dumps, k, name)
            if (json_is_string(name) && !strcmp(json_string_value(name), list[i].filename)) { known = true; break; }
        if (known || json_array_size(dumps) >= 3) continue;
        json_array_append_new(sent_dumps, json_string(list[i].filename));  // (too big ones: marked, never sent)
        char path[128];
        snprintf(path, sizeof path, DUMP_DIR "/%.63s", list[i].filename);
        size_t size;
        unsigned char *data = read_file(path, &size);
        char *b64 = data ? base64_of(data, size) : NULL;
        free(data);
        if (b64) json_array_append_new(dumps, json_pack("{s:s, s:s}", "name", list[i].filename, "data", b64));
        free(b64);
    }
    while (json_array_size(sent_dumps) > 64) json_array_remove(sent_dumps, 0);
    json_object_set_new(sent, "log_offset", json_integer(log_end));

    char *body = NULL;
    if (json_array_size(errors) || json_array_size(dumps)) {
        static char cert[600];
        if (!nnid_device_cert(cert, sizeof cert)) cert[0] = 0;
        json_t *report = json_pack("{s:s, s:s, s:I, s:s, s:s, s:O, s:s, s:O}", "username", user, "app_token", token,
                                   "device_id", (json_int_t)nnid_device_id(), "device_cert", cert,
                                   "app_version", APP_VERSION, "errors", errors, "log", tail ? tail : "",
                                   "dumps", dumps);
        body = report ? json_dumps(report, JSON_COMPACT) : NULL;
        json_decref(report);
        if (body) pending = json_dumps(sent, JSON_COMPACT);
        log_line("report: %zu error lines, %zu crash dumps to send", json_array_size(errors), json_array_size(dumps));
    }
    free(tail);
    json_decref(errors);
    json_decref(dumps);
    json_decref(sent);
    return body;
}

void autoreport_commit(void) {
    if (err_ext) err_file(err_ext, NULL);  // reported: cleared, so it never goes twice
    err_ext = 0;
    if (!pending) return;
    FILE *f = fopen(SENT_PATH, "wb");
    if (f) {
        fputs(pending, f);
        fclose(f);
    }
    free(pending);
    pending = NULL;
}
