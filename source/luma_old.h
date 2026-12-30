#pragma once
#include <jansson.h>
#include <stdbool.h>

// Luma 10 to 12 read a system module's patch from /luma/titles/<id>/code.ips. Only Luma 13 and newer read
// /luma/sysmodules/<id>.ips, where BadgeCade, Nimbus and NetPass put them (Luma3DS 13.0 release notes; loader patcher.c
// applyCodeIpsPatch), so on an older Luma none of them ever loaded: 022-5540, then 022-2882 once the proxy went off.

#define LUMA_OLD_STATE "luma_old"  // state: path of each copy this app made -> its checksum

typedef struct {
    int copied, removed, failed;
    bool account_new;  // the account patch's copy is new: this start doesn't run it yet
} LumaOldResult;

// Luma 10-12: the system patches on the SD card also go where that Luma reads them (a file of someone else's there is
// kept as code.ips.badgecade-original), and a copy goes when its patch does. Newer Luma: the copies come off again.
// Nothing happens when Luma didn't say its version (0).
LumaOldResult luma_old_sync(json_t *state, int luma_major);
// uninstall: every copy off, the files that were there before back
LumaOldResult luma_old_remove(json_t *state);
