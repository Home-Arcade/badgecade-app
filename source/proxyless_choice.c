#include "proxyless_choice.h"

enum start_choice choice_at_start(bool switched_off, bool our_proxy_on, bool proxy_off_failed) {
    if (!switched_off || !our_proxy_on) return START_KEEP;
    return proxy_off_failed ? START_FINISH_OFF : START_BACK_ON;
}

bool choice_switch_changes(bool badgecade, bool was_badgecade, bool proxy, bool was_proxy, bool proxyless_file) {
    return badgecade != was_badgecade || proxy != was_proxy || (badgecade && !proxyless_file);
}

enum proxy_step choice_proxy_step(const struct proxy_facts *f) {
    bool complete = f->installed && f->complete;
    if (f->proxyless_file && complete && !f->turned_off && (!f->fallback || f->ready))
        return f->active ? PROXY_OFF : PROXY_WAIT_FOR_RESTART;
    if (f->proxyless_file && complete && f->turned_off && !f->fallback && f->mine && f->proxy_on) return PROXY_OFF_AGAIN;
    if (f->proxyless_file && f->turned_off && f->manifest && !complete && f->mine && !f->proxy_on) return PROXY_BACK_PATCH_GONE;
    if (f->proxyless_file && f->installed && f->turned_off && !f->ready) return PROXY_COUNT_OPENING;
    if (!f->proxyless_file && f->turned_off && !f->off_file) return PROXY_BACK_NOT_ALLOWED;
    return PROXY_KEEP;
}

bool choice_count_restarts(bool linked, bool was_unlinked) { return linked && was_unlinked; }
