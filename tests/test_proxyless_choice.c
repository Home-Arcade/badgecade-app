// A simulated 3DS runs the app's real decisions (source/proxyless_choice.c) for every way on and off the proxy.
// cc -std=c11 -Wall -Wextra -Werror source/proxyless_choice.c tests/test_proxyless_choice.c -o T && ./T
#include "../source/proxyless_choice.h"
#include <assert.h>
#include <stdio.h>

typedef struct {
    bool file, off_file, optin_no, plain_proxy_on;  // the app's files and notes
    bool installed, active;                         // the account patch: on the SD card, running in this start
    bool turned_off, fallback, ready, unlinked;
    bool proxy_saved, proxy_live;                   // in the Wi-Fi settings; in use (only after a restart)
    bool linked, fits, plain;                       // Network ID there; the patches fit; the player wants plain Nintendo
    int openings, hours;
} Console;

// a player on BadgeCade never opens the game with neither the proxy nor the running account patch (022-2882)
static void play(Console *c) {
    if (c->plain) return;
    assert(c->proxy_live || c->active);
    if (c->active && c->linked) c->ready = true;
}
static void restart(Console *c) { c->active = c->installed; c->proxy_live = c->proxy_saved; }
static void patches(Console *c) {
    c->installed = c->file && c->fits;
    if (!c->installed) c->active = false;
}
static void back_on(Console *c) { c->off_file = c->optin_no = c->plain_proxy_on = false; c->file = true; }

static void open_app(Console *c) {
    switch (choice_at_start(c->off_file || c->optin_no, c->proxy_saved, c->plain_proxy_on)) {
    case START_BACK_ON: back_on(c); break;
    case START_FINISH_OFF: c->proxy_saved = c->plain_proxy_on = false; break;
    case START_KEEP: break;
    }
    c->file = !c->off_file && !c->optin_no;  // the server's answer: everyone may have it
    bool ran = c->active;
    patches(c);
    struct proxy_facts f = {c->file, c->off_file, c->installed, c->fits, ran && c->installed, c->turned_off, c->fallback, c->ready,
                            true, c->proxy_saved, true};
    switch (choice_proxy_step(&f)) {
    case PROXY_OFF: c->proxy_saved = false; c->turned_off = true; c->fallback = false; c->openings = c->hours = 0; break;
    case PROXY_OFF_AGAIN: c->proxy_saved = false; c->openings = c->hours = 0; break;
    case PROXY_BACK_PATCH_GONE: case PROXY_BACK_NOT_ALLOWED: c->proxy_saved = true; c->turned_off = false; break;
    case PROXY_COUNT_OPENING:
        if (choice_count_restarts(c->linked, c->unlinked)) c->openings = c->hours = 0;
        c->unlinked = !c->linked;
        if (++c->openings >= 4 && c->hours >= 6) { c->proxy_saved = true; c->turned_off = false; c->fallback = true; }
        break;
    case PROXY_WAIT_FOR_RESTART: case PROXY_KEEP: break;
    }
}
static void setup_again(Console *c) {  // it writes the proxy, puts the patches on and restarts
    c->proxy_saved = true;
    c->plain = false;
    if (c->off_file || c->optin_no) { back_on(c); c->fallback = false; patches(c); }
    restart(c);
}
static void switcher(Console *c, bool badgecade, bool wifi_fails) {
    bool was = c->file || c->proxy_saved;
    bool changes = choice_switch_changes(badgecade, was, false, false, c->file);
    c->plain = !badgecade;
    if (changes && badgecade) { back_on(c); c->fallback = false; patches(c); }
    if (changes && !badgecade) {
        c->off_file = c->optin_no = true;
        c->file = c->turned_off = false;
        if (wifi_fails) c->plain_proxy_on = c->proxy_saved;
        else c->proxy_saved = false;
        patches(c);
    }
    if (changes && badgecade && c->installed && c->fits) { c->proxy_saved = false; c->turned_off = true; c->openings = 0; }
    restart(c);
}
static Console fresh(void) {
    Console c = {.proxy_saved = true, .linked = true, .fits = true};
    restart(&c);
    return c;
}
static void days(Console *c, int n) {
    for (int i = 0; i < n; i++) { open_app(c); play(c); restart(c); play(c); c->hours += 24; }
}
static bool without_proxy(const Console *c) { return c->file && c->active && c->turned_off && !c->proxy_saved && !c->off_file; }

