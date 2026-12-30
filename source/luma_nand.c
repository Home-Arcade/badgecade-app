// Luma started from CTRNAND keeps its settings and patches in nand:/rw/luma (Luma3DS arm9 fs.c switchToMainDir,
// sysmodules/loader patcher.c openLumaFile: ARCHIVE_NAND_RW when !isSdMode). Everything BadgeCade puts on the SD card
// under /luma was invisible on such a 3DS: no proxyless patches, no paid plays, no Miiverse patch, game patching never
// on ("luma: started without the settings (file: on)" at every start; a player's 3DS, Discord).
#include "luma_nand.h"
#include "luma_bin.h"
#include "luma_old.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "log.h"
#include "sys.h"

// ARCHIVE_NAND_RW starts inside nand:/rw, so nand:/rw/luma is "/luma" there (Luma's own loader opens "/luma/..." and
// "/sys/SecureInfo_C" in it). Until 3.1.15 BadgeCade used "/rw/luma": Luma never saw its patches, and its settings
// were never found.
#define NAND_LUMA "/luma"
#define WRONG_LUMA "/rw/luma"
#define FILES_STATE "nand_luma_files"  // the files put on NAND ("nand_luma": the ones in the wrong folder)
#define KEPT ".badgecade-kept"         // a player's own file that was at the same place
#define ACCOUNT "0004013000003802"
#define MAX_FILE (8u << 20)

bool luma_nand_mode(void) {
    s64 sd_mode = 1;
    if (R_FAILED(svcGetSystemInfo(&sd_mode, 0x10000, 0x203))) return false;  // an old Luma that doesn't say: SD
    if (sd_mode != 0) return false;
    // Luma 10+ also gives the path it was started from (UTF-16, 8 bytes at a time from 0x400): "nand..." here.
    s64 path = 0;
    if (R_SUCCEEDED(svcGetSystemInfo(&path, 0x10000, 0x400))) {
        const u8 *b = (const u8 *)&path;
        if (b[0] && !(b[0] == 'n' && b[2] == 'a')) return false;  // a path that isn't on NAND: trust the SD card
    }
    return true;
}

static bool nand_open(FS_Archive *arch) {
    Result r = FSUSER_OpenArchive(arch, ARCHIVE_NAND_RW, fsMakePath(PATH_EMPTY, ""));
    if (R_FAILED(r)) log_result("luma nand: open CTRNAND", (u32)r);
    return R_SUCCEEDED(r);
}

// whole file into memory; NULL when it isn't there (or is too big)
static u8 *nand_read(FS_Archive arch, const char *path, u32 *size) {
    Handle f;
    if (R_FAILED(FSUSER_OpenFile(&f, arch, fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0))) return NULL;
    u64 length = 0;
    u8 *data = NULL;
    u32 got = 0;
    if (R_SUCCEEDED(FSFILE_GetSize(f, &length)) && length <= MAX_FILE && (data = calloc(1, length ? length : 1))) {
        if (length && (R_FAILED(FSFILE_Read(f, &got, 0, data, (u32)length)) || got != length)) {
            free(data);
            data = NULL;
        }
    }
    FSFILE_Close(f);
    if (data) *size = (u32)length;
    return data;
}

static void nand_make_parents(FS_Archive arch, const char *path) {
    char dir[300];
    snprintf(dir, sizeof dir, "%s", path);
    for (char *p = dir + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        FSUSER_CreateDirectory(arch, fsMakePath(PATH_ASCII, dir), 0);  // already there: fine
        *p = '/';
    }
}

static bool nand_write(FS_Archive arch, const char *path, const u8 *data, u32 size) {
    nand_make_parents(arch, path);
    FSUSER_DeleteFile(arch, fsMakePath(PATH_ASCII, path));
    Result r = FSUSER_CreateFile(arch, fsMakePath(PATH_ASCII, path), 0, size);
    Handle f;
    if (R_SUCCEEDED(r)) r = FSUSER_OpenFile(&f, arch, fsMakePath(PATH_ASCII, path), FS_OPEN_WRITE, 0);
    if (R_FAILED(r)) {
        log_result("luma nand: create file", (u32)r);
        return false;
    }
    u32 wrote = 0;
    r = size ? FSFILE_Write(f, &wrote, 0, data, size, FS_WRITE_FLUSH) : 0;
    FSFILE_Close(f);
    if (R_FAILED(r) || wrote != size) {
        log_result("luma nand: write file", (u32)r);
        FSUSER_DeleteFile(arch, fsMakePath(PATH_ASCII, path));  // never leave half a patch behind
        return false;
    }
    return true;
}

