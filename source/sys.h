#pragma once
#include <3ds.h>
#include <stdbool.h>

typedef struct {
    const char *region;       // console: "JPN" "USA" "EUR" "AUS" "CHN" "KOR" "TWN"
    const char *language;     // "ja" "en" "fr" "de" "it" "es" ...
    u64 home_title;
    u16 home_version;
    u16 nim_version;          // the system module that syncs tickets
    u16 act_version;          // the account module (proxyless sign-in patch)
    u16 boss_version;         // SpotPass (proxyless policy-list patch)
    u16 mint_version;         // the purchase screen (0: none here)
    const char *game;         // Badge Arcade found: "USA" "EUR" "JPN", or NULL
    bool has_game[3];  // every Badge Arcade installed (USA, EUR, JPN), not only the one above
    u16 game_update;          // its update's version, 0 = none or it can't run
    const char *update_unusable;  // why an installed update can't run, or NULL
    const char *tickets;      // what the ticket check saw (for the log)
    u32 tickets_restored;     // installed titles that had lost their ticket and got it back just now
    bool luma_ini;            // /luma/config.ini found
    bool luma_patching;       // game patching on
    bool luma_external;       // external FIRMs and modules configured in /luma/config.ini
    bool luma_external_running; // external modules actually loaded by Luma this boot
    u8 luma_major, luma_minor;  // the Luma that started this 3DS (0.0 = it didn't say)
    int luma_running;         // is game patching in force since this start? 1 yes, 0 no, -1 can't tell
    u32 luma_config;          // the settings word Luma started with (svcGetSystemInfo 0x10000, 3)
    bool luma_nand;           // Luma started from CTRNAND: its settings and patches are in nand:/rw/luma (luma_nand.c)
    u8 luma_crash_dump_count; // ARM11 exception dumps Luma left on the SD card (saturated at 255)
    char luma_crash_dump_latest[64]; // newest dump filename, not its contents
    u64 luma_crash_dump_bytes; // size of the newest dump; never uploaded automatically
    // HOME Menu theme packs on this 3DS (0004008C0000xxxx, xxxx 82xx/8Fxx/98xx): one Nintendo's Theme Shop (or a
    // homebrew shop) put there under a number BadgeCade's shop uses makes the Theme Shop stop with 009-4998, so the
    // server needs to know them (the shop badgecade_packs). version -1: only its ticket is here.
    u8 theme_pack_count;
    struct { u16 low; s32 version; } theme_packs[48];
} SysInfo;

void sys_detect(SysInfo *info);
bool sys_external_running(void);  // as the last sys_detect found it
#define OLD_MINT_PATH "/3ds/BadgeCade/mint-20480"  // there: the USA purchase screen is v20480 (mint-update-check-usa-v20480)
// there: the newest purchase screen (v22530) with a HOME Menu that isn't the newest, as after a system update that stopped
// halfway: mint-update-check-*-other-home. The usual mint-update-check goes by the HOME Menu's version and missed it (009-1000)
#define NEW_MINT_PATH "/3ds/BadgeCade/mint-22530"
#define NO_SERIAL_PATH "/3ds/BadgeCade/no-serial-number"  // there: this 3DS has none (shop-serial-check in setup.json)
bool sys_exists(const char *sd_path);
// Enable only Luma's game patching (takes effect after a restart); preserve external module loading as-is.
bool sys_luma_enable(void);
bool sys_luma_bin_enable(u32 running);
// Sets one bit of Luma 10-12's /luma/config.bin settings word (only if the file still holds `running`).
bool sys_luma_bin_set_bit(u32 running, unsigned bit); // Luma 10-12: game patching on in /luma/config.bin; next boot
bool sys_ini_set(char **text, const char *key, int value);  // "key = value" line of a Luma config.ini
bool sys_luma_external_disable(void); // disable all external FIRMs/modules in Luma config.ini; takes effect next boot
u8 sys_region(u64 *home);  // the 3DS's region (CFGU's numbers), by the HOME Menu it runs: right after a region swap too
bool sys_luma_external_enable(void);  // turn external FIRMs/modules back on in Luma config.ini; next boot
