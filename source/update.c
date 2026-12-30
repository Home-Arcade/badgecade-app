#include <mbedtls/sha256.h>
#include "update.h"
#include "log.h"
#include "net.h"
#include "ui.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "setup.h"

#define UPDATE_DIR "sdmc:/3ds/BadgeCade"
#define UPDATE_FILE UPDATE_DIR "/update.cia"
#define UPDATE_SD_PATH "/3ds/BadgeCade/update.cia"
#define UPDATER_COPY UPDATE_DIR "/updater.cia"
#define UPDATER_SD_PATH "/3ds/BadgeCade/updater.cia"
#define CHUNK 0x20000
#define READY_FILE UPDATE_DIR "/update.ready"  // the version in update.cia, once it's downloaded, checked and the updater is on
#define TRIED_FILE UPDATE_DIR "/update.tried"  // that version was handed to the updater once
#define QUIT_FILE UPDATE_DIR "/update.quit"    // put in on the way out: the new version closes again straight away

static char error_text[200];

const char *update_error(void) { return error_text; }

// copy a CIA into the system's installer; it may take a write in pieces, so carry on from where it stopped
static bool install_from(Handle file, u64 size, u32 flags) {
    Handle cia;
    // Keep an already-installed updater available until its replacement has been
    // accepted by AM. Deleting it first left the app without its recovery helper
    // whenever the new updater install failed.
    u64 updater_id = UPDATER_ID;
    AM_TitleInfo installed;
    bool replacing = R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &updater_id, &installed));
    Result r = replacing ? AM_StartCiaInstallOverwrite(&cia, MEDIATYPE_SD)
                         : AM_StartCiaInstall(MEDIATYPE_SD, &cia);
    log_line("install: start %s (flags %lu) %08lX", replacing ? "overwrite" : "install", flags, r);
    if (R_FAILED(r)) {
        log_result("AM_StartCiaInstall", (u32)r);
        snprintf(error_text, sizeof error_text, "can't start installing (%08lX)", r);
        return false;
    }
    u8 *buffer = malloc(CHUNK);
    if (!buffer) {
        AM_CancelCIAInstall(cia);
        snprintf(error_text, sizeof error_text, "out of memory");
        return false;
    }
    u64 offset = 0, shown = 0;
    bool ok = true;
    while (ok && offset < size) {
        u32 read = 0;
        r = FSFILE_Read(file, &read, offset, buffer, CHUNK);
        if (R_FAILED(r) || !read) {
            log_result("FSFILE_Read", (u32)r);
            snprintf(error_text, sizeof error_text, "can't read the file (%08lX)", r);
            ok = false;
            break;
        }
        for (u32 done = 0; done < read;) {
            u32 written = 0;
            r = FSFILE_Write(cia, &written, offset + done, buffer + done, read - done, flags);
            if (R_FAILED(r) || !written) {
                log_result("FSFILE_Write", (u32)r);
                snprintf(error_text, sizeof error_text, "the system refused it (%08lX at %llu bytes)", r, offset + done);
                log_line("install: write failed %08lX at %llu", r, offset + done);
                ok = false;
                break;
            }
            done += written;
        }
        offset += read;
        if (ok && (offset - shown > 0x40000 || offset == size)) {
            shown = offset;
            ui_progress("Installing...", (double)offset, (double)size, 0);
        }
    }
    free(buffer);
    if (!ok) {
        AM_CancelCIAInstall(cia);
        return false;
    }
    r = AM_FinishCiaInstall(cia);
    log_line("install: finish %08lX", r);
    if (R_FAILED(r)) {
        log_result("AM_FinishCiaInstall", (u32)r);
        snprintf(error_text, sizeof error_text, "couldn't finish installing (%08lX)", r);
        return false;
    }
    return true;
}


static bool open_cia(const char *sd_path, Handle *file, u64 *size, u64 *title) {
    Result r = FSUSER_OpenFileDirectly(file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, sd_path), FS_OPEN_READ, 0);
    if (R_FAILED(r)) {
        snprintf(error_text, sizeof error_text, "can't open the file (%08lX)", r);
        return false;
    }
    AM_TitleEntry info;
    if (R_FAILED(r = AM_GetCiaFileInfo(MEDIATYPE_SD, &info, *file)) || R_FAILED(r = FSFILE_GetSize(*file, size))) {
        FSFILE_Close(*file);
        snprintf(error_text, sizeof error_text, "that isn't a good CIA (%08lX)", r);
        return false;
    }
    *title = info.titleID;
    return true;
}