static u8 *sd_read(const char *sd_path, u32 *size) {
    FILE *f = fopen(sd_path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long length = ftell(f);
    fseek(f, 0, SEEK_SET);
    u8 *data = length >= 0 && (unsigned long)length <= MAX_FILE ? calloc(1, length ? length : 1) : NULL;
    if (data && length && fread(data, 1, length, f) != (size_t)length) {
        free(data);
        data = NULL;
    }
    fclose(f);
    if (data) *size = (u32)length;
    return data;
}

static bool ours(const char *path) {
    return path && (!strncmp(path, "/luma/titles/", 13) || !strncmp(path, "/luma/sysmodules/", 17)) && !strstr(path, "..");
}

// every /luma/titles and /luma/sysmodules path the manifest's fixes put on or take off
static json_t *manifest_paths(json_t *manifest) {
    json_t *paths = json_object();
    size_t i, j;
    json_t *fix, *step;
    static const char *const lists[] = {"install", "remove"}, *const keys[] = {"path", "to", "from"};
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix)
        for (size_t l = 0; l < 2; l++)
            json_array_foreach(json_object_get(fix, lists[l]), j, step)
                for (size_t k = 0; k < 3; k++) {
                    const char *p = json_string_value(json_object_get(step, keys[k]));
                    if (ours(p)) json_object_set_new(paths, p, json_true());
                }
    return paths;
}

static bool nand_exists(FS_Archive arch, const char *path) {
    Handle f;
    if (R_FAILED(FSUSER_OpenFile(&f, arch, fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0))) return false;
    FSFILE_Close(f);
    return true;
}

// The copies earlier versions put in nand:/rw/rw/luma, and the folders they made there (only empty ones go)
static void clear_wrong_folder(FS_Archive arch, json_t *state) {
    json_t *old = json_object_get(state, "nand_luma"), *v;
    if (!old) return;
    const char *p;
    void *next;
    int cleared = 0, left = 0;
    json_object_foreach_safe(old, next, p, v) {
        char path[320];
        snprintf(path, sizeof path, WRONG_LUMA "%s", ours(p) ? p + strlen("/luma") : "/");
        if (ours(p)) FSUSER_DeleteFile(arch, fsMakePath(PATH_ASCII, path));
        if (ours(p) && nand_exists(arch, path)) { left++; continue; }
        cleared++;
        for (char *cut; ours(p) && (cut = strrchr(path, '/')) && cut != path;) {
            *cut = 0;
            if (R_FAILED(FSUSER_DeleteDirectory(arch, fsMakePath(PATH_ASCII, path)))) break;
        }
        json_object_del(old, p);
    }
    log_line("luma nand: %d copies in the wrong folder taken off, %d left", cleared, left);
    if (!left) json_object_del(state, "nand_luma");
}

// gcc's analyzer loses track of nand_read's calloc (always zero-filled, then read whole) and flags the copy below
#pragma GCC diagnostic ignored "-Wanalyzer-use-of-uninitialized-value"
// Luma 10-12 keep their settings in a binary config.bin (luma_bin.h): game patching on there.
static bool sync_settings_bin(FS_Archive arch, bool external, u32 running, bool *changed) {
    static const char *bin = NAND_LUMA "/config.bin", *backup = NAND_LUMA "/config.bin.badgecade-backup";
    u32 size = 0;
    u8 *raw = nand_read(arch, bin, &size);
    if (!raw || !size) {
        free(raw);
        log_line("luma nand: no %s (Luma makes it the first time its settings are saved)", bin);
        return false;
    }
    u8 *data = calloc(1, size);
    if (!data) { free(raw); return false; }
    memcpy(data, raw, size);
    bool bin_changed = false, external_changed = false;
    bool ok = luma_bin_set(data, size, running, LUMA_BIN_PATCHING_BIT, &bin_changed);
    // (the settings word in data has the first bit on by now)
    if (ok && external)
        ok = luma_bin_set(data, size, running | 1u << LUMA_BIN_PATCHING_BIT, LUMA_BIN_EXTERNAL_BIT, &external_changed);
    bin_changed = bin_changed || external_changed;
    if (!ok) log_line("luma nand: %s isn't the settings this Luma started with; left as it was", bin);
    if (ok && bin_changed) {
        u32 had = 0;
        u8 *old_backup = nand_read(arch, backup, &had);
        if (old_backup) free(old_backup);
        else nand_write(arch, backup, raw, size);
        ok = nand_write(arch, bin, data, size);
        if (ok) *changed = true;
        else nand_write(arch, bin, raw, size);
    }
    free(data);
    free(raw);
    return ok;
}

