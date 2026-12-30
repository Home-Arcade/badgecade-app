#include "proxyless_choice.h"

enum start_choice choice_at_start(bool switched_off, bool our_proxy_on, bool proxy_off_failed) {
    if (!switched_off || !our_proxy_on) return START_KEEP;
    return proxy_off_failed ? START_FINISH_OFF : START_BACK_ON;
}

bool choice_switch_changes(bool badgecade, bool was_badgecade, bool proxy, bool was_proxy, bool proxyless_file) {
    return badgecade != was_badgecade || proxy != was_proxy || (badgecade && !proxyless_file);
}

// Only ever off: the app used to put the proxy back on by itself (Badge Arcade not played for a while, or a patch it had
// taken off itself for a moment), and 3DSes got stuck on it. The one way back is the server ending BadgeCade without it.
enum proxy_step choice_proxy_step(const struct proxy_facts *f) {
    bool complete = f->installed && f->complete;
    if (f->proxyless_file && complete && !f->turned_off) return f->active ? PROXY_OFF : PROXY_WAIT_FOR_RESTART;
    // (with the patches gone, a proxy the player put on by hand is all they have: it stays)
    if (f->proxyless_file && complete && f->active && f->turned_off && f->mine && f->proxy_on) return PROXY_OFF_AGAIN;
    if (!f->proxyless_file && f->turned_off && !f->off_file) return PROXY_BACK_NOT_ALLOWED;
    return PROXY_KEEP;
}
