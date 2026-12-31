#include "setup.h"
#include "ips.h"
#include "net.h"
#include "ui.h"
#include "log.h"
#include "sl_core.h"
#include <ctype.h>
#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>

static char error_text[320];
const char *setup_error(void) { return error_text; }

json_t *setup_manifest_keep(char **body_out, size_t *size_out) {
    size_t size;
    char *body = net_get(MANIFEST_URL, &size, NULL);
    if (!body) {
        snprintf(error_text, sizeof error_text, "couldn't reach badgecade.com (%s)", net_error());
        return NULL;
    }
    json_error_t err;
    json_t *manifest = json_loadb(body, size, 0, &err);
    if (!manifest) snprintf(error_text, sizeof error_text, "badgecade.com sent something odd (%s)", err.text);
    if (manifest && body_out) {
        *body_out = body;
        *size_out = size;
    } else {
        free(body);
    }
    return manifest;
}

json_t *setup_manifest(void) { return setup_manifest_keep(NULL, NULL); }

static const char *str(json_t *obj, const char *key) {
    json_t *v = json_object_get(obj, key);
    return json_is_string(v) ? json_string_value(v) : NULL;
}

bool setup_applies(json_t *fix, const SysInfo *info) {
    json_t *when = json_object_get(fix, "when");
    if (!json_is_object(when)) return true;
    const char *s;
    if ((s = str(when, "exists")) && !sys_exists(s)) return false;
    if ((s = str(when, "not_exists")) && sys_exists(s)) return false;
    if ((s = str(when, "style_not")) && !strcmp(s, sys_exists(STYLE_SD_PATH) ? "original" : "badgecade")) return false;
    if ((s = str(when, "game")) && !str(when, "has_game") && (!info->game || strcmp(s, info->game))) return false;
    // any Badge Arcade on this 3DS, also a second one from another region: without its region fix that one crashed (13
    // dumps of the European game on Japanese and Taiwanese 3DS consoles, 2026-12). Apps before 3.1.6 don't know this
    // condition and would put the fix on every 3DS, so a fix with it always has "game" too: they go by that one.
    if ((s = str(when, "has_game")) && !info->has_game[!strcmp(s, "USA") ? 0 : !strcmp(s, "EUR") ? 1 : 2]) return false;
    if ((s = str(when, "console_not")) && !strcmp(s, info->region)) return false;
    if ((s = str(when, "language")) && strcmp(s, info->language)) return false;
    json_t *not_languages = json_object_get(when, "language_not");
    size_t i;
    json_t *v;
    json_array_foreach(not_languages, i, v)
        if (json_is_string(v) && !strcmp(json_string_value(v), info->language)) return false;
    if ((s = str(when, "home"))) {
        char mine[17];
        snprintf(mine, sizeof mine, "%016llX", info->home_title);
        if (strcasecmp(s, mine)) return false;
    }
    // a code patch only fits one version of the game's update (title version, e.g. 5136 = 1.3.1)
    json_t *gu = json_object_get(when, "game_update");
    if (json_is_integer(gu) && json_integer_value(gu) != info->game_update) return false;
    json_t *hv = json_object_get(when, "home_version");
    if (json_is_integer(hv) && json_integer_value(hv) != info->home_version) return false;
    json_t *nv = json_object_get(when, "nim_version");
    if (json_is_integer(nv) && json_integer_value(nv) != info->nim_version) return false;
    json_t *av = json_object_get(when, "act_version");
    if (json_is_integer(av) && json_integer_value(av) != info->act_version) return false;
    json_t *bv = json_object_get(when, "boss_version");
    if (json_is_integer(bv) && json_integer_value(bv) != info->boss_version) return false;
    return true;
}

static void make_parents(const char *path) {
    char dir[300];
    snprintf(dir, sizeof dir, "%s", path);
    for (char *p = dir + 6; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(dir, 0777);
            *p = '/';
        }
}

static bool sd(const char *in, char *out, size_t size) {
    if (!in || in[0] != '/' || strstr(in, "..") || !out || !size) return false;
    int n = snprintf(out, size, "sdmc:%s", in);
    return n > 0 && (size_t)n < size;
}

