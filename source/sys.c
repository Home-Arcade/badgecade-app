#define _GNU_SOURCE
#include "sys.h"
#include "luma_nand.h"
#include "luma_bin.h"
#include "luma_dumps.h"
#include "log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

static const char *REGIONS[] = {"JPN", "USA", "EUR", "AUS", "CHN", "KOR", "TWN"};
static const char *LANGUAGES[] = {"ja", "en", "fr", "de", "it", "es", "zh", "ko", "nl", "pt", "ru", "zh"};
static const u64 HOME_MENUS[] = {0x0004003000008202ULL, 0x0004003000008F02ULL, 0x0004003000009802ULL,
                                 0x0004003000009802ULL, 0x000400300000A102ULL, 0x000400300000A902ULL, 0x000400300000B102ULL};

bool sys_exists(const char *sd_path) {
    // A path that has "sdmc:" already (HOME_DIR, PROXYLESS_FILE) is taken as it is: "sdmc:sdmc:/..." never exists, so
    // setup never put its patches on before its restart
    char path[300];
    snprintf(path, sizeof path, "%s%s", strncmp(sd_path, "sdmc:", 5) ? "sdmc:" : "", sd_path);
    struct stat st;
    return stat(path, &st) == 0;
}

static bool title_version(FS_MediaType media, u64 title, u16 *version) {
    AM_TitleEntry entry;
    if (R_FAILED(AM_GetTitleInfo(media, 1, &title, &entry))) return false;
    *version = entry.version;
    return true;
}

// ---- tickets
// A ticket is the 3DS's right to start a title. A shop that doesn't list a ticket makes the system delete it
// (NIM's sync; before the keep-my-games patch BadgeCade's play shop did that to every game it hadn't sold):
// games get an X in Software Management, and Badge Arcade's update stops loading, so the older base game
// starts and a patch made for the update crashes it (PC 0024D110). The title itself is still installed,
// so a blank ticket for it brings it back. Luma accepts those; it is what faketik does by hand.
enum { TICKET_SIZE = 0x350, TICKET_ISSUER = 0x140, TICKET_VERSION = 0x1BC, TICKET_KEY = 0x1BF, TICKET_TITLE = 0x1DC,
       TICKET_AUDIT = 0x221, TICKET_CONTENT = 0x2A4, TICKET_RIGHTS = 0x2D0 };

static void blank_ticket(u8 *ticket, u64 title) {
    static const u8 CONTENT_INDEX[] = {0x00, 0x01, 0x00, 0x14, 0x00, 0x00, 0x00, 0xAC, 0x00, 0x00, 0x00, 0x14, 0x00, 0x01, 0x00, 0x14,
                                       0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x84,
                                       0x00, 0x00, 0x00, 0x84, 0x00, 0x03, 0x00, 0x00};
    memset(ticket, 0, TICKET_SIZE);
    ticket[1] = 0x01;  // signature type 0x00010004 (RSA-2048, SHA-256)
    ticket[3] = 0x04;
    memset(ticket + 4, 0xFF, 0x100);
    strcpy((char *)ticket + TICKET_ISSUER, "Root-CA00000003-XS0000000c");
    ticket[TICKET_VERSION] = 1;
    memset(ticket + TICKET_KEY, 0xFF, 16);
    for (int i = 0; i < 8; i++) ticket[TICKET_TITLE + i] = (u8)(title >> (56 - 8 * i));
    ticket[TICKET_AUDIT] = 1;
    memcpy(ticket + TICKET_CONTENT, CONTENT_INDEX, sizeof CONTENT_INDEX);
    memset(ticket + TICKET_RIGHTS, 0xFF, 0x20);
}

static bool install_ticket(u64 title) {
    static u8 ticket[TICKET_SIZE];
    blank_ticket(ticket, title);
    Handle file;
    Result r = AMNET_InstallTicketBegin(&file);
    if (R_FAILED(r)) { log_result("AMNET_InstallTicketBegin", (u32)r); return false; }
    u32 written = 0;
    r = FSFILE_Write(file, &written, 0, ticket, TICKET_SIZE, 0);
    if (R_FAILED(r) || written != TICKET_SIZE) {
        if (R_FAILED(r)) log_result("FSFILE_Write(ticket)", (u32)r);
        else log_line("ticket write short: %lu of %u", (unsigned long)written, TICKET_SIZE);
        AMNET_InstallTicketAbort(file);
        return false;
    }
    r = AMNET_InstallTicketFinish(file);
    if (R_FAILED(r)) log_result("AMNET_InstallTicketFinish", (u32)r);
    return R_SUCCEEDED(r);
}

