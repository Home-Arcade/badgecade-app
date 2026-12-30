// BadgeCade updater: downloads the newer BadgeCade app (the app leaves where it is in update.url), then
// replaces the app with it (sdmc:/3ds/BadgeCade/update.cia). The app can't replace itself while it runs (the system
// cancels the install), so it hands over to this little title, which runs while the app is
// closed, installs the new version, and hands back. The new app removes this updater title
// on startup; if installation fails, this title remains available as a recovery path.
#include <3ds.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <malloc.h>
#include <curl/curl.h>
#include <mbedtls/sha256.h>

#define APP_ID 0x000400000BADCA00ULL
#define CHUNK 0x20000
#define URL_FILE "sdmc:/3ds/BadgeCade/update.url"  // left by the app: where the new version is, and its number

// Where the update is kept. The second place is for an SD card with a damaged file at the first one: it can't be opened
// or replaced there, although the rest of the card works
static const char *const PLACES[] = {"sdmc:/3ds/BadgeCade/update.cia", "sdmc:/badgecade-update.cia"};
static const char *update_file = "sdmc:/3ds/BadgeCade/update.cia";
static char part_file[64];

static void logf_(const char *fmt, ...) {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/BadgeCade", 0777);
    FILE *f = fopen("sdmc:/3ds/BadgeCade/log.txt", "ab");
    if (!f) return;
    __builtin_va_list a;
    __builtin_va_start(a, fmt);
    fputs("[updater] ", f);
    vfprintf(f, fmt, a);
    __builtin_va_end(a);
    fputc('\n', f);
    fclose(f);
}

static void page(const char *title, const char *message) {
    consoleClear();
    printf("\x1b[1;33mBadgeCade\x1b[0m updater\n");
    printf("\x1b[33m--------------------------------\x1b[0m\n\n");
    printf("\x1b[1m%s\x1b[0m\n\n%s\n", title, message);
    gfxFlushBuffers();
    gfxSwapBuffers();
}

static void show_progress(u64 done, u64 total) {
    unsigned percent = total ? (unsigned)(done * 100 / total) : 100;
    unsigned filled = percent / 5;
    printf("\r\x1b[33m[");
    for (unsigned i = 0; i < 20; i++) putchar(i < filled ? '#' : '.');
    printf("]\x1b[0m %3u%%  ", percent);
    gfxFlushBuffers();
    gfxSwapBuffers();
}

static void title_version_text(u16 version, char *out, size_t size) {
    snprintf(out, size, "%u.%u.%u", (version >> 10) & 0x3f,
             (version >> 4) & 0x3f, version & 0x0f);
}

static void wait_for_a(void) {
    printf("\n\n\x1b[1;33mPress A or tap the screen to close.\x1b[0m\n");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & (KEY_A | KEY_TOUCH)) break;
        gspWaitForVBlank();
        gfxFlushBuffers();
        gfxSwapBuffers();
    }
}

// ---- the download
static u64 last_shown;
static int on_progress(void *p, curl_off_t total, curl_off_t now, curl_off_t ut, curl_off_t un) {
    u64 t = osGetTime();
    if (total > 0 && t - last_shown > 150) { last_shown = t; show_progress((u64)now, (u64)total); }
    return aptMainLoop() ? 0 : 1;  // the HOME Menu closing us: stop
}

static bool download(const char *url) {
    static u32 *soc;
    if (!soc) soc = memalign(0x1000, 0x100000);
    if (!soc || R_FAILED(socInit(soc, 0x100000))) { logf_("download: no network service"); return false; }
    bool ok = false;
    for (int attempt = 0; attempt < 3 && !ok && aptMainLoop(); attempt++) {
        FILE *f = NULL;
        for (size_t i = 0; i < sizeof PLACES / sizeof *PLACES && !f; i++) {
            update_file = PLACES[i];
            snprintf(part_file, sizeof part_file, "%s.part", update_file);
            f = fopen(part_file, "wb");
            if (!f) { remove(part_file); f = fopen(part_file, "wb"); }
            if (!f) logf_("download: can't write %s (error %d)", part_file, errno);
        }
        if (!f) break;
        static char buffer[0x10000];  // its own buffer: big SD writes, nothing shared (2.1.8's lesson)
        setvbuf(f, buffer, _IOFBF, sizeof buffer);
        CURL *c = curl_easy_init();
        long status = 0;
        curl_off_t expected = -1;
        CURLcode r = CURLE_FAILED_INIT;
        if (c) {
            curl_easy_setopt(c, CURLOPT_URL, url);
            curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, fwrite);
            curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
            curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
            curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);  // (the app does the same: no CA store on a 3DS)
            curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
            curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
            curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
            curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
            curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
            curl_easy_setopt(c, CURLOPT_USERAGENT, "BadgeCadeUpdater");
            curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 0x10000L);
            r = curl_easy_perform(c);
            curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
            curl_easy_getinfo(c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &expected);
            curl_easy_cleanup(c);
        }
        bool written = fclose(f) == 0;
        struct stat st;
        bool whole = stat(part_file, &st) == 0 && (expected <= 0 || (curl_off_t)st.st_size == expected);
        ok = r == CURLE_OK && status == 200 && written && whole;
        logf_("download try %d: curl %d, http %ld, %lld bytes%s", attempt + 1, (int)r, status, (long long)(whole ? st.st_size : -1), ok ? "" : " (again)");
        if (!ok) remove(part_file);
    }
    socExit();
    if (ok) {
        remove(update_file);
        ok = rename(part_file, update_file) == 0;
        if (!ok) logf_("download: can't name it %s (error %d)", update_file, errno);
    }
    return ok;
}