// Replace files on the SD card without throwing away the last known-good copy.
// FAT rename cannot reliably replace an existing destination, so keep a recoverable backup.
static bool replace_file(const char *temp, const char *path) {
    char backup[340];
    if (snprintf(backup, sizeof backup, "%.300s.badgecade-backup", path) >= (int)sizeof backup)
        return false;

    struct stat st;
    bool have_path = stat(path, &st) == 0;
    bool have_backup = stat(backup, &st) == 0;
    // A previous run may have stopped after moving the original aside.
    if (!have_path && have_backup) {
        if (rename(backup, path) != 0) return false;
        have_path = true;
        have_backup = false;
    }
    if (have_path) {
        // Do not delete the only recoverable copy until the new file is in place.
        if (have_backup && remove(backup) != 0) return false;
        if (rename(path, backup) != 0) return false;
    }
    if (rename(temp, path) != 0) {
        if (have_path) rename(backup, path);
        return false;
    }
    if (have_path) remove(backup);
    return true;
}

// "records": [{"addr": 107760, "data": "00207047"}] from the manifest
static int ips_records(json_t *step, IpsRecord *records, unsigned char *bytes, int max_records, size_t max_bytes) {
    json_t *list = json_object_get(step, "records"), *item;
    size_t i, used = 0;
    int count = 0;
    json_array_foreach(list, i, item) {
        const char *hex = str(item, "data");
        json_t *addr = json_object_get(item, "addr");
        size_t size = hex ? strlen(hex) / 2 : 0;
        if (!size || !json_is_integer(addr) || count == max_records || used + size > max_bytes) return -1;
        for (size_t k = 0; k < size; k++) {
            unsigned value;
            if (sscanf(hex + k * 2, "%2x", &value) != 1) return -1;
            bytes[used + k] = value;
        }
        records[count++] = (IpsRecord){(unsigned)json_integer_value(addr), bytes + used, size};
        used += size;
    }
    return count;
}

// a patch that shares its file with whatever else is in it (a HOME Menu battery patch, NetPass, Nimbus)
static bool ips_step(json_t *step, const char *path, bool add) {
    IpsRecord records[16];
    unsigned char bytes[512];
    int count = ips_records(step, records, bytes, 16, sizeof bytes);
    if (count <= 0) {
        snprintf(error_text, sizeof error_text, "a patch in setup.json is broken");
        return false;
    }
    return setup_ips_change(path, records, count, add);
}

bool setup_ips_change(const char *path, const IpsRecord *records, int count, bool add) {
    unsigned char *file = NULL;
    size_t size = 0;
    FILE *in = fopen(path, "rb");
    if (in) {
        bool read_ok = fseek(in, 0, SEEK_END) == 0;
        long length = read_ok ? ftell(in) : -1;
        if (length < 0 || fseek(in, 0, SEEK_SET) != 0) read_ok = false;
        if (read_ok && length > 0) {
            file = malloc((size_t)length);
            if (!file || fread(file, 1, (size_t)length, in) != (size_t)length) read_ok = false;
            else size = (size_t)length;
        }
        if (fclose(in) != 0) read_ok = false;
        if (!read_ok) {
            free(file);
            snprintf(error_text, sizeof error_text, "couldn't safely read %.220s", path);
            return false;
        }
    } else if (errno != ENOENT) {
        snprintf(error_text, sizeof error_text, "couldn't open %.220s", path);
        return false;
    }
    unsigned char *out = NULL;
    size_t out_size = 0;
    bool ok = add ? ips_add(file, size, records, count, &out, &out_size)
                  : ips_remove(file, size, records, count, &out, &out_size);
    if (!ok && size && !ips_usable(file, size)) {
        // cut short or not a patch at all: Luma stops the title from opening because of it. Kept under another name.
        char broken[320];
        snprintf(broken, sizeof broken, "%.300s.broken", path);
        remove(broken);
        if (rename(path, broken) == 0) {
            log_line("setup: %s was a broken patch file (%u bytes), kept as .broken", path, (unsigned)size);
            ok = add ? ips_add(NULL, 0, records, count, &out, &out_size) : true;
        }
    }
    free(file);
    if (!ok) {  // not ours to touch: someone's file we can't read
        snprintf(error_text, sizeof error_text, "%.280s isn't a patch file I can read", path);
        return false;
    }
    char temp[320];
    if (snprintf(temp, sizeof temp, "%.300s.new", path) >= (int)sizeof temp) {
        free(out);
        snprintf(error_text, sizeof error_text, "patch path is too long");
        return false;
    }
    if (out_size) {
        FS_Archive archive;
        u64 free_bytes = 0;
        Result space_result = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
        if (R_SUCCEEDED(space_result)) {
            space_result = FSUSER_GetFreeBytes(&free_bytes, archive);
            FSUSER_CloseArchive(archive);
        }
        if (R_SUCCEEDED(space_result) && free_bytes < out_size + 4096) {
            free(out);
            snprintf(error_text, sizeof error_text, "not enough free space on the SD card to update this patch");
            return false;
        }
        make_parents(path);
        FILE *f = fopen(temp, "wb");
        ok = f && fwrite(out, 1, out_size, f) == out_size;
        if (f) ok = fclose(f) == 0 && ok;
        if (ok) ok = replace_file(temp, path);
        if (!ok) {
            remove(temp);
            snprintf(error_text, sizeof error_text, "couldn't safely write %.240s", path);
        }
    } else {
        if (remove(path) != 0 && errno != ENOENT) {
            snprintf(error_text, sizeof error_text, "couldn't remove empty patch %.220s", path);
            ok = false;
        }
    }
    free(out);
    return ok;
}

