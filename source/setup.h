#pragma once
#include <jansson.h>
#include <stdbool.h>
#include "ips.h"
#include "sys.h"

#define HOME_DIR "sdmc:/3ds/BadgeCade"
#define STATE_FILE HOME_DIR "/state.json"
// there only while the unstable app is installed: setup.json's untested fixes ask for it ("when": {"exists": ...})
#define UNSTABLE_FILE HOME_DIR "/unstable"
// this app knows the ips_add / ips_remove steps (older apps skip them and call the fix done):
// setup.json fixes using them ask for one of these
#define HAS_IPS_FILE HOME_DIR "/has-ips"
// proxyless BadgeCade: this login may have the proxyless patches (the server says so at start-up; setup.json's
// proxyless-* fixes need this file, and come off again when it goes)
#define PROXYLESS_FILE HOME_DIR "/proxyless"
#define WEEK_SD_PATH "/3ds/BadgeCade/week-cloudflare"  // (sys_exists puts sdmc: in front itself)
#define MADE_ID_SD_PATH "/3ds/BadgeCade/made-id"  // Pretendo mode with a Network ID only BadgeCade knows (setup.json's pl-account-made-id)
#define MADE_ID_FILE "sdmc:" MADE_ID_SD_PATH
#define WEEK_FILE "sdmc:" WEEK_SD_PATH  // there: the server chose this 3DS for week.badgecade.com
// the mode switcher's BadgeCade square turned off: no proxyless patches even for a tester (plain Nintendo/Pretendo)
#define PROXYLESS_OFF_FILE HOME_DIR "/proxyless-off"
// here when the player chose Game style: Original (setup.json "style_not", and "exists" for what only Original gets)
#define STYLE_SD_PATH "/3ds/BadgeCade/style-original"
#define STYLE_FILE "sdmc:" STYLE_SD_PATH
#define UNSTABLE_HAS_IPS_FILE HOME_DIR "/unstable-has-ips"
#ifndef MANIFEST_URL
#define MANIFEST_URL "https://badgecade.com/app/setup-v2.json"
#endif

json_t *setup_manifest_keep(char **body, size_t *size);  // also the file as it came (free() it), when it parsed
json_t *setup_manifest(void);
bool setup_steps_need_restart(json_t *steps);  // only system module / HOME Menu changes need a 3DS restart                       // badgecade.com/app/setup.json, NULL offline
bool setup_applies(json_t *fix, const SysInfo *info);
bool setup_run_steps(json_t *steps, const char *what);  // download / delete / move / ips_add / ips_remove
bool setup_ips_change(const char *path, const IpsRecord *records, int count, bool add);  // other patches in the file stay
bool setup_ips_missing(json_t *fix);                // its ips_add records aren't all in their files any more
bool setup_base_missing(json_t *fix);               // another program replaced the patch file this fix downloads whole
void setup_keep_other_file(json_t *fix);            // that file kept as .other, its places in the log
json_t *state_load(void);                           // {} when there's none
bool state_save(json_t *state);
const char *setup_error(void);
// compare dotted versions: <0 a older, 0 same, >0 a newer
int version_compare(const char *a, const char *b);