// After a failed install: is the CIA on the SD card still what its own TMD says? (1 = yes, 0 = damaged, -1 = can't tell)
static int cia_file_good(Handle file) {
    u8 head[0x20];
    u32 n = 0;
    if (R_FAILED(FSFILE_Read(file, &n, 0, head, sizeof head)) || n != sizeof head) return -1;
    #define LE32(p) ((u32)(p)[0] | (u32)(p)[1] << 8 | (u32)(p)[2] << 16 | (u32)(p)[3] << 24)
    #define BE32(p) ((u32)(p)[0] << 24 | (u32)(p)[1] << 16 | (u32)(p)[2] << 8 | (u32)(p)[3])
    #define AL(x) (((u64)(x) + 63) & ~(u64)63)
    u32 tmd_size = LE32(head + 16);
    if (tmd_size < 0x200 || tmd_size > 0x10000) return -1;
    u64 tmd_at = AL(LE32(head)) + AL(LE32(head + 8)) + AL(LE32(head + 12)), at = tmd_at + AL(tmd_size);
    u8 *tmd = malloc(tmd_size), *buffer = malloc(CHUNK);
    int good = -1;
    if (!tmd || !buffer || R_FAILED(FSFILE_Read(file, &n, tmd_at, tmd, tmd_size)) || n != tmd_size) goto out;
    u32 sig = BE32(tmd), body = sig == 0x10003 ? 0x240 : sig == 0x10004 ? 0x140 : sig == 0x10005 ? 0x80 : 0;
    if (!body) goto out;
    unsigned count = (unsigned)tmd[body + 0x9E] << 8 | tmd[body + 0x9F];
    u32 records = body + 0xC4 + 64 * 36;
    if (!count || records + (u64)count * 0x30 > tmd_size) goto out;
    good = 1;
    for (unsigned i = 0; i < count && good == 1; i++) {
        const u8 *record = tmd + records + i * 0x30;
        u64 size = (u64)BE32(record + 8) << 32 | BE32(record + 12);
        if (record[7] & 1) { at += size; continue; }  // encrypted: only AM can check it
        mbedtls_sha256_context c;
        mbedtls_sha256_init(&c);
        mbedtls_sha256_starts(&c, 0);
        for (u64 left = size; left;) {
            u32 want = left < CHUNK ? (u32)left : CHUNK;
            if (R_FAILED(FSFILE_Read(file, &n, at + (size - left), buffer, want)) || n != want) { good = -1; break; }
            mbedtls_sha256_update(&c, buffer, want);
            left -= want;
        }
        u8 digest[32];
        mbedtls_sha256_finish(&c, digest);
        mbedtls_sha256_free(&c);
        if (good == 1 && memcmp(digest, record + 16, 32)) good = 0;
        at += size;
    }
out:
    free(tmd);
    free(buffer);
    return good;
}

// copy the CIA into the system's installer, carrying on after partial writes
static bool install_from(Handle file, u64 size, u32 flags, Result *why, u64 *at) {
    Handle cia;
    u64 app_id = APP_ID;
    AM_TitleInfo installed;
    bool replacing = R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &app_id, &installed));
    Result r = replacing ? AM_StartCiaInstallOverwrite(&cia, MEDIATYPE_SD)
                         : AM_StartCiaInstall(MEDIATYPE_SD, &cia);
    logf_("start %s (flags %lu): %08lX", replacing ? "overwrite" : "install", flags, r);
    if (R_FAILED(r)) { *why = r; *at = 0; return false; }
    u8 *buffer = malloc(CHUNK);
    u64 offset = 0;
    bool ok = buffer != NULL;
    if (!ok) *why = 0;
    while (ok && offset < size) {
        u32 read = 0;
        r = FSFILE_Read(file, &read, offset, buffer, CHUNK);
        if (R_FAILED(r) || !read) { *why = r; *at = offset; ok = false; break; }
        for (u32 done = 0; done < read;) {
            u32 written = 0;
            r = FSFILE_Write(cia, &written, offset + done, buffer + done, read - done, flags);
            if (R_FAILED(r) || !written) { *why = r; *at = offset + done; ok = false; break; }
            done += written;
        }
        offset += read;
        if (ok) show_progress(offset, size);
    }
    free(buffer);
    if (!ok) {
        logf_("write failed at %llu: %08lX", *at, *why);
        AM_CancelCIAInstall(cia);
        return false;
    }
    r = AM_FinishCiaInstall(cia);
    logf_("finish install: %08lX", r);
    if (R_FAILED(r)) { *why = r; *at = offset; return false; }
    return true;
}