static bool sync_settings(FS_Archive arch, bool external, u8 luma_major, u32 running, bool *changed) {
    static const char *ini = NAND_LUMA "/config.ini", *backup = NAND_LUMA "/config.ini.badgecade-backup";
    if (luma_major && luma_major < 13) return sync_settings_bin(arch, external, running, changed);
    u32 size = 0;
    u8 *raw = nand_read(arch, ini, &size);
    if (!raw || !size) {
        free(raw);
        log_line("luma nand: no %s (Luma makes it the first time its settings are saved)", ini);
        return false;
    }
    char *text = calloc(1, size + 1);
    if (!text) { free(raw); return false; }
    memcpy(text, raw, size);
    bool ok = sys_ini_set(&text, "enable_game_patching", 1);
    if (ok && external) ok = sys_ini_set(&text, "enable_external_firm_and_modules", 1);
    if (ok && (strlen(text) != size || memcmp(text, raw, size))) {
        u32 had = 0;
        u8 *old_backup = nand_read(arch, backup, &had);
        if (old_backup) free(old_backup);  // an earlier backup is the one with the player's own settings: keep it
        else nand_write(arch, backup, raw, size);
        ok = nand_write(arch, ini, (const u8 *)text, strlen(text));
        if (ok) *changed = true;
        else nand_write(arch, ini, raw, size);  // put theirs back
    }
    free(text);
    free(raw);
    return ok;
}

LumaNandResult luma_nand_sync(json_t *manifest, json_t *state, bool sd_external, u8 luma_major, u32 running) {
    LumaNandResult res = {0};
    FS_Archive arch;
    if (!nand_open(&arch)) return res;
    clear_wrong_folder(arch, state);
    json_t *mine = json_object_get(state, FILES_STATE);
    if (!json_is_object(mine)) {
        mine = json_object();
        json_object_set_new(state, FILES_STATE, mine);
    }
    bool external = sd_external;
    json_t *paths = manifest_paths(manifest);
    // the ones put on NAND earlier, even if a newer setup.json no longer names them
    const char *p;
    json_t *v;
    json_object_foreach(mine, p, v) json_object_set_new(paths, p, json_true());
    json_object_foreach(json_object_get(state, LUMA_OLD_STATE), p, v) json_object_set_new(paths, p, json_true());
    json_object_foreach(paths, p, v) {
        char sd_path[320], nand_path[320], kept[340];
        snprintf(sd_path, sizeof sd_path, "sdmc:%s", p);
        snprintf(nand_path, sizeof nand_path, NAND_LUMA "%s", p + strlen("/luma"));
        snprintf(kept, sizeof kept, "%s" KEPT, nand_path);
        bool system = !strncmp(p, "/luma/sysmodules/", 17) || !strncmp(p, "/luma/titles/00040130", 21);
        u32 sd_size = 0, nand_size = 0;
        u8 *sd = sd_read(sd_path, &sd_size);
        if (!sd) {
            if (json_object_get(mine, p)) {  // BadgeCade put it there and took it off the SD card since
                if (R_SUCCEEDED(FSUSER_DeleteFile(arch, fsMakePath(PATH_ASCII, nand_path)))) res.removed++;
                u32 own_size = 0;
                u8 *own = nand_read(arch, kept, &own_size);  // the player's own one goes back
                if (own && nand_write(arch, nand_path, own, own_size)) FSUSER_DeleteFile(arch, fsMakePath(PATH_ASCII, kept));
                free(own);
                json_object_del(mine, p);
                if (system) res.needs_restart = true;
            }
            continue;
        }
        u8 *nand = nand_read(arch, nand_path, &nand_size);
        // system module patches (sign-in, HTTPS) only load with external modules on (Luma 13: main.c luma_external_fix)
        if (system) external = true;
        bool same = nand && nand_size == sd_size && !memcmp(nand, sd, sd_size);
        // a file there that isn't ours is the player's: kept, never written over without a copy
        bool safe = same || !nand || json_object_get(mine, p) || nand_exists(arch, kept) || nand_write(arch, kept, nand, nand_size);
        free(nand);
        if (!same) {
            if (safe && nand_write(arch, nand_path, sd, sd_size)) {
                res.copied++;
                if (strstr(p, ACCOUNT) && !json_object_get(mine, p)) res.account_new = true;
                json_object_set_new(mine, p, json_true());
                if (system) res.needs_restart = true;
            } else {
                res.failed++;
            }
        } else if (!json_object_get(mine, p)) {
            json_object_set_new(mine, p, json_true());  // the same patch is there already
        }
        free(sd);
    }
    json_decref(paths);
    if (manifest && !sync_settings(arch, external, luma_major, running, &res.settings_changed)) res.failed++;
    if (res.settings_changed) res.needs_restart = true;
    FSUSER_CloseArchive(arch);
    log_line("luma nand: Luma runs from CTRNAND; %d file(s) put on, %d taken off, %d failed, settings %s",
             res.copied, res.removed, res.failed, res.settings_changed ? "changed" : "as they were");
    return res;
}
