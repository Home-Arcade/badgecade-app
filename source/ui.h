#pragma once
#include <3ds.h>
#include <stdbool.h>

// Two text consoles: the top screen says what's going on, the bottom one asks.
void ui_init(void);
void ui_exit(void);
void ui_top(const char *title, const char *fmt, ...);   // the Bunny says a new thing (title + text)
void ui_mood(const char *move);                           // his move for the next ui_top ("TalkApologize_M00"...)
void ui_reveal(void);   // a long start-up step: the black start ends here, so its screen shows
bool ui_work_closed(void);  // the app is being closed while a ui_work job runs: the job should stop
void ui_black(void);    // both screens fade to black and stay black (like a restart) until ui_unblack()
void ui_unblack(void);
void ui_say(const char *fmt, ...);                       // add a line to the top screen
void ui_progress(const char *what, double done, double total, double speed_kib);
void ui_hold(const char *what, u64 since);               // keep a quick download's screen up until it's been read
// Long work with nothing to read: job runs in its own thread while the Bunny keeps moving, with one bar
// at the bottom. The job says how many steps there are and ticks them off (a download fills its step).
void ui_work(void (*job)(void *), void *arg);
// a short wait (a check online): the job runs in its own thread while the Bunny jumps; no bar
void ui_wait(void (*job)(void *), void *arg);
void ui_work_steps(int steps);
void ui_work_tick(void);
int  ui_choose(const char *question, const char **options, int count);  // -1 = B
bool ui_yes(const char *question);                        // A yes, B no
void ui_ok(const char *fmt, ...);                         // wait for A
bool ui_keyboard(const char *hint, char *out, size_t size, bool password);
bool ui_quit_requested(void);

// The mode switcher on the helper's main screen (proxyless testers): Nintendo | BadgeCade | Pretendo squares,
// the usual buttons under them, and Confirm once something changed. mode: 0 Nintendo, 1 Pretendo.
// badgecade: without the proxy; proxy: BadgeCade through the proxy (only offered when can_proxy, the app's own Wi-Fi
// proxy); neither: BadgeCade off
typedef struct { int mode, cur_mode; bool badgecade, cur_badgecade, proxy, cur_proxy, can_proxy; } UiSwitch;
#define UI_CONFIRM 100
#define UI_UPDATE 102  // ui_choose / ui_switcher: the Update button in the bar was picked
void ui_update_button(bool on);  // show Update in the bar's right corner (a new version is downloaded)
#define UI_WAKE 101  // ui_choose / ui_switcher: the flag given to ui_wake_on turned true (nothing was picked)
void ui_wake_on(volatile bool *flag);  // NULL: off
void ui_quiet(bool on);
void ui_start_black(void);  // black and silent until the first choice / OK / keyboard / switcher  // this thread never draws (a background job)
int ui_switcher(UiSwitch *sw, const char **options, int count);  // -1 = B, UI_CONFIRM, or an option's index