static bool listed(const u64 *ids, u32 count, u64 id) {
    for (u32 i = 0; i < count; i++)
        if (ids[i] == id) return true;
    return false;
}

// Every title on the SD card that has lost its ticket gets one back. Returns how many.
// Nothing happens when the ticket list is empty or unreadable: that says the list doesn't work, not that
// every ticket is gone.
static char ticket_note[96];

// The ticket and SD title lists, read once per sys_detect: they were read up to 4 times at every start, and on
// a 3DS with many games each read takes a while. A restored ticket
// drops the cached ticket list.
static u64 *cached_tickets, *cached_titles;
static u32 cached_ticket_count, cached_title_count;
static bool have_tickets, have_titles;
static u32 last_ticket_count;  // for the start-up timing line

static void lists_forget(void) {
    free(cached_tickets);
    free(cached_titles);
    cached_tickets = cached_titles = NULL;
    cached_ticket_count = cached_title_count = 0;
    have_tickets = have_titles = false;
}

static u32 ticket_list(const u64 **ids) {
    if (!have_tickets) {
        u32 count = 0, read = 0;
        have_tickets = true;
        if (R_SUCCEEDED(AM_GetTicketCount(&count)) && count && (cached_tickets = malloc(count * sizeof *cached_tickets))) {
            if (R_SUCCEEDED(AM_GetTicketList(&read, count, 0, cached_tickets))) cached_ticket_count = read > count ? count : read;
            last_ticket_count = cached_ticket_count;
        }
    }
    *ids = cached_tickets;
    return cached_ticket_count;
}

static u32 title_list(const u64 **ids) {
    if (!have_titles) {
        u32 count = 0, read = 0;
        have_titles = true;
        if (R_SUCCEEDED(AM_GetTitleCount(MEDIATYPE_SD, &count)) && count && (cached_titles = malloc(count * sizeof *cached_titles))) {
            if (R_SUCCEEDED(AM_GetTitleList(&read, MEDIATYPE_SD, count, cached_titles))) cached_title_count = read > count ? count : read;
        }
    }
    *ids = cached_titles;
    return cached_title_count;
}

static u32 restore_tickets(void) {
    u32 restored = 0, missing = 0;
    snprintf(ticket_note, sizeof ticket_note, "no ticket list");
    const u64 *tickets, *titles;
    u32 tickets_read = ticket_list(&tickets), titles_read = title_list(&titles);
    if (tickets && titles && tickets_read && titles_read) {
        for (u32 i = 0; i < titles_read; i++) {
            if (listed(tickets, tickets_read, titles[i])) continue;
            missing++;
            if (install_ticket(titles[i])) restored++;
        }
        snprintf(ticket_note, sizeof ticket_note, "%lu tickets, %lu titles, %lu without a ticket, %lu restored",
                 (unsigned long)tickets_read, (unsigned long)titles_read, (unsigned long)missing, (unsigned long)restored);
    }
    if (restored) {  // the ticket list changed: read it again when asked
        free(cached_tickets);
        cached_tickets = NULL;
        cached_ticket_count = 0;
        have_tickets = false;
    }
    return restored;
}

// Still no ticket for the update (restoring it failed) while the base game has one: the base game is what runs.
static bool update_ticket_missing(u64 title, u64 update) {
    const u64 *ids;
    u32 read = ticket_list(&ids);
    return ids && read && listed(ids, read, title) && !listed(ids, read, update);
}

