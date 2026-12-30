// A simulated 3DS runs the app's real decisions (source/proxyless_choice.c) for every way on and off the proxy.
// cc -std=c11 -Wall -Wextra -Werror source/proxyless_choice.c tests/test_proxyless_choice.c -o T && ./T
#include "../source/proxyless_choice.h"
#include <assert.h>
#include <stdio.h>

typedef struct {
    bool file, off_file, optin_no, plain_proxy_on;  // the app's files and notes
    bool installed, active;                         // the account patch: on the SD card, running in this start
    bool turned_off, live;                          // live: the account patch goes into the running module at once
    bool proxy_saved, proxy_live;                   // in the Wi-Fi settings; in use (only after a restart)
    bool linked, fits, plain;                       // Network ID there; the patches fit; the player wants plain Nintendo
} Console;

// a player on BadgeCade never opens the game with neither the proxy nor the running account patch (022-2882)
static void play(Console *c) {
    if (c->plain) return;
    assert(c->proxy_live || c->active);
}
static void restart(Console *c) { c->active = c->installed; c->proxy_live = c->proxy_saved; }
static void patches(Console *c) {
    c->installed = c->file && c->fits;
    if (!c->installed) c->active = false;
    else if (c->live) c->active = true;
}
static void back_on(Console *c) { c->off_file = c->optin_no = c->plain_proxy_on = false; c->file = true; }

static void open_app(Console *c) {
    switch (choice_at_start(c->off_file || c->optin_no, c->proxy_saved, c->plain_proxy_on)) {
    case START_BACK_ON: back_on(c); break;
    case START_FINISH_OFF: c->proxy_saved = c->plain_proxy_on = false; break;
    case START_KEEP: break;
    }
    c->file = !c->off_file && !c->optin_no;  // the server's answer: everyone may have it
    patches(c);
    struct proxy_facts f = {c->file, c->off_file, c->installed, c->fits, c->active, c->turned_off, true, c->proxy_saved};
    switch (choice_proxy_step(&f)) {
    case PROXY_OFF: c->proxy_saved = false; c->turned_off = true; break;
    case PROXY_OFF_AGAIN: c->proxy_saved = false; break;
    case PROXY_BACK_NOT_ALLOWED: c->proxy_saved = true; c->turned_off = false; break;
    case PROXY_WAIT_FOR_RESTART: case PROXY_KEEP: break;
    }
}
static void setup_again(Console *c) {  // a first setup: the patches, and a restart; never the proxy
    c->plain = false;
    if (c->off_file || c->optin_no) { back_on(c); patches(c); }
    restart(c);
}
static void switcher(Console *c, bool badgecade, bool wifi_fails) {
    bool was = c->file || c->proxy_saved;
    bool changes = choice_switch_changes(badgecade, was, false, false, c->file);
    c->plain = !badgecade;
    if (changes && badgecade) { back_on(c); patches(c); }
    if (changes && !badgecade) {
        c->off_file = c->optin_no = true;
        c->file = c->turned_off = false;
        if (wifi_fails) c->plain_proxy_on = c->proxy_saved;
        else c->proxy_saved = false;
        patches(c);
    }
    if (changes && badgecade && c->installed && c->fits) { c->proxy_saved = false; c->turned_off = true; }
    restart(c);
}
static Console fresh(void) {
    Console c = {.proxy_saved = true, .linked = true, .fits = true};
    restart(&c);
    return c;
}
static void days(Console *c, int n) {
    for (int i = 0; i < n; i++) { open_app(c); play(c); restart(c); play(c); }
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
    for (int i = 0; i < 8; i++) { open_app(&c); restart(&c); }
    assert(c.off_file && c.optin_no && !c.file && !c.installed && !c.proxy_saved);

    setup_again(&c);  // set up again: the patches come back, then the proxy goes
    assert(!c.off_file && !c.optin_no && c.installed && c.active && !c.proxy_saved);
    play(&c);
    days(&c, 3);
    assert(without_proxy(&c));

    for (int live = 0; live < 2; live++) {  // stuck since an older app: by itself
        c = (Console){.off_file = true, .optin_no = true, .live = live, .proxy_saved = true, .linked = true, .fits = true};
        restart(&c);
        open_app(&c);
        assert(c.file && c.installed && c.proxy_saved == !live);
        days(&c, 3);
        assert(without_proxy(&c));

        c = (Console){.off_file = true, .optin_no = true, .live = live, .proxy_saved = true, .linked = true, .fits = true};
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

    c = fresh();  // off once is off for good: a patch that is gone for a moment, or weeks without playing, never bring it back
    days(&c, 3);
    c.fits = false;
    open_app(&c);
    assert(!c.proxy_saved && c.turned_off);
    c.proxy_saved = true;  // on by hand while the patches don't fit: it's all this 3DS has, so it stays
    restart(&c);
    open_app(&c);
    assert(c.proxy_saved);
    play(&c);
    c.fits = true;
    for (int i = 0; i < 12; i++) { open_app(&c); restart(&c); }
    assert(without_proxy(&c));
    c.proxy_saved = true;  // back on by hand, or by an older app
    open_app(&c);
    assert(without_proxy(&c));

    c = fresh();  // the account patch goes into the running module: one opening is enough, without a restart
    c.live = true;
    open_app(&c);
    assert(without_proxy(&c));
    play(&c);

    c = (Console){.file = true, .installed = true, .proxy_saved = true, .linked = true, .fits = true};  // an older app's safety net
    restart(&c);
    open_app(&c);
    assert(without_proxy(&c));
    puts("PASS");
    return 0;
}