// the little updater (a separate title, built into this app): installed fresh before every update
static bool install_updater(void) {
    // the updater only changes when its own code does (its version says so): the one already here is fine
    u64 updater_id = UPDATER_ID;
    AM_TitleInfo installed;
    FILE *probe = fopen("romfs:/updater.cia", "rb");
    if (probe && R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &updater_id, &installed))) {
        // the CIA's TMD title version, read straight from the file (no copy to the SD card needed)
        u8 head[0x20];
        u16 version = 0;
        if (fread(head, 1, sizeof head, probe) == sizeof head) {
            u32 header = head[0] | head[1] << 8 | head[2] << 16 | (u32)head[3] << 24;
            u32 cert = head[8] | head[9] << 8 | head[10] << 16 | (u32)head[11] << 24;
            u32 ticket = head[12] | head[13] << 8 | head[14] << 16 | (u32)head[15] << 24;
            long tmd = ((header + 63) & ~63) + ((cert + 63) & ~63) + ((ticket + 63) & ~63);
            u8 sig[4], ver[2];
            if (fseek(probe, tmd, SEEK_SET) == 0 && fread(sig, 1, 4, probe) == 4) {
                u32 type = (u32)sig[0] << 24 | sig[1] << 16 | sig[2] << 8 | sig[3];
                long skip = type == 0x00010000 || type == 0x00010003 ? 0x240 : type == 0x00010001 || type == 0x00010004 ? 0x140 : 0x80;
                if (fseek(probe, tmd + skip + 0x9c, SEEK_SET) == 0 && fread(ver, 1, 2, probe) == 2) version = ver[0] << 8 | ver[1];
            }
        }
        log_line("updater: installed v%u, mine v%u", installed.version, version);
        if (version && installed.version == version) {
            fclose(probe);
            return true;
        }
    }
    if (probe) fclose(probe);
    mkdir("sdmc:/3ds", 0777);
    mkdir(UPDATE_DIR, 0777);
    FILE *in = fopen("romfs:/updater.cia", "rb");
    FILE *out = in ? fopen(UPDATER_COPY, "wb") : NULL;
    if (!in || !out) {
        if (in) fclose(in);
        snprintf(error_text, sizeof error_text, "can't unpack the updater");
        return false;
    }
    char buffer[0x4000];
    size_t n;
    bool copied = true;
    while ((n = fread(buffer, 1, sizeof buffer, in)) > 0) {
        if (fwrite(buffer, 1, n, out) != n) {
            copied = false;
            break;
        }
    }
    if (ferror(in)) copied = false;
    if (fclose(in) != 0) copied = false;
    if (fclose(out) != 0) copied = false;
    if (!copied) {
        remove(UPDATER_COPY);
        snprintf(error_text, sizeof error_text, "couldn't copy the updater to the SD card");
        return false;
    }
    Handle file;
    u64 size, title;
    if (!open_cia(UPDATER_SD_PATH, &file, &size, &title)) {
        remove(UPDATER_COPY);
        return false;
    }
    if (title != UPDATER_ID) {
        FSFILE_Close(file);
        remove(UPDATER_COPY);
        snprintf(error_text, sizeof error_text, "the updater file is wrong");
        return false;
    }
    bool ok = install_from(file, size, 0) || install_from(file, size, FS_WRITE_FLUSH);
    FSFILE_Close(file);
    remove(UPDATER_COPY);
    return ok;
}

// Every content in the downloaded CIA must match the SHA-256 in its own TMD. AM checks that only at the very end
// of each content, inside the updater, after the app has already closed (2.0.x consoles: "write failed at 4718592:
// D8E0806A", over and over). Checking here means a damaged download is thrown away and fetched again instead.
static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u64 be64(const u8 *p) { return (u64)be32(p) << 32 | be32(p + 4); }
static u32 le32(const u8 *p) { return (u32)p[3] << 24 | (u32)p[2] << 16 | (u32)p[1] << 8 | p[0]; }
#define ALIGN64(x) (((x) + 63) & ~(u64)63)

