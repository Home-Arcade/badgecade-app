#pragma once
#include <3ds.h>
#include <jansson.h>
#include <stdbool.h>

// Luma started from CTRNAND (a boot menu such as fastboot3DS with Luma in a NAND slot) reads its settings and every
// patch (/luma/titles code.ips and romfs, /luma/sysmodules) from nand:/rw/luma, never from the SD card.
bool luma_nand_mode(void);

// What luma_nand_sync changed: files (game patches, take effect when that program opens) and settings or system
// module patches (take effect after a restart).
typedef struct {
    int copied, removed, failed;
    bool settings_changed, needs_restart;
    bool account_new;  // our account patch went there for the first time: this start runs without it
} LumaNandResult;

// Puts every /luma/titles and /luma/sysmodules file BadgeCade's fixes (manifest) put on the SD card at the same place
// under nand:/rw/luma, takes off the ones it put there whose SD file is gone (state "nand_luma" remembers them), and
// turns game patching on in nand:/rw/luma/config.ini (external modules when a system module patch needs them), or in
// config.bin for Luma 10-12 (only when it holds the settings word running, the one this Luma started with).
// manifest NULL (uninstalling): only the files it put there earlier: off, or what the SD card has there now.
LumaNandResult luma_nand_sync(json_t *manifest, json_t *state, bool sd_external, u8 luma_major, u32 running);