// A fix whose ips_add records aren't all in their files any more (another fix downloaded the whole file again)
bool setup_ips_missing(json_t *fix) {
    size_t i;
    json_t *step;
    json_array_foreach(json_object_get(fix, "install"), i, step) {
        const char *type = str(step, "type");
        char path[300];
        if (!type || strcmp(type, "ips_add") || !sd(str(step, "path"), path, sizeof path)) continue;
        IpsRecord records[16];
        unsigned char bytes[512];
        int count = ips_records(step, records, bytes, 16, sizeof bytes);
        if (count <= 0) continue;
        unsigned char *file = NULL;
        size_t size = 0;
        FILE *in = fopen(path, "rb");
        if (in) {
            fseek(in, 0, SEEK_END);
            long length = ftell(in);
            fseek(in, 0, SEEK_SET);
            file = length > 0 ? malloc(length) : NULL;
            if (file && fread(file, 1, length, in) == (size_t)length) size = length;
            fclose(in);
        }
        bool there = ips_contains(file, size, records, count);
        free(file);
        if (!there) return true;
    }
    return false;
}

// The whole file at path in *file (free it), -1 when there's none, -2 when it can't be read right now
static long read_patch_file(const char *path, unsigned char **file) {
    *file = NULL;
    FILE *in = fopen(path, "rb");
    if (!in) return errno == ENOENT ? -1 : -2;
    long length = fseek(in, 0, SEEK_END) == 0 ? ftell(in) : -1;
    bool ok = length >= 0 && fseek(in, 0, SEEK_SET) == 0;
    if (ok && length > 0) {
        *file = malloc((size_t)length);
        ok = *file && fread(*file, 1, (size_t)length, in) == (size_t)length;
    }
    if (fclose(in) != 0) ok = false;
    if (ok) return length;
    free(*file);
    *file = NULL;
    return -2;
}

// "base_records": some records of a patch file this fix downloads whole (Badge Arcade's code.ips), ones no other fix
// writes over. Not all there = another program put its own file in that place. The small fixes went back into that file
bool setup_base_missing(json_t *fix) {
    json_t *base = json_object_get(fix, "base_records");
    char path[300];
    if (!base || !sd(str(base, "path"), path, sizeof path)) return false;
    IpsRecord records[16];
    unsigned char bytes[512];
    int count = ips_records(base, records, bytes, 16, sizeof bytes);
    if (count <= 0) return false;
    unsigned char *file;
    long length = read_patch_file(path, &file);
    bool missing = length == -1 || (length >= 0 && !ips_contains(file, (size_t)length, records, count));
    free(file);
    return missing;
}

void setup_keep_other_file(json_t *fix) {
    const char *name = str(json_object_get(fix, "base_records"), "path");
    char path[300], other[320], line[200];
    if (!sd(name, path, sizeof path)) return;
    unsigned char *file;
    long length = read_patch_file(path, &file);
    if (length <= 0) return;
    log_line("check: %s is another program's (%ld bytes), putting BadgeCade's on again", name, length);
    snprintf(other, sizeof other, "%s.other", path);
    FILE *out = fopen(other, "wb");
    if (out) {
        fwrite(file, 1, (size_t)length, out);
        fclose(out);
    }
    size_t at = 5, used = 0, size = (size_t)length;
    for (int k = 0; k < 40 && at + 5 <= size && memcmp(file + at, "EOF", 3); k++) {
        unsigned addr = file[at] << 16 | file[at + 1] << 8 | file[at + 2], span = file[at + 3] << 8 | file[at + 4];
        used += snprintf(line + used, sizeof line - used, " %X+%u", addr, span);
        at += span ? 5 + span : 8;
        if (used > sizeof line - 24) {
            log_line("check: its places%s", line);
            used = 0;
        }
    }
    if (used) log_line("check: its places%s", line);
    free(file);
}