int main(void) {
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    amInit();
    // the app left where the new version is: download it first
    FILE *uf = fopen(URL_FILE, "r");
    if (uf) {
        char url[256] = "", version[24] = "", message[160];
        if (!fgets(url, sizeof url, uf)) url[0] = 0;
        if (!fgets(version, sizeof version, uf)) version[0] = 0;
        fclose(uf);
        url[strcspn(url, "\r\n")] = 0;
        version[strcspn(version, "\r\n")] = 0;
        snprintf(message, sizeof message, "Downloading BadgeCade %s.\nKeep your 3DS on and near your Wi-Fi.\n\n", version);
        page("Downloading the update", message);
        logf_("downloading %s from %s", version, url);
        curl_global_init(CURL_GLOBAL_DEFAULT);
        bool got = url[0] && download(url);
        curl_global_cleanup();
        remove(URL_FILE);
        if (!got) {
            page("Download didn't work", "Check your internet connection.\nYour BadgeCade app hasn't changed.\nOpen it and pick Update to try again.");
            wait_for_a();
            aptSetChainloader(APP_ID, MEDIATYPE_SD);  // back to BadgeCade
            goto out;
        }
        show_progress(1, 1);
    }
    Handle file;
    Result r = FSUSER_OpenFileDirectly(&file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, update_file + strlen("sdmc:")), FS_OPEN_READ, 0);
    if (R_FAILED(r)) {
        logf_("no update file: %08lX", r);
        page("No update waiting", "Open BadgeCade from the HOME Menu to download an update.");
        wait_for_a();
        goto out;
    }
    AM_TitleEntry info;
    u64 size = 0;
    if (R_FAILED(r = AM_GetCiaFileInfo(MEDIATYPE_SD, &info, file)) || R_FAILED(r = FSFILE_GetSize(file, &size)) || info.titleID != APP_ID) {
        logf_("the update file isn't a good BadgeCade CIA: %08lX", r);
        FSFILE_Close(file);
        page("Update file is damaged", "Open BadgeCade and pick Update to try again.");
        remove(update_file);
        wait_for_a();
        goto out;
    }
    u64 installed_id = APP_ID;
    AM_TitleInfo installed = {0};
    bool replacing = R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &installed_id, &installed));
    if (replacing && info.version <= installed.version) {
        char incoming[20], current[20], message[180];
        title_version_text(info.version, incoming, sizeof incoming);
        title_version_text(installed.version, current, sizeof current);
        snprintf(message, sizeof message,
                 "The system needs a newer package version.\nUpdate: v%s   Installed: v%s\nYour app is still installed; download a fresh update.",
                 incoming, current);
        page("Update is older than installed", message);
        FSFILE_Close(file);
        wait_for_a();
        goto out;
    }
    page("Installing BadgeCade", "Keep your 3DS powered on.\n\n");
    // Overwrite the installed title in place so its HOME Menu entry never disappears.
    // If import fails, AM_CancelCIAInstall leaves the currently installed title untouched.
    Result why = 0;
    u64 at = 0;
    bool ok = install_from(file, size, 0, &why, &at);
    if (!ok) ok = install_from(file, size, FS_WRITE_FLUSH, &why, &at);
    int good = ok ? 1 : cia_file_good(file);
    FSFILE_Close(file);
    if (!ok && good == 0) {
        // the file itself changed after the app checked it: throw it away, the app downloads it again by itself
        logf_("update file damaged on the SD card (content hash): removed, the app downloads it again");
        remove(update_file);
        page("Update paused", "The update download was damaged.\nYour current BadgeCade app is still installed.\nOpen BadgeCade: it downloads the update again.");
        printf("\nCode %08lX at %llu bytes.\n", why, at);
        wait_for_a();
        aptSetChainloader(APP_ID, MEDIATYPE_SD);
        goto out;
    }
    if (!ok) {
        logf_("update file on the SD card is %s; the system refused it", good == 1 ? "intact" : "unreadable");
        page("Update paused", "Your current BadgeCade app is still installed.\nThe update CIA remains on the SD card; retry or install it with FBI.");
        printf("\nCode %08lX at %llu bytes.\n", why, at);
        wait_for_a();
        goto out;
    }
    remove(update_file);
    logf_("updated: ok");
    page("Update complete", "Opening BadgeCade...");
    aptSetChainloader(APP_ID, MEDIATYPE_SD);
out:
    amExit();
    gfxExit();
    return 0;
}