// A crash dump Luma saved of that same crash: the game read the first word of our patch as a pointer.
// It holds true whatever made the 3DS run the older game. With set_aside the dumps are renamed instead
// (their cause is gone), so a later crash is seen as a new one.
static bool patch_crash_saved(bool set_aside) {
    static const char DUMPS[] = "sdmc:/luma/dumps/arm11";
    static u8 dump[16 * 1024];
    DIR *dir = opendir(DUMPS);
    if (!dir) return false;
    char found[8][300];
    int count = 0;
    struct dirent *entry;
    for (int files = 0; count < 8 && files < 256 && (entry = readdir(dir)); files++) {
        size_t length = strlen(entry->d_name);
        if (length < 4 || strcasecmp(entry->d_name + length - 4, ".dmp")) continue;
        char *path = found[count];
        snprintf(path, sizeof found[0], "%s/%s", DUMPS, entry->d_name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        // the registers come first in the file (the stack and code after them can hold it by chance): their 256
        // bytes first, the rest only for a dump that has the word (every dump was read whole at each start)
        static const u8 PATCH_WORD[4] = {0x34, 0x02, 0x94, 0xE5};
        size_t size = fread(dump, 1, 0x100, f);
        if (!memmem(dump, size, PATCH_WORD, 4)) { fclose(f); continue; }
        size += fread(dump + size, 1, sizeof dump - size, f);
        fclose(f);
        if (memmem(dump, size, "CENTER", 6)) count++;
    }
    closedir(dir);  // renaming waits until the folder is closed
    for (int i = 0; set_aside && i < count; i++) {
        char old[sizeof found[0] + 4];
        strcpy(old, found[i]);
        strcat(old, ".old");
        remove(old);
        rename(found[i], old);
    }
    return count > 0;
}

// What Luma itself says it started with. BadgeCade needs game patching; external module loading is a
// separate global switch and must not be silently enabled because it activates every installed sysmodule patch.
static bool external_running;  // Luma's external modules (our account and SSL patches) are in force on this start
static void luma_running(SysInfo *info) {
    s64 version = 0, settings = 0;
    info->luma_running = -1;
    Result r = svcGetSystemInfo(&version, 0x10000, 0);
    if (R_FAILED(r)) { log_result("svcGetSystemInfo(Luma version)", (u32)r); return; }
    info->luma_major = GET_VERSION_MAJOR((u32)version);
    info->luma_minor = GET_VERSION_MINOR((u32)version);
    if (info->luma_major < 10) return;
    r = svcGetSystemInfo(&settings, 0x10000, 3);
    if (R_FAILED(r)) { log_result("svcGetSystemInfo(Luma settings)", (u32)r); return; }
    // Bit numbers from Luma's config.h: 10 to 12 have one more setting ahead of these two.
    // Only game patching is required for ordinary BadgeCade title patches. Never require or switch on
    // external module loading here: it applies to every /luma/sysmodules/*.ips on the SD card.
    int external = info->luma_major >= 13 ? 1 : 2, patching = external + 1;
    info->luma_config = (u32)settings;
    info->luma_external_running = external_running = (settings >> external) & 1;
    info->luma_running = (settings >> patching) & 1;
    info->luma_nand = luma_nand_mode();
}

// Luma 13+ keeps its settings in /luma/config.ini ("key = value" lines)
static char *read_luma(void) {
    FILE *f = fopen("sdmc:/luma/config.ini", "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = calloc(1, n + 1);
    if (text && fread(text, 1, n, f) != (size_t)n) { free(text); text = NULL; }
    fclose(f);
    return text;
}

static int luma_value(const char *text, const char *key) {
    const char *at = strstr(text, key);
    if (!at) return -1;
    at = strchr(at, '=');
    return at ? atoi(at + 1) : -1;
}

static bool theme_pack_id(u64 id) {
    u32 low = (u32)id;
    return (id >> 32) == 0x0004008CULL && (low >> 8 == 0x82 || low >> 8 == 0x8F || low >> 8 == 0x98);
}

static void theme_pack_add(SysInfo *info, u16 low, s32 version) {
    for (u32 i = 0; i < info->theme_pack_count; i++)
        if (info->theme_packs[i].low == low) {
            if (version >= 0) info->theme_packs[i].version = version;
            return;
        }
    if (info->theme_pack_count >= sizeof info->theme_packs / sizeof info->theme_packs[0]) return;
    info->theme_packs[info->theme_pack_count].low = low;
    info->theme_packs[info->theme_pack_count++].version = version;
}

// the theme packs installed on the SD card (with their version) and those with only a ticket
static void theme_packs_detect(SysInfo *info) {
    const u64 *ids;
    u32 read = title_list(&ids);
    for (u32 i = 0; ids && i < read; i++) {
        u16 v;
        if (theme_pack_id(ids[i]) && title_version(MEDIATYPE_SD, ids[i], &v)) theme_pack_add(info, (u16)ids[i], v);
    }
    read = ticket_list(&ids);
    for (u32 i = 0; ids && i < read; i++)
        if (theme_pack_id(ids[i])) theme_pack_add(info, (u16)ids[i], -1);
}

// A region-swapped 3DS can say one region (SecureInfo, or Luma's region setting for this app) and run another's HOME
// Menu. The patches, the Theme Shop and the 3DS's own apps go by the HOME Menu, so the one that is running decides.
u8 sys_region(u64 *home) {
    u8 region = 1;
    if (R_FAILED(CFGU_SecureInfoGetRegion(&region)) || region > 6) region = 1;
    u8 setting = region;
    u64 running = 0;
    u8 media = 0;
    bool registered = false, loaded = false;
    APT_AppletAttr attributes;
    if (R_SUCCEEDED(APT_GetAppletInfo(APPID_HOMEMENU, &running, &media, &registered, &loaded, &attributes)) && registered
        && running != HOME_MENUS[region]) {  // (Europe and Australia share one: the setting tells them apart)
        for (u8 i = 0; i < 7; i++)
            if (HOME_MENUS[i] == running) {
                region = i;
                break;
            }
    }
    // APT can name a HOME Menu this 3DS doesn't have. Its patches
    // then fit nothing: no buying plays and the proxy for good. Only an installed one counts:
    // the running one, then the region setting's, then any.
    u16 version = 0;
    if (!title_version(MEDIATYPE_NAND, HOME_MENUS[region], &version)) {
        u8 other = 0xFF;
        if (setting <= 6 && title_version(MEDIATYPE_NAND, HOME_MENUS[setting], &version)) other = setting;
        for (u8 i = 0; i < 7 && other == 0xFF; i++)
            if (title_version(MEDIATYPE_NAND, HOME_MENUS[i], &version)) other = i;
        if (other != 0xFF) {
            log_line("start: %s's HOME Menu isn't installed here, %s's is", REGIONS[region], REGIONS[other]);
            region = other;
        }
    }
    if (home) *home = HOME_MENUS[region];
    return region;
}

bool sys_external_running(void) { return external_running; }

// an empty file setup.json's "exists" can ask for: every app version knows that condition
static void set_marker(const char *path, bool there) {
    if (sys_exists(path) == there) return;
    char full[96];
    snprintf(full, sizeof full, "sdmc:%s", path);
    if (!there) { remove(full); return; }
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/BadgeCade", 0777);
    FILE *f = fopen(full, "wb");
    if (f) fclose(f);
}

void sys_detect(SysInfo *info) {
    memset(info, 0, sizeof *info);
    u8 language = 1, said = 0xFF;
    u8 region = sys_region(&info->home_title);
    CFGU_SecureInfoGetRegion(&said);
    if (said != region) log_line("start: region setting %u, but the HOME Menu is %s's: using that", said, REGIONS[region]);
    CFGU_GetSystemLanguage(&language);
    info->region = REGIONS[region];
    char serial[0x10] = "";
    Result serial_read = CFGI_SecureInfoGetSerialNumber((u8 *)serial);
    serial[15] = 0;
    // empty or all zeros: buying plays gives 009-6513. An empty file says so (never the number itself), because every
    // app version knows the condition "exists" in setup.json. A 3DS whose number couldn't be read keeps what it had.
    if (R_SUCCEEDED(serial_read)) {
        if (!serial[strspn(serial, "0")]) {
            log_line("start: this 3DS has no serial number");
            set_marker(NO_SERIAL_PATH, true);
        } else {
            set_marker(NO_SERIAL_PATH, false);
        }
    }
    info->language = language < 12 ? LANGUAGES[language] : "en";
    title_version(MEDIATYPE_NAND, info->home_title, &info->home_version);
    title_version(MEDIATYPE_NAND, 0x0004013000002C02ULL, &info->nim_version);
    static const struct { u64 home, mint; u16 newest_home; } MINTS[] = {
        {0x0004003000008F02ULL, 0x000400300000CE02ULL, 30720}, {0x0004003000009802ULL, 0x000400300000D602ULL, 29696},
        {0x0004003000008202ULL, 0x000400300000C602ULL, 31745}};
    bool old_mint = false, new_mint = false;
    for (size_t i = 0; i < sizeof MINTS / sizeof *MINTS; i++) {
        if (MINTS[i].home != info->home_title) continue;
        title_version(MEDIATYPE_NAND, MINTS[i].mint, &info->mint_version);
        old_mint = i == 0 && info->mint_version == 20480;
        new_mint = info->mint_version == 22530 && info->home_version != MINTS[i].newest_home;
    }
    set_marker(OLD_MINT_PATH, old_mint);
    set_marker(NEW_MINT_PATH, new_mint);
    title_version(MEDIATYPE_NAND, 0x0004013000003802ULL, &info->act_version);
    title_version(MEDIATYPE_NAND, 0x0004013000003402ULL, &info->boss_version);
    theme_packs_detect(info);
    static const struct { u64 title, update; const char *name; } GAMES[] = {
        {0x0004000000153500ULL, 0x0004000E00153500ULL, "USA"},
        {0x0004000000153600ULL, 0x0004000E00153600ULL, "EUR"},
        {0x0004000000134600ULL, 0x0004000E00134600ULL, "JPN"},
    };
    const typeof(GAMES[0]) *game = NULL;
    u16 v;
    // the game of the console's own region first, if there are several
    for (int pass = 0; pass < 2 && !game; pass++)
        for (int i = 0; i < 3 && !game; i++) {
            if (pass == 0 && strcmp(GAMES[i].name, info->region)) continue;
            if (title_version(MEDIATYPE_SD, GAMES[i].title, &v)) game = &GAMES[i];
        }
    for (int i = 0; i < 3; i++) info->has_game[i] = title_version(MEDIATYPE_SD, GAMES[i].title, &v);
    bool update_lost = false;
    if (game) {
        info->game = game->name;
        if (title_version(MEDIATYPE_SD, game->update, &v)) info->game_update = v;
        update_lost = info->game_update && update_ticket_missing(game->title, game->update);
    }
    u64 tickets_from = osGetTime();
    info->tickets_restored = restore_tickets();
    u64 tickets_ms = osGetTime() - tickets_from;
    info->tickets = ticket_note;
    if (update_lost) {
        // without its ticket the older game is what ran: nothing made for the update fits it
        if (update_ticket_missing(game->title, game->update)) info->update_unusable = "no ticket";
        else patch_crash_saved(true);
    } else if (info->game_update && patch_crash_saved(false)) {
        info->update_unusable = "crash dump";
    }
    if (info->update_unusable) info->game_update = 0;
    luma_running(info);
    char *luma = read_luma();
    if (luma) {
        info->luma_ini = true;
        info->luma_patching = luma_value(luma, "enable_game_patching") == 1;
        info->luma_external = luma_value(luma, "enable_external_firm_and_modules") == 1;
        free(luma);
    }
    unsigned long long dump_bytes = 0;
    unsigned dumps = luma_dump_scan("sdmc:/luma/dumps/arm11", info->luma_crash_dump_latest,
                                    sizeof info->luma_crash_dump_latest, &dump_bytes);
    info->luma_crash_dump_count = dumps > 255 ? 255 : (u8)dumps;
    info->luma_crash_dump_bytes = dump_bytes;
    lists_forget();
    log_line("start: tickets %llu ms (%lu tickets)", (unsigned long long)tickets_ms, (unsigned long)last_ticket_count);
}

static bool set_key_value(char **text, const char *key, int value) {
    char *at = strstr(*text, key);
    if (!at) return false;
    char *eq = strchr(at, '=');
    char *end = eq ? strchr(eq, '\n') : NULL;
    if (!eq) return false;
    if (!end) end = eq + strlen(eq);
    size_t before = eq + 1 - *text, after = strlen(end);
    char setting[8];
    int setting_len = snprintf(setting, sizeof setting, " %d", value);
    if (setting_len <= 0 || (size_t)setting_len >= sizeof setting) return false;
    char *out = malloc(before + (size_t)setting_len + 2 + after + 1);
    if (!out) return false;
    memcpy(out, *text, before);
    memcpy(out + before, setting, (size_t)setting_len);
    size_t at_out = before + (size_t)setting_len;
    if (end > eq + 1 && end[-1] == '\r') out[at_out++] = '\r';
    memcpy(out + at_out, end, after + 1);
    free(*text);
    *text = out;
    return true;
}

bool sys_ini_set(char **text, const char *key, int value) { return set_key_value(text, key, value); }

static bool luma_write_setting(const char *key, int value, const char *backup_sd, const char *backup_fs) {
    char *text = read_luma();
    if (!text) return false;
    bool ok = set_key_value(&text, key, value);
    // Never overwrite an earlier backup made by the user or another BadgeCade setting change: keep it (it holds
    // the original settings) and set the old file aside only while writing. Refusing to write when the backup
    // existed left patching off for good once it was switched off again after an earlier change (022-5540).
    bool keep_backup = sys_exists(backup_sd);
    const char *aside = keep_backup ? "sdmc:/luma/config.ini.badgecade-writing" : backup_fs;
    if (keep_backup) remove(aside);
    if (ok && rename("sdmc:/luma/config.ini", aside) != 0) ok = false;
    if (ok) {
        FILE *f = fopen("sdmc:/luma/config.ini", "wb");
        ok = f && fwrite(text, 1, strlen(text), f) == strlen(text);
        if (f && fclose(f) != 0) ok = false;
        if (!ok) {
            remove("sdmc:/luma/config.ini");
            rename(aside, "sdmc:/luma/config.ini");
        } else if (keep_backup) {
            remove(aside);
        }
    }
    free(text);
    return ok;
}

bool sys_luma_enable(void) {
    return luma_write_setting("enable_game_patching", 1, "/luma/config.ini.badgecade-game-patching-backup",
                              "sdmc:/luma/config.ini.badgecade-game-patching-backup");
}

// Luma 10-12: the settings are a binary /luma/config.bin (see luma_bin.h). Same backup rule as config.ini.
bool sys_luma_bin_enable(u32 running) { return sys_luma_bin_set_bit(running, LUMA_BIN_PATCHING_BIT); }

bool sys_luma_bin_set_bit(u32 running, unsigned bit) {
    static const char *path = "sdmc:/luma/config.bin", *backup = "sdmc:/luma/config.bin.badgecade-game-patching-backup";
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    u8 data[256];
    size_t size = fread(data, 1, sizeof data, f);
    bool whole = feof(f);
    fclose(f);
    bool changed = false;
    if (!whole || !luma_bin_set(data, size, running, bit, &changed)) return false;
    if (!changed) return true;
    if (!sys_exists("/luma/config.bin.badgecade-game-patching-backup")) {
        FILE *b = fopen(backup, "wb");
        if (!b) return false;
        u8 old[256];
        memcpy(old, data, size);
        old[8] = (u8)running; old[9] = (u8)(running >> 8); old[10] = (u8)(running >> 16); old[11] = (u8)(running >> 24);
        bool ok = fwrite(old, 1, size, b) == size;
        if (fclose(b) != 0 || !ok) return false;
    }
    f = fopen(path, "r+b");
    if (!f) return false;
    bool ok = fwrite(data, 1, size, f) == size;
    if (fclose(f) != 0) ok = false;
    return ok;
}

bool sys_luma_external_enable(void) {
    return luma_write_setting("enable_external_firm_and_modules", 1, "/luma/config.ini.badgecade-external-modules-restore-backup",
                              "sdmc:/luma/config.ini.badgecade-external-modules-restore-backup");
}

bool sys_luma_external_disable(void) {
    return luma_write_setting("enable_external_firm_and_modules", 0, "/luma/config.ini.badgecade-external-modules-backup",
                              "sdmc:/luma/config.ini.badgecade-external-modules-backup");
}
