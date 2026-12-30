// setup_applies as it was in app 3.1.2 (commit 3ade597): the conditions every 3.x before 3.1.6 knows. For
// test_older_apps.py; don't update it with the app.
bool setup_applies(json_t *fix, const SysInfo *info) {
    json_t *when = json_object_get(fix, "when");
    if (!json_is_object(when)) return true;
    const char *s;
    if ((s = str(when, "exists")) && !sys_exists(s)) return false;
    if ((s = str(when, "not_exists")) && sys_exists(s)) return false;
    if ((s = str(when, "style_not")) && !strcmp(s, sys_exists(STYLE_SD_PATH) ? "original" : "badgecade")) return false;
    if ((s = str(when, "game")) && (!info->game || strcmp(s, info->game))) return false;
    if ((s = str(when, "console_not")) && !strcmp(s, info->region)) return false;
    if ((s = str(when, "language")) && strcmp(s, info->language)) return false;
    json_t *not_languages = json_object_get(when, "language_not");
    size_t i;
    json_t *v;
    json_array_foreach(not_languages, i, v)
        if (json_is_string(v) && !strcmp(json_string_value(v), info->language)) return false;
    if ((s = str(when, "home"))) {
        char mine[17];
        snprintf(mine, sizeof mine, "%016llX", info->home_title);
        if (strcasecmp(s, mine)) return false;
    }
    // a code patch only fits one version of the game's update (title version, e.g. 5136 = 1.3.1)
    json_t *gu = json_object_get(when, "game_update");
    if (json_is_integer(gu) && json_integer_value(gu) != info->game_update) return false;
    json_t *hv = json_object_get(when, "home_version");
    if (json_is_integer(hv) && json_integer_value(hv) != info->home_version) return false;
    json_t *nv = json_object_get(when, "nim_version");
    if (json_is_integer(nv) && json_integer_value(nv) != info->nim_version) return false;
    json_t *av = json_object_get(when, "act_version");
    if (json_is_integer(av) && json_integer_value(av) != info->act_version) return false;
    json_t *bv = json_object_get(when, "boss_version");
    if (json_is_integer(bv) && json_integer_value(bv) != info->boss_version) return false;
    return true;
}