int main(void) {
    Console c = fresh();  // 022-2882: patches put on now, the game opened without a restart
    open_app(&c);
    assert(c.installed && !c.active && c.proxy_saved);
    play(&c);
    open_app(&c);
    assert(c.proxy_saved);  // opening the app again without a restart isn't enough
    days(&c, 3);
    assert(without_proxy(&c));

    switcher(&c, false, false);  // plain Nintendo or Pretendo stays plain
    for (int i = 0; i < 8; i++) { open_app(&c); restart(&c); c.hours += 24; }
    assert(c.off_file && c.optin_no && !c.file && !c.installed && !c.proxy_saved);

    setup_again(&c);  // set up again: the patches come back, then the proxy goes
    assert(!c.off_file && !c.optin_no && c.installed && c.proxy_live);
    play(&c);
    days(&c, 3);
    assert(without_proxy(&c));

    for (int fallback = 0; fallback < 2; fallback++) {  // stuck since an older app: by itself
        c = (Console){.off_file = true, .optin_no = true, .fallback = fallback, .proxy_saved = true, .linked = true, .fits = true};
        restart(&c);
        open_app(&c);
        assert(c.file && c.installed && c.proxy_saved);
        days(&c, 3);
        assert(without_proxy(&c));

        c = (Console){.off_file = true, .optin_no = true, .fallback = fallback, .proxy_saved = true, .linked = true, .fits = true};
        restart(&c);
        switcher(&c, true, false);  // or with the switcher, where BadgeCade already looked on
        assert(c.file && c.installed && !c.off_file && !c.optin_no);  // Confirm itself did it, not the next start
        play(&c);
        days(&c, 2);
        assert(without_proxy(&c));
    }
    c = (Console){.optin_no = true, .proxy_saved = true, .linked = true, .fits = true};  // only the answer was left
    restart(&c);
    days(&c, 3);
    assert(without_proxy(&c));

    switcher(&c, true, false);  // already on: Confirm for the account alone changes nothing
    assert(without_proxy(&c));

    c = fresh();  // the switcher couldn't turn the proxy off: off at the next start, not back on
    switcher(&c, false, true);
    assert(c.proxy_saved);
    open_app(&c);
    assert(!c.proxy_saved && c.off_file && !c.file);

    c = fresh();  // the patches don't fit this 3DS: it stays on the proxy, set up again or not
    c.fits = false;
    days(&c, 6);
    assert(c.proxy_saved && !c.turned_off);
    c.off_file = c.optin_no = true;
    days(&c, 6);
    assert(c.proxy_saved && !c.turned_off && !c.off_file);

    c = fresh();  // a system update later: back on the proxy, and off again once the patches fit
    days(&c, 3);
    c.fits = false;
    open_app(&c);
    assert(c.proxy_saved && !c.turned_off);
    c.fits = true;
    restart(&c);
    days(&c, 3);
    assert(without_proxy(&c));

    // the safety net: no sign-in without the proxy after 4 openings and 6 hours
    c = fresh();
    open_app(&c); restart(&c); open_app(&c); restart(&c);
    assert(without_proxy(&c));
    for (int i = 0; i < 4; i++) { c.ready = false; c.hours += 24; open_app(&c); }
    assert(c.fallback && c.proxy_saved && !c.turned_off);
    open_app(&c);
    assert(c.proxy_saved);  // stays until a sign-in is seen
    restart(&c);
    days(&c, 2);
    assert(without_proxy(&c));

    c = fresh();  // no Network ID for the first openings; the count starts over with it
    c.linked = false;
    open_app(&c); restart(&c); open_app(&c); restart(&c);
    c.hours = 24;
    open_app(&c); open_app(&c); open_app(&c);
    assert(!c.fallback);
    c.linked = true;
    open_app(&c);
    assert(!c.fallback && c.openings == 1);
    days(&c, 2);
    assert(without_proxy(&c));
    c = fresh();  // but never an ID: the proxy still comes back
    c.linked = false;
    for (int i = 0; i < 8; i++) { open_app(&c); restart(&c); c.hours += 24; }
    assert(c.fallback && c.proxy_saved);

    // every mix of facts: the proxy only goes off with all patches on and the account patch running (or already off)
    for (int m = 0; m < 1 << 11; m++) {
#define B(n) (bool)(m >> n & 1)
        struct proxy_facts f = {B(0), B(1), B(2), B(3), B(4), B(5), B(6), B(7), B(8), B(9), B(10)};
        enum proxy_step s = choice_proxy_step(&f);
        if (s == PROXY_OFF) assert(f.proxyless_file && f.installed && f.complete && f.active);
        if (s == PROXY_OFF_AGAIN) assert(f.proxyless_file && f.installed && f.complete && f.turned_off);
        if (!f.proxyless_file) assert(s == PROXY_KEEP || s == PROXY_BACK_NOT_ALLOWED);
    }
    puts("PASS");
    return 0;
}