static bool cia_contents_match(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(error_text, sizeof error_text, "can't read the download"); return false; }
    u8 head[0x20];
    bool ok = false;
    u8 *tmd = NULL, *buffer = NULL;
    if (fread(head, 1, sizeof head, f) != sizeof head) goto out;
    u64 header = le32(head), certs = le32(head + 8), ticket = le32(head + 12), tmd_size = le32(head + 16);
    if (tmd_size < 0x200 || tmd_size > 0x10000) goto out;
    u64 tmd_at = ALIGN64(header) + ALIGN64(certs) + ALIGN64(ticket);
    u64 content_at = tmd_at + ALIGN64(tmd_size);
    tmd = malloc(tmd_size);
    buffer = malloc(0x8000);
    if (!tmd || !buffer || fseek(f, (long)tmd_at, SEEK_SET) != 0 || fread(tmd, 1, tmd_size, f) != tmd_size) goto out;
    u32 sig = be32(tmd);
    u32 body = sig == 0x10003 ? 0x240 : sig == 0x10004 ? 0x140 : sig == 0x10005 ? 0x80 : 0;
    if (!body) goto out;
    unsigned count = (unsigned)tmd[body + 0x9E] << 8 | tmd[body + 0x9F];
    u32 records = body + 0xC4 + 64 * 36;
    if (!count || records + (u64)count * 0x30 > tmd_size) goto out;
    u64 at = content_at;
    for (unsigned i = 0; i < count; i++) {
        const u8 *record = tmd + records + i * 0x30;
        u16 type = (u16)(record[6] << 8 | record[7]);
        u64 size = be64(record + 8);
        if (type & 1) { at += size; continue; }  // (encrypted: AM checks it; ours never are)
        if (fseek(f, (long)at, SEEK_SET) != 0) goto out;
        mbedtls_sha256_context context;
        mbedtls_sha256_init(&context);
        mbedtls_sha256_starts(&context, 0);
        u64 left = size;
        while (left) {
            size_t want = left < 0x8000 ? (size_t)left : 0x8000;
            if (fread(buffer, 1, want, f) != want) { mbedtls_sha256_free(&context); goto out; }
            mbedtls_sha256_update(&context, buffer, want);
            left -= want;
        }
        u8 digest[32];
        mbedtls_sha256_finish(&context, digest);
        mbedtls_sha256_free(&context);
        if (memcmp(digest, record + 16, 32)) {
            snprintf(error_text, sizeof error_text, "the download was damaged (content %u)", i);
            log_line("update: content %u of the download doesn't match its hash", i);
            free(tmd); free(buffer); fclose(f);
            return false;
        }
        at += size;
    }
    ok = true;
out:
    if (!ok && !error_text[0]) snprintf(error_text, sizeof error_text, "can't check the download");
    free(tmd);
    free(buffer);
    fclose(f);
    return ok;
}

bool update_prepare(const char *url) {
    mkdir("sdmc:/3ds", 0777);
    mkdir(UPDATE_DIR, 0777);
    // 1. the whole file first; nothing on the 3DS is touched until it's all here and checked
    ui_work_steps(2);
    for (int attempt = 0;; attempt++) {
        if (!net_download(url, UPDATE_FILE, "Downloading the new BadgeCade app...")) {
            snprintf(error_text, sizeof error_text, "download failed (%s)", net_error());
            return false;
        }
        error_text[0] = 0;
        if (cia_contents_match(UPDATE_FILE)) break;
        remove(UPDATE_FILE);
        if (attempt == 1) return false;  // (error_text says why)
    }
    ui_work_tick();
    Handle file;
    u64 size, title;
    if (!open_cia(UPDATE_SD_PATH, &file, &size, &title)) {
        remove(UPDATE_FILE);
        return false;
    }
    FSFILE_Close(file);
    if (title != TITLE_ID) {
        snprintf(error_text, sizeof error_text, "the downloaded file is for a different app");
        remove(UPDATE_FILE);
        return false;
    }
    log_line("update: downloaded %llu bytes, a good CIA", size);
    // 2. the updater does the replacing while this app is closed
    if (!install_updater()) return false;
    ui_work_tick();
    return true;
}

static bool read_word(const char *path, char *out, size_t size) {
    if (!out || size < 2) return false;
    FILE *f = fopen(path, "rb");
    if (!f) {
        char backup[300];
        if (snprintf(backup, sizeof backup, "%.260s.backup", path) >= (int)sizeof backup ||
            rename(backup, path) != 0) return false;
        f = fopen(path, "rb");
        if (!f) return false;
    }
    size_t n = fread(out, 1, size - 1, f);
    int extra = n == size - 1 ? fgetc(f) : EOF;
    bool ok = !ferror(f) && extra == EOF;
    if (fclose(f) != 0) ok = false;
    if (!ok) { out[0] = 0; return false; }
    out[n] = 0;
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) out[--n] = 0;
    return n > 0;
}

static bool write_word(const char *path, const char *word) {
    char temp[300], backup[300];
    if (snprintf(temp, sizeof temp, "%.270s.tmp", path) >= (int)sizeof temp ||
        snprintf(backup, sizeof backup, "%.260s.backup", path) >= (int)sizeof backup) return false;
    FILE *f = fopen(temp, "wb");
    if (!f) return false;
    size_t length = strlen(word);
    bool ok = fwrite(word, 1, length, f) == length;
    if (fflush(f) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok) { remove(temp); return false; }

    struct stat st;
    bool had_old = stat(path, &st) == 0;
    if (!had_old && stat(backup, &st) == 0 && rename(backup, path) == 0) had_old = true;
    if (had_old) {
        remove(backup);
        if (rename(path, backup) != 0) { remove(temp); return false; }
    }
    if (rename(temp, path) != 0) {
        if (had_old) rename(backup, path);
        remove(temp);
        return false;
    }
    if (had_old) remove(backup);
    return true;
}