// One step; false = it failed (error_text says why). A step with nothing to do is fine.
static bool run_step(json_t *step, const char *what, bool *downloaded) {
    const char *type = str(step, "type");
    char path[300], to[300];
    if (!type) {
        snprintf(error_text, sizeof error_text, "setup manifest contains a step without a type");
        return false;
    }
    if (!strcmp(type, "download")) {
        const char *url = str(step, "url");
        if (!url || !*url || !sd(str(step, "path"), path, sizeof path)) {
            snprintf(error_text, sizeof error_text, "setup manifest contains an invalid download step");
            return false;
        }
        make_parents(path);
        const char *sha = str(step, "sha256");
        if (sha) {
            // Verify in a sibling staging file before replacing the installed asset. Downloads used to
            // share one stdio buffer across the background updater and setup jobs (2.0.2-2.1.7); the
            // interleaved bytes could corrupt Center.sarc and crash Badge Arcade at launch. The separate
            // buffers fixed the writer, and this checksum gate prevents any future bad transfer from
            // becoming an active LayeredFS file. Keep the old destination until the staged bytes verify.
            char staged[300], backup[300];
            int staged_len = snprintf(staged, sizeof staged, "%s.badgecade-verify", path);
            int backup_len = snprintf(backup, sizeof backup, "%s.badgecade-verified-backup", path);
            if (staged_len < 0 || staged_len >= (int)sizeof staged ||
                backup_len < 0 || backup_len >= (int)sizeof backup) {
                snprintf(error_text, sizeof error_text, "download path is too long to verify safely");
                return false;
            }
            struct stat st;
            bool have_path = stat(path, &st) == 0;
            bool have_backup = stat(backup, &st) == 0;
            if (!have_path && have_backup && rename(backup, path) != 0) {
                snprintf(error_text, sizeof error_text, "couldn't recover the previous downloaded file");
                return false;
            }
            if (have_path && have_backup) remove(backup);
            if (!net_download(url, staged, what)) {
                remove(staged);
                snprintf(error_text, sizeof error_text, "download failed: %s", net_error());
                return false;
            }
            if (!sl_sha256_matches(staged, sha)) {
                remove(staged);
                snprintf(error_text, sizeof error_text, "download of %s came down wrong (checksum)", url);
                return false;
            }
            have_path = stat(path, &st) == 0;
            if (have_path) {
                remove(backup);
                if (rename(path, backup) != 0) {
                    remove(staged);
                    snprintf(error_text, sizeof error_text, "couldn't preserve the previous downloaded file");
                    return false;
                }
            }
            if (rename(staged, path) != 0) {
                if (have_path) rename(backup, path);
                remove(staged);
                snprintf(error_text, sizeof error_text, "couldn't install the verified download");
                return false;
            }
            if (have_path) remove(backup);
        } else if (!net_download(url, path, what)) {
            snprintf(error_text, sizeof error_text, "download failed: %s", net_error());
            return false;
        }
        *downloaded = true;
    } else if (!strcmp(type, "ips_add") || !strcmp(type, "ips_remove")) {
        if (!sd(str(step, "path"), path, sizeof path)) {
            snprintf(error_text, sizeof error_text, "setup manifest contains an invalid patch path");
            return false;
        }
        if (!ips_step(step, path, !strcmp(type, "ips_add"))) return false;
    } else if (!strcmp(type, "delete")) {
        if (!sd(str(step, "path"), path, sizeof path)) {
            snprintf(error_text, sizeof error_text, "setup manifest contains an invalid delete path");
            return false;
        }
        if (remove(path) != 0 && errno != ENOENT) {
            snprintf(error_text, sizeof error_text, "couldn't delete %.240s", str(step, "path"));
            return false;
        }
    } else if (!strcmp(type, "move")) {
        // only when there's something to move and nothing in the way (so it's safe to repeat)
        struct stat st;
        if (!sd(str(step, "from"), path, sizeof path) || !sd(str(step, "to"), to, sizeof to)) {
            snprintf(error_text, sizeof error_text, "setup manifest contains an invalid move path");
            return false;
        }
        bool source_exists = stat(path, &st) == 0;
        bool destination_exists = stat(to, &st) == 0;
        // Nothing to move (this console never had the file, or an earlier run already moved it) is done, not an
        // error. Both files present (a half-finished earlier run, or the file came back): leave both alone, since
        // the earlier copy is the backup and is never overwritten.
        if (!source_exists || destination_exists) return true;
        make_parents(to);
        if (rename(path, to) != 0) {
            snprintf(error_text, sizeof error_text, "couldn't move %s", str(step, "from"));
            return false;
        }
    } else {
        snprintf(error_text, sizeof error_text, "setup manifest contains an unknown step type: %.120s", type);
        return false;
    }
    return true;
}

