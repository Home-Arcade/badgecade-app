// When BadgeCade works without the proxy, when on it, and when it's off: only the decisions, so tests/test_proxyless_choice.c
// can run them for every case (no system calls here).
#pragma once
#include <stdbool.h>

// at every start, and after setup: does "BadgeCade off" (the mode switcher) still hold?
enum start_choice {
    START_KEEP,        // nothing to change
    START_BACK_ON,     // BadgeCade's proxy is on again since: the player uses BadgeCade, so it's no longer off
    START_FINISH_OFF,  // the switcher couldn't turn the proxy off: try again, it stays off
};
enum start_choice choice_at_start(bool switched_off, bool our_proxy_on, bool proxy_off_failed);

// the switcher's Confirm: do BadgeCade's patches and proxy change? Also when BadgeCade was on only by its proxy
// (no "proxyless" file), which the switcher shows as on.
bool choice_switch_changes(bool badgecade, bool was_badgecade, bool proxy, bool was_proxy, bool proxyless_file);

// the proxy, after the patches
enum proxy_step {
    PROXY_KEEP,
    PROXY_WAIT_FOR_RESTART,  // the account patch runs from the next start: the proxy stays on until then
    PROXY_OFF,               // the patches run: the proxy goes off
    PROXY_OFF_AGAIN,         // it came back on by itself
    PROXY_BACK_NOT_ALLOWED,  // the server ended it
};
struct proxy_facts {
    bool proxyless_file, off_file;     // the files "proxyless" and "proxyless-off"
    bool installed, complete, active;  // the account patch is on; every patch is; the account patch runs in this start
    bool turned_off;                   // the app turned the proxy off
    bool mine, proxy_on;               // the app wrote the Wi-Fi's proxy; it's on
};
enum proxy_step choice_proxy_step(const struct proxy_facts *f);