#define URL_FILE UPDATE_DIR "/update.url"  // for the updater: where the new app is, and its version

bool update_start(const char *url, const char *version) {
    mkdir("sdmc:/3ds", 0777);
    mkdir(UPDATE_DIR, 0777);
    remove(UPDATE_FILE);  // nothing half-done from before: the updater downloads it fresh
    remove(READY_FILE);
    remove(TRIED_FILE);
    ui_top("Getting the updater ready...", "Just a sec!");
    if (!install_updater()) return false;
    FILE *f = fopen(URL_FILE, "w");
    if (!f) { snprintf(error_text, sizeof error_text, "couldn't write to the SD card"); return false; }
    bool ok = fprintf(f, "%s\n%s\n", url, version) > 0;
    ok = fclose(f) == 0 && ok;
    if (!ok) { remove(URL_FILE); snprintf(error_text, sizeof error_text, "couldn't write to the SD card"); return false; }
    log_line("update: %s goes to the updater to download and install", version);
    update_handover();
    return true;
}

void update_mark_ready(const char *version) {
    if (!version || !*version || strlen(version) >= 24) {
        log_line("update: refusing an invalid ready-version marker");
        return;
    }
    if (!write_word(READY_FILE, version)) log_line("update: couldn't safely save ready-version marker");
}

bool update_ready_version(char *out, size_t size) {
    return update_waiting() && read_word(READY_FILE, out, size);
}

bool update_waiting(void) {
    char ready[24], tried[24];
    struct stat st;
    if (!read_word(READY_FILE, ready, sizeof ready) || stat(UPDATE_FILE, &st) != 0 || version_compare(ready, APP_VERSION) <= 0) {
        // nothing ready, or this is that version already (the updater removes update.cia once it's in)
        remove(READY_FILE);
        remove(TRIED_FILE);
        return false;
    }
    if (read_word(TRIED_FILE, tried, sizeof tried) && !strcmp(tried, ready)) {
        // the updater couldn't put it in last time: a fresh download, not the same attempt at every start
        log_line("update: %s didn't go in last time, it will download again", ready);
        remove(TRIED_FILE);
        remove(READY_FILE);
        remove(UPDATE_FILE);
        return false;
    }
    return true;
}

void update_handover_ready(bool quit_after) {
    char ready[24] = "";
    read_word(READY_FILE, ready, sizeof ready);
    // the file was checked when it came down, but it sits on the SD card until now: check it again, so the updater
    // never gets a CIA that changed since
    if (ready[0] && !cia_contents_match(UPDATE_FILE)) {
        log_line("update: %s changed on the SD card since it was checked; it downloads again", ready);
        remove(READY_FILE);
        remove(TRIED_FILE);
        remove(UPDATE_FILE);
        return;
    }
    if (!ready[0] || !write_word(TRIED_FILE, ready)) {
        log_line("update: couldn't safely save handover marker; refusing handover");
        return;
    }
    if (quit_after) {
        if (!write_word(QUIT_FILE, ready)) {
            log_line("update: couldn't safely save quit marker; refusing handover");
            return;
        }
    } else {
        remove(QUIT_FILE);
    }
    log_line("update: %s goes in now%s", ready, quit_after ? " (on the way out)" : "");
    update_handover();
}

bool update_quit_after(void) {
    char version[24];
    bool quit = read_word(QUIT_FILE, version, sizeof version) && !strcmp(version, APP_VERSION);
    remove(QUIT_FILE);
    return quit;
}

void update_handover(void) {
    log_line("update: handing over to the updater");
    aptSetChainloader(UPDATER_ID, MEDIATYPE_SD);
}

bool update_remove_self(void) {
    AM_DeleteTitle(MEDIATYPE_SD, UPDATER_ID);
    Result r = AM_DeleteTitle(MEDIATYPE_SD, TITLE_ID);
    if (R_FAILED(r)) snprintf(error_text, sizeof error_text, "couldn't remove the app (%08lX)", r);
    return R_SUCCEEDED(r);
}

void update_cleanup_updater(void) {
    u64 id = UPDATER_ID;
    AM_TitleInfo info;
    Result r = AM_GetTitleInfo(MEDIATYPE_SD, 1, &id, &info);
    if (R_FAILED(r) || info.titleID != UPDATER_ID) return;
    r = AM_DeleteTitle(MEDIATYPE_SD, UPDATER_ID);
    log_line("updater cleanup: %08lX", r);
}