// Does a 3DS restart make these steps take effect? Only for what loads at start-up: Luma's system module patches and
// the HOME Menu's own patch. Everything else (games, the eShop, Miiverse, the purchase screen, files the app reads) is
// read again when that program opens. Every patch used to ask for a restart. A path anywhere else than /luma/titles/ or /3ds/ is taken as needing one, to be safe.
bool setup_steps_need_restart(json_t *steps) {
    static const char *const homes[] = {"0004003000008202", "0004003000008F02", "0004003000009802",
                                        "000400300000A102", "000400300000A902", "000400300000B102"};
    size_t i;
    json_t *step;
    json_array_foreach(steps, i, step) {
        const char *paths[] = {str(step, "path"), str(step, "from"), str(step, "to")};
        for (int k = 0; k < 3; k++) {
            const char *p = paths[k];
            if (!p) continue;
            if (!strncmp(p, "/3ds/", 5)) continue;
            if (strncasecmp(p, "/luma/titles/", 13)) return true;  // system modules, Luma's settings, anything else
            for (size_t h = 0; h < sizeof homes / sizeof *homes; h++)
                if (!strncasecmp(p + 13, homes[h], 16)) return true;  // the HOME Menu: loaded once, at start-up
        }
    }
    return false;
}

bool setup_run_steps(json_t *steps, const char *what) {
    if (!json_is_array(steps)) {
        snprintf(error_text, sizeof error_text, "setup manifest steps are missing or invalid");
        return false;
    }
    error_text[0] = 0;
    u64 started = osGetTime();
    bool downloaded = false;
    size_t count = json_array_size(steps);
    // every step moves the progress bar, also one with nothing to do or after one failed: it used
    // to skip those, and the bar stopped short (71%) and jumped away
    for (size_t i = 0; i < count; i++) {
        bool ok = run_step(json_array_get(steps, i), what, &downloaded);
        ui_work_tick();
        if (!ok) {
            while (++i < count) ui_work_tick();
            return false;
        }
    }
    if (downloaded) ui_hold(what, started);
    return true;
}

json_t *state_load(void) {
    json_t *state = json_load_file(STATE_FILE, 0, NULL);
    if (!json_is_object(state)) {
        if (state) json_decref(state);
        char backup[340];
        snprintf(backup, sizeof backup, "%.300s.badgecade-backup", STATE_FILE);
        state = json_load_file(backup, 0, NULL);
        if (json_is_object(state)) {
            rename(backup, STATE_FILE);
            return state;
        }
    }
    if (!json_is_object(state)) {
        if (state) json_decref(state);
        return json_object();
    }
    return state;
}

bool state_save(json_t *state) {
    mkdir("sdmc:/3ds", 0777);
    mkdir(HOME_DIR, 0777);
    if (json_dump_file(state, STATE_FILE ".new", JSON_INDENT(1)) != 0) {
        snprintf(error_text, sizeof error_text, "couldn't write BadgeCade setup state");
        log_line("setup state save failed: %s", error_text);
        return false;
    }
    if (!replace_file(STATE_FILE ".new", STATE_FILE)) {
        snprintf(error_text, sizeof error_text, "couldn't safely save BadgeCade setup state");
        remove(STATE_FILE ".new");
        log_line("setup state save failed: %s", error_text);
        return false;
    }
    return true;
}

int version_compare(const char *a, const char *b) {
    while (*a || *b) {
        long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
        if (!*a && !*b) break;
        if ((*a && !isdigit((unsigned char)*a)) || (*b && !isdigit((unsigned char)*b))) break;
    }
    return 0;
}
