#pragma once
#include <stdbool.h>
#include <stddef.h>

#define TITLE_ID 0x000400000BADCA00ULL
#define UPDATER_ID 0x000400000BADCB00ULL

// download a newer app, check it, and put the updater on the 3DS; true = ready to hand over
bool update_prepare(const char *url);
// put the updater on, tell it where the new app is, and hand over: it downloads and installs it (false = couldn't)
bool update_start(const char *url, const char *version);
// leave this app and open the updater (it replaces this app while it's closed, then opens the new one):
// the caller returns from main() right after
void update_handover(void);
// remove the updater and this app from the HOME Menu (the last step of an uninstall)
bool update_remove_self(void);
// remove an updater title left by a completed or older update
void update_cleanup_updater(void);
const char *update_error(void);
// a newer app is downloaded and ready (update_prepare + update_mark_ready, in the background): the updater puts it in
void update_mark_ready(const char *version);
bool update_waiting(void);
bool update_ready_version(char *out, size_t size);  // the waiting version ("2.0.2"), when one is ready                 // one is ready to go in (and didn't already fail to go in once)
void update_handover_ready(bool quit_after);  // hand over to the updater; quit_after: the new version closes at once
bool update_quit_after(void);              // this start is that new version, put in on the way out: close again
