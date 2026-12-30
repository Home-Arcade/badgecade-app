/* From app 3.1.7 (commit 8080fcd), as players have it; the same through 3.1.11. For test_week_swap.py. */
static bool game_patch_waits(json_t *fix, json_t *done) {
    const char *id = json_string_value(json_object_get(fix, "id"));
    return hold_game_patch && id && !strncmp(id, "proxyless-game-", 15) && !json_object_get(done, id);
}
static bool game_patch_off_for_now(json_t *fix, json_t *done) {
    const char *id = json_string_value(json_object_get(fix, "id"));
    return hold_game_patch && !keep_game_patch && id && !strncmp(id, "proxyless-game-", 15) && json_object_get(done, id);
}
static int auto_fix_action(json_t *fix, json_t *done, json_t *versions, const SysInfo *info) {
    const char *id = json_string_value(json_object_get(fix, "id"));
    if (!id) return 0;
    bool fits = setup_applies(fix, info), has = json_object_get(done, id) != NULL;
    if (has && game_patch_off_for_now(fix, done)) return 1;
    if (has && fits) {  // edited since it went on (a version seen for the first time just gets noted)
        if (fix_file_replaced(fix)) return 3;
        // its records were in a file another fix replaced since (Badge Arcade's code.ips, downloaded whole):
        // only for fixes that ask for it, so older ones behave as before
        if (json_is_true(json_object_get(fix, "keep_records")) && setup_ips_missing(fix)) return 3;
        const char *had = json_string_value(json_object_get(versions, id));
        char now[12];
        fix_version(fix, now);
        return had && strcmp(had, now) ? 3 : 0;
    }
    // the same game at another version: a patch for a second game on this 3DS stays
    const char *for_game = json_string_value(json_object_get(json_object_get(fix, "when"), "game"));
    bool same_game = for_game && info->game && !strcmp(for_game, info->game);
    // (a fix for no game in particular, like the proxyless system patches, comes off when it no longer fits at all)
    if (has && !fits && (same_game || !for_game) && json_is_true(json_object_get(fix, "undo_when_unfit"))) return 1;
    if (!has && fits && game_patch_waits(fix, done)) return 0;
    return !has && fits && (json_is_true(json_object_get(fix, "auto")) || auto_if_free(fix)) ? 2 : 0;
}
static bool variant_on(json_t *state, const SysInfo *info, json_t *main_fix, const char *id) {
    if (setup_applies(main_fix, info)) return false;
    json_t *done = json_object_get(state, "fixes");
    size_t i;
    json_t *fix;
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix) {
        const char *of = json_string_value(json_object_get(fix, "variant"));
        const char *vid = json_string_value(json_object_get(fix, "id"));
        if (of && vid && !strcmp(of, id) && setup_applies(fix, info) && json_object_get(done, vid)) return true;
    }
    return false;
}
static bool proxyless_complete(json_t *state, const SysInfo *info) {
    if (!info || !info->game || !manifest) return false;
    if (!info->luma_external_running) {
        log_line("proxyless: Luma external module loading is not active this boot; keeping the proxy enabled");
        return false;
    }
    char home[17];
    snprintf(home, sizeof home, "%016llX", (unsigned long long)info->home_title);
    json_t *done = json_object_get(state, "fixes");
    size_t i;
    json_t *fix;
    int needed = 0, for_this_home = 0, for_this_game = 0;
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix) {
        const char *id = json_string_value(json_object_get(fix, "id"));
        if (!id || strncmp(id, "proxyless-", 10)) continue;
        json_t *when = json_object_get(fix, "when");
        const char *game = json_string_value(json_object_get(when, "game"));
        const char *for_home = json_string_value(json_object_get(when, "home"));
        if (game && strcmp(game, info->game)) continue;          // another region's Badge Arcade
        if (for_home && strcasecmp(for_home, home)) continue;    // another region's HOME Menu
        needed++;
        if (for_home) for_this_home++;
        if (game) for_this_game++;
        if (!json_object_get(done, id) && !variant_on(state, info, fix, id)) {
            log_line("proxyless: %s isn't on (another version here?): the proxy stays", id);
            return false;
        }
    }
    // a HOME Menu or Badge Arcade nobody made patches for (a Korean/Chinese/Taiwanese 3DS): its purchase screen and
    // Theme Shop would still go to Nintendo, so it stays on the proxy
    if (!for_this_home || !for_this_game) log_line("proxyless: no patches for this HOME Menu %s / game %s: the proxy stays", home, info->game);
    return needed > 0 && for_this_home > 0 && for_this_game > 0;
}
