#pragma once
#include <stdbool.h>
#include <stddef.h>

// A Network ID for consoles whose System Settings can't make one (Korea, China, Taiwan).
// Badge Arcade stops at "set up a Nintendo Network ID" without it. The app asks the
// account module to make one, the way System Settings does elsewhere; BadgeCade's
// account server (through the proxy) answers.

// this console's System Settings has no Network ID menu
bool nnid_region_without(const char *region);
// the 3DS is in Nimbus's Pretendo mode (the Friends module is on its second account)
bool nnid_pretendo_mode(void);
// take the linked Network ID off this account (on the 3DS only), so another one (a Pretendo account) can be linked
bool nnid_unlink(void);
// a Network ID is already linked on this console (false if it can't be read)
bool nnid_linked(char *account_id, size_t size);
// make and link one; on success id/password are what was used
bool nnid_create(const char *login, const char *region, char *id, size_t id_size, char *password, size_t password_size);
// Badge Arcade signs in without asking (a Korean 3DS has no screen to ask for the password)
bool nnid_password_saved(void);
bool nnid_save_password(const char *password);
const char *nnid_error(void);
// nnid_create stopped because the 3DS's accounts were mixed up and it fixed them: restart, then try again
bool nnid_no_connection(void);  // the last try failed because the SSL patch isn't running on this start
bool nnid_restart_needed(void);
// the same repair when nothing is being made: true = it changed the accounts, the 3DS must restart
bool nnid_fix_accounts(void);
bool nnid_move_friends(void);
bool nnid_friends_wanted(void);  // nnid_fix_accounts found that Friends has to move
// this console's own Network ID details (ID, principal ID, Mii, birthday, gender, country, time
// zone, e-mail, device ID) as JSON for the login check, or NULL (no ID, or a Mii that doesn't check out)
#include <jansson.h>
json_t *nnid_console_info(void);
bool nnid_device_cert(char *out, size_t size);  // base64 of the 3DS's certificate (513 bytes of room)
unsigned long nnid_device_id(void);
// HOME Menu's badge file names another account (Nimbus switch, new Network ID): give it to this one.
// 1 = changed (HOME Menu reads it at start: restart), 0 = nothing to do, -1 = couldn't
int nnid_badge_owner_fix(void);
int nnid_badge_home_reset_fix(void);  // HOME Menu emptied its badge files: remove them so Badge Arcade rewrites them (1 = removed)
int nnid_badge_shortcut_fix(void);  // shortcut badges with another region's app id get this 3DS's (1 = changed)
int nnid_badge_sets_fix(void);  // homebrew badge sets made safe for Badge Arcade (1 = changed)
int nnid_badge_homebrew_merge(void);  // Badge Arcade + homebrew badges both in the badge box (1 = put back)
bool nnid_mode_linked(bool pretendo);  // that mode's account has a Network ID linked (else nnid_error says why)
bool nnid_switch_mode(bool pretendo);  // Nintendo (Friends account 1) or Pretendo (2), as Nimbus does; restart after
