// BadgeCade: the Bunny sets a 3DS up for BadgeCade, then stays as a small helper
// (proxy off/on, check again, uninstall). What to install comes from
// badgecade.com/app/setup.json, so new fixes need no new app; a newer app installs itself.
#include <ctype.h>
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "livepatch.h"
#include "log.h"
#include "autoreport.h"
#include "badge_list.h"
#include "diagnostics.h"
#include "luma_dumps.h"
#include "luma_nand.h"
#include "luma_old.h"
#include "music.h"
#include "net.h"
#include "nnid.h"
#include "notify.h"
#ifdef NNID_TEST_UNBIND
#define NNID_TEST 1
#else
#define NNID_TEST 0
#endif
#include "login_answer.h"
#include "proxyless_choice.h"
#include "setup.h"
#include "sl_forward.h"
#include "sl_core.h"
#include "sl_glue.h"
#include "spotpass_tidy.h"
#include "sys.h"
#include "luma_bin.h"
#include "ui.h"
#include "update.h"
#include "wifi.h"

static json_t *manifest;
static bool proxyless_in_background;  // the start-up check (bg_run) asks the proxyless question this time
static bool uninstalled;              // no update goes in on the way out
static bool handed_over;              // the updater takes over when the app closes (the new version opens after it)
static char proxy_host[64] = PROXY_HOST;
static int proxy_port = PROXY_PORT;

// which proxy address works from here: the public one, or (on the network the server is on, where
// the router doesn't loop back to its own public address) the one for that network
static long choose_proxy(const char *user, const char *password) {
    json_t *p = json_object_get(manifest, "proxy");
    const char *host = json_string_value(json_object_get(p, "host"));
    int port = (int)json_integer_value(json_object_get(p, "port"));
    snprintf(proxy_host, sizeof proxy_host, "%s", host ? host : PROXY_HOST);
    proxy_port = port > 0 ? port : PROXY_PORT;
    long code = net_proxy_test(proxy_host, proxy_port, user, password, 8);
    if (code == 200 || code == 407) return code;
    json_t *lan = json_object_get(p, "lan");
    const char *lan_host = json_string_value(json_object_get(lan, "host"));
    int lan_port = (int)json_integer_value(json_object_get(lan, "port"));
    if (lan_host && lan_port > 0) {
        long lan_code = net_proxy_test(lan_host, lan_port, user, password, 4);
        if (lan_code == 200) {
            log_line("proxy: using the local address %s (the public one didn't answer from here)", lan_host);
            snprintf(proxy_host, sizeof proxy_host, "%s", lan_host);
            proxy_port = lan_port;
            return lan_code;
        }
    }
    return code;
}

// setup's last two steps, run in the background (ui_wait) so the screen stays alive
struct proxy_job { const char *user, *password; long code; };

static void proxy_job_run(void *arg) {
    struct proxy_job *job = arg;
    job->code = choose_proxy(job->user, job->password);
}

struct wifi_job {
    const int *slots;
    int count;
    const char *user, *password;
    bool backed_up, ok[3];
    char error[160], slot_error[3][160];
};

static void wifi_job_run(void *arg) {
    struct wifi_job *job = arg;
    if (!(job->backed_up = wifi_backup(HOME_DIR))) {
        snprintf(job->error, sizeof job->error, "%s", wifi_error());
        return;
    }
    for (int k = 0; k < job->count && k < 3; k++) {
        job->ok[k] = wifi_set_proxy(job->slots[k], proxy_host, proxy_port, job->user, job->password);
        if (!job->ok[k]) snprintf(job->slot_error[k], sizeof job->slot_error[k], "%s", wifi_error());
    }
}

static const char *region_name(const char *r) {
    return !strcmp(r, "USA") ? "America" : !strcmp(r, "EUR") ? "Europe" : !strcmp(r, "JPN") ? "Japan"
         : !strcmp(r, "AUS") ? "Australia" : !strcmp(r, "KOR") ? "Korea" : r;
}

// ---- the login: an existing one, checked, or a new one made here
static const char *discord_name, *discord_region;  // sent along with the next login check (ask_discord)
static bool discord_role;  // the last login check: this login already has a region role on the Discord

// This 3DS's own BadgeCade login ("app login", handed out by the server, 31 random characters): later starts never need
// the password from the Wi-Fi proxy settings (a proxyless 3DS may have none there). Kept in the state file as
// "app_token": it is never the password, works only with this 3DS's number and certificate, and a new password ends it.
// A login made with only a username has it as its key, also in the Wi-Fi proxy password (the proxy safety net).
static char got_app_token[40];          // the last login call's new app login
static bool got_app_login, got_passwordless;
static char device_cert_b64[600];
static unsigned long device_number;
static bool device_known;

// on the main thread (system calls): this 3DS's number and certificate, sent with login calls
static void device_warm(void) {
    if (device_known) return;
    device_known = true;
    device_number = nnid_device_id();
    if (!nnid_device_cert(device_cert_b64, sizeof device_cert_b64)) device_cert_b64[0] = 0;
}

// a one-time sign-in code ("My password" on the player's other 3DS: 8 letters) instead of a password (12 or more)
static bool is_signin_code(const char *text) {
    size_t n = strlen(text);
    return n >= 6 && n <= 10;
}

static void add_device(json_t *body) {
    if (!device_known || !device_number) return;
    json_object_set_new(body, "device_id", json_integer((json_int_t)device_number));
    json_object_set_new(body, "device_cert", json_string(device_cert_b64));
}

static enum login_answer last_login_answer;  // what account_call's answer means: a "no", or no answer at all
static bool account_call(const char *path, const char *user, const char *password, char *message, size_t size) {
    bool check = !strcmp(path, "/api/app/check");
    json_t *body = json_pack("{s:s}", "username", user);
    if (!password[0] && !strcmp(path, "/api/app/create"))  // only a username: this 3DS is the key
        json_object_set_new(body, "passwordless", json_true());
    else if (!password[0] && check)  // is this 3DS the key of that login already? (the app was uninstalled, its files lost)
        json_object_set_new(body, "this_console", json_true());
    else
        json_object_set_new(body, check && is_signin_code(password) ? "code" : "password", json_string(password));
    add_device(body);
    if (discord_name && !strcmp(path, "/api/app/check")) {
        json_object_set_new(body, "discord", json_string(discord_name));
        json_object_set_new(body, "region", json_string(discord_region));
    }
    if (!strcmp(path, "/api/app/check")) {  // the console's own Network ID details: its profile (022-2421)
        json_t *console = nnid_console_info();
        if (console) json_object_set_new(body, "console", console);
    }
    char *text = json_dumps(body, JSON_COMPACT);
    json_decref(body);
    char url[128];
    snprintf(url, sizeof url, "%s%s", ACCOUNTS, path);
    long status = 0;
    char *answer = net_post_json(url, text, &status);
    memset(text, 0, strlen(text));
    free(text);
    message[0] = 0;
    got_app_token[0] = 0;
    got_app_login = got_passwordless = false;
    last_login_answer = LOGIN_NO_ANSWER;
    if (!answer) {
        snprintf(message, size, "I couldn't reach badgecade.com. Is your Wi-Fi on?");
        return false;
    }
    json_t *reply = json_loads(answer, 0, NULL);
    memset(answer, 0, strlen(answer));
    free(answer);
    const char *said = json_string_value(json_object_get(reply, "message"));
    if (said) snprintf(message, size, "%s", said);
    json_t *verdict = json_object_get(reply, "ok");
    last_login_answer = login_answer(true, status, json_is_boolean(verdict), json_is_true(verdict));
    bool ok = last_login_answer == LOGIN_WORKS;
    discord_role = json_is_true(json_object_get(reply, "discord_role"));
    if (ok) {
        const char *token = json_string_value(json_object_get(reply, "app_token"));
        if (token && strlen(token) < sizeof got_app_token) snprintf(got_app_token, sizeof got_app_token, "%s", token);
        got_app_login = json_is_true(json_object_get(reply, "app_login"));
        got_passwordless = json_is_true(json_object_get(reply, "passwordless"));
    }
    json_decref(reply);
    return ok;
}

// what get_login found, for the state file (it has no state of its own)
static char pending_app_token[40];
static int pending_passwordless = -1;

static void app_login_keep(json_t *state) {
    if (pending_app_token[0]) json_object_set_new(state, "app_token", json_string(pending_app_token));
    if (pending_passwordless >= 0) json_object_set_new(state, "passwordless", json_boolean(pending_passwordless));
    memset(pending_app_token, 0, sizeof pending_app_token);
    pending_passwordless = -1;
    state_save(state);
}

// right after a login call: what to keep. secret = what was sent (it becomes the app login when the server says so)
static void app_login_note(const char *secret) {
    if (got_app_token[0]) snprintf(pending_app_token, sizeof pending_app_token, "%s", got_app_token);
    else if (got_app_login && secret) snprintf(pending_app_token, sizeof pending_app_token, "%s", secret);
    pending_passwordless = got_passwordless;
}

// The real password never stays on the 3DS: BadgeCade is proxyless, and the proxy settings are only its fallback.
// Every Wi-Fi connection that carries this login gets this 3DS's app login as its proxy password instead (the proxy
// takes it: accounts /internal/verify). Main thread (system settings). Quiet: a connection that can't be written keeps
// what it had, and the next start tries again.
static void wifi_keep_app_login(json_t *state) {
    const char *user = json_string_value(json_object_get(state, "username"));
    const char *token = json_string_value(json_object_get(state, "app_token"));
    if (!user || !user[0] || !token || strlen(token) < 20 || strlen(token) > 31) return;
    for (int i = 0; i < 3; i++) {
        WifiSlot w;
        if (!wifi_read(i, &w) || !w.set || !w.proxy_pass[0] || strcasecmp(w.proxy_user, user)) continue;
        if (!strcmp(w.proxy_pass, token)) continue;
        bool done = wifi_set_proxy_login(i, w.proxy_host, w.proxy_port, w.proxy_user, token) && wifi_read(i, &w) &&
                    !strcmp(w.proxy_pass, token);
        log_line("wifi: connection %d keeps the app login instead of the password: %s", i + 1, done ? "done" : wifi_error());
    }
}

// the player's region role on the BadgeCade Discord (United States, Europe, Japan): the console's
// region is known, the Discord name is asked once (the Bunny bot gives the role)
#define DISCORD_FILE HOME_DIR "/discord"
static void ask_discord(const char *user, const char *password) {
    FILE *f = fopen(DISCORD_FILE, "r");
    if (f) { fclose(f); return; }  // asked before
    if (discord_role) return;  // has a region role on the Discord already
    SysInfo info;
    sys_detect(&info);
    const char *role = !info.region ? NULL : !strcmp(info.region, "USA") ? "United States" : !strcmp(info.region, "EUR") ? "Europe"
                     : !strcmp(info.region, "JPN") ? "Japan" : NULL;
    if (!role) return;
    char name[40] = "";
    for (;;) {
        ui_mood("TalkRecommend_M00");
        ui_top("The BadgeCade Discord", "Are you on the BadgeCade Discord? Tell me your Discord username and I'll give you "
               "the %s role there!", role);
        const char *options[] = {"Type my Discord name", "Skip"};
        if (ui_choose("Get your region role?", options, 2) != 0) break;
        if (!ui_keyboard("Discord username", name, sizeof name, false)) continue;
        char message[200];
        discord_name = name;
        discord_region = info.region;
        ui_top("The BadgeCade Discord", "Just a sec!");
        bool ok = account_call("/api/app/check", user, password, message, sizeof message);
        discord_name = discord_region = NULL;
        if (ok) {
            ui_mood("TalkGladSmile_M00");
            ui_top("Done!", "You'll get the %s role in a minute or so. (You have to be on the server, of course!)", role);
            ui_ok("Next");
            break;
        }
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "%s", message[0] ? message : "That didn't work.");
        ui_ok("Try again");
    }
    f = fopen(DISCORD_FILE, "w");  // asked: not again
    if (f) { fputs(name, f); fclose(f); }
}

// What the server takes for a new login (portal/server.py USERNAME and PASSWORD), checked here
// so a player hears it before typing the password twice: about half of all first tries were
// refused for a short password.
static bool username_fits(const char *name) {
    size_t n = strlen(name);
    if (n < 4 || n > 24) return false;
    for (; *name; name++)
        if (!isalnum((unsigned char)*name) && *name != '_' && *name != '-') return false;
    return true;
}

static bool password_fits(const char *password) {
    size_t n = strlen(password);
    if (n < 12 || n > 31) return false;
    for (; *password; password++)
        if (*password < '!' || *password > '~') return false;
    return true;
}

// One field at a time: a slip is typed again on the spot, with what was wrong still on the top screen.
static bool ask_username(char *user, size_t size, bool fresh) {
    for (;;) {
        if (!ui_keyboard("BadgeCade username", user, size, false)) return false;
        if (!fresh || username_fits(user)) return true;
        ui_mood("TalkEmbarrass_M00");
        ui_top("Oops!", "A username has 4 to 24 letters and numbers. No spaces or accents, but _ and - are fine.");
        ui_ok("Try again");
    }
}

static bool ask_password(char *password, size_t size, bool fresh, const char *title) {
    for (;;) {
        password[0] = 0;
        if (!ui_keyboard(fresh ? "Password (12 to 31 characters)" : "Password", password, size, true)) return false;
        if (!fresh) return true;
        ui_mood("TalkEmbarrass_M00");
        if (strlen(password) < 12) {
            ui_top("Oops!", "That password has %d characters and it needs at least 12. Let's try that again.", (int)strlen(password));
        } else if (!password_fits(password)) {
            ui_top("Oops!", "A password has 12 to 31 letters, numbers and symbols like ! or #. No spaces, accents or emoji.");
        } else {
            char again[32] = "";
            ui_mood("TalkRecommend_M00");
            ui_top(title, "Now the same password once more, so I know it's typed right.");
            if (!ui_keyboard("The password once more", again, sizeof again, true)) return false;
            if (!strcmp(again, password)) return true;
            ui_mood("TalkEmbarrass_M00");
            ui_top("Oops!", "Those two passwords weren't the same. Let's try that again.");
        }
        ui_ok("Try again");
    }
}

// the login check runs in its own thread so the Bunny keeps moving
struct account_job { const char *path, *user, *password; char *message; size_t size; bool ok; };

static void account_job_run(void *arg) {
    struct account_job *job = arg;
    job->ok = account_call(job->path, job->user, job->password, job->message, job->size);
}

static bool get_login(char *user, size_t user_size, char *password, size_t password_size) {
    char message[200];
    device_warm();
    for (;;) {
        ui_mood("ActAskTiltHead_M00");
        ui_top("Your BadgeCade login", "Do you have a BadgeCade login? It's the username and password you made in me "
               "(or on badgecade.com before). It's not your Nintendo Network ID!");
        const char *options[] = {"Yes, I have one", "No, make me one!", "Back"};
        int pick = ui_choose("Do you have a BadgeCade login?", options, 3);
        if (pick < 0 || pick == 2) return false;
        bool fresh = pick == 1;
        if (fresh) {
            ui_mood("TalkRecommend_M00");
            ui_top("A new login", "Pick a username of 4 to 24 letters and numbers. That's all: this 3DS is your key, so "
                   "there's no password to remember!");
        }
        if (!ask_username(user, user_size, fresh)) continue;
        password[0] = 0;
        // a login without a password on this same 3DS: nothing to type, also after an uninstall
        bool known = false;
        if (!fresh) {
            ui_top("Checking your login...", "Just a sec!");
            struct account_job here = {"/api/app/check", user, password, message, sizeof message, false};
            ui_wait(account_job_run, &here);
            known = here.ok && got_app_token[0] && strlen(got_app_token) < password_size;
        }
        if (!fresh && !known) {
            ui_mood("TalkRecommend_M00");
            ui_top("Your login", "Type your password. No password? On the 3DS you play BadgeCade on, open me and pick "
                   "\"My password\": I'll show you a sign-in code to type here instead.");
            if (!ask_password(password, password_size, false, "Your login") || !password[0]) continue;
        }
        ui_top(fresh ? "Making your login..." : "Checking your login...", "Just a sec!");
        struct account_job job = {fresh ? "/api/app/create" : "/api/app/check", user, password, message, sizeof message, false};
        if (known) job.ok = true;
        else ui_wait(account_job_run, &job);
        if (job.ok) {
            bool by_code = !fresh && (known || is_signin_code(password));
            app_login_note(by_code ? NULL : password);
            // only a username, or a sign-in code: the app login is what goes in the Wi-Fi proxy settings
            size_t key_len = strlen(got_app_token);
            if ((fresh || by_code) && key_len && key_len < password_size) memcpy(password, got_app_token, key_len + 1);
            else if (fresh || by_code) got_app_token[0] = 0;  // doesn't fit: treated as no key (asked again below)
            if ((fresh || by_code) && !got_app_token[0]) {
                ui_mood("TalkApologize_M00");
                ui_top("Hmm...", "I couldn't get this 3DS's key from my arcade. Try again in a moment!");
                ui_ok("Try again");
                continue;
            }
            ui_mood("TalkGladSmile_M00");
            ui_top(fresh ? "Your login is ready!" : "That's the one!",
                   fresh ? "Welcome to BadgeCade, %s! Nothing to remember: this 3DS is your key." : "Hi, %s! Your login works.", user);
            ui_ok("Next");
            ask_discord(user, password);
            return true;
        }
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "%s", message[0] ? message : fresh ? "I couldn't make that login." : "That username or password didn't work.");
        ui_ok("Try again");
    }
}

// ---- which Wi-Fi connections get the proxy
static int pick_slots(int *slots) {
    WifiSlot w[3];
    int saved[3], n = 0;
    for (int i = 0; i < 3; i++)
        if (wifi_read(i, &w[i]) && w[i].set) saved[n++] = i;
    if (!n) return 0;
    if (n == 1) { slots[0] = saved[0]; return 1; }
    char labels[4][64];
    const char *options[4];
    snprintf(labels[0], sizeof labels[0], "All %d of them", n);
    options[0] = labels[0];
    for (int k = 0; k < n; k++) {
        snprintf(labels[k + 1], sizeof labels[k + 1], "Only %s", w[saved[k]].ssid[0] ? w[saved[k]].ssid : "(no name)");
        options[k + 1] = labels[k + 1];
    }
    ui_mood("ActAskTiltHead_M00");
    ui_top("Your Wi-Fi", "You've got %d Wi-Fi connections saved. Which ones do you play BadgeCade on?", n);
    int pick = ui_choose("Set up the proxy on...", options, n + 1);
    if (pick <= 0) { memcpy(slots, saved, n * sizeof *slots); return n; }
    slots[0] = saved[pick - 1];
    return 1;
}

static json_t *find_fix(const char *id) {
    size_t i;
    json_t *fix;
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix)
        if (!strcmp(json_string_value(json_object_get(fix, "id")) ?: "", id)) return fix;
    return NULL;
}

// ---- the safe way: the Bunny tells you what to enter in System Settings
static void show_manual_steps(const char *user, const char *password) {
    ui_mood("TalkRecommend_M00");
    ui_top("Wi-Fi, step 1 of 3", "Open System Settings, then Internet Settings, then Connection Settings. Pick the connection you play on, "
           "tap Change Settings, then the arrow on the right until you see Proxy Settings.");
    ui_ok("Next");
    ui_mood("TalkEarnest_M00");
    ui_top("Wi-Fi, step 2 of 3", "Proxy Settings: choose Yes, then Detailed Setup.\n\nProxy: %s\nPort: %d\nAuthentication: Yes\n"
           "Username: %s\nPassword: %s", proxy_host, proxy_port, user && *user ? user : "(your BadgeCade login)",
           password && *password ? password : "(your BadgeCade password)");
    ui_ok("Next");
    ui_mood("TalkGladSmile_M00");
    ui_top("Wi-Fi, step 3 of 3", "Save, then run the Connection Test. If it works, you're done! Do the same on every Wi-Fi connection you play on.");
    ui_ok("Done");
}

// ---- setup: the Bunny checks the 3DS, installs what it needs and sets the proxy
static bool badgecade_proxy_live(json_t *state);
static void make_network_id(json_t *state, bool automatic);
static bool set_proxy(json_t *state, bool on);
static bool badgecade_switched_off(json_t *state);
static void badgecade_back_on(json_t *state);
static void note_act_installed(json_t *state);
static void auto_fixes(json_t *state, const SysInfo *info);
static bool proxy_is_on(json_t *state);

// which version of a fix is on this 3DS: a hash of its install steps ("version" in setup.json goes with them)
static void fix_version(json_t *fix, char out[12]) {
    char *text = json_dumps(json_object_get(fix, "install"), JSON_COMPACT | JSON_SORT_KEYS);
    u32 hash = 2166136261u;
    for (const char *p = text ?: ""; *p; p++) hash = (hash ^ (unsigned char)*p) * 16777619u;
    const char *version = json_string_value(json_object_get(fix, "version")) ?: "";
    for (const char *p = version; *p; p++) hash = (hash ^ (unsigned char)*p) * 16777619u;
    free(text);
    snprintf(out, 12, "%08lx", (unsigned long)hash);
}

static json_t *fix_versions(json_t *state) {
    json_t *versions = json_object_get(state, "fix_versions");
    if (!json_is_object(versions)) { versions = json_object(); json_object_set_new(state, "fix_versions", versions); }
    return versions;
}

static void note_fix_version(json_t *versions, json_t *fix) {
    char now[12];
    fix_version(fix, now);
    json_object_set_new(versions, json_string_value(json_object_get(fix, "id")), json_string(now));
}

struct steps_job { json_t *steps; const char *name; bool ok; };

static void steps_job_run(void *arg) {
    struct steps_job *job = arg;
    ui_work_steps(json_array_size(job->steps));
    job->ok = setup_run_steps(job->steps, job->name);
}

static bool run_steps_with_bar(json_t *steps, const char *name) {
    struct steps_job job = {steps, name, false};
    ui_work(steps_job_run, &job);
    return job.ok;
}

// 022-5540 / 022-2882 / 022-2421 right after the proxyless patches first went on (over 30 players): Luma puts a game patch on the next time Badge Arcade opens, but the account patch
// (a system module) only after the 3DS restarts. A player who went into Badge Arcade in between had a game talking
// to BadgeCade's own servers with an unpatched account module, and its sign-in failed. So a proxyless game patch
// that isn't on yet waits until the account patch is running (it went on before this boot, Luma's external modules
// loaded); until then the plain game signs in through the proxy as before. The switcher restarts right after its
// patches (auto_quiet), so it doesn't wait.
static bool hold_game_patch;
static bool proxyless_act_active(json_t *state);
static bool act_lost_this_start(json_t *state);
static bool keep_game_patch;  // put on earlier, and stays although it would wait now
static bool auto_quiet;
static void decide_game_patch_hold(json_t *state, const SysInfo *info) {
    bool was = hold_game_patch;
    hold_game_patch = !auto_quiet && !livepatch_ready() && !(info->luma_external_running && proxyless_act_active(state));
    // Nimbus replaced the account patch and the proxy is off: this start has neither with or without the game patch, and
    // the next start has all of it again, so taking it off (and the proxy back on) would only cost a second restart
    keep_game_patch = act_lost_this_start(state) && json_is_true(json_object_get(state, "proxyless_off"));
    if (hold_game_patch && !was) log_line("proxyless: game patch waits until the account patch runs (after a restart)");
}
// Badge Arcade's own patch, or the one that stands in for it with the weekly download through Cloudflare (WEEK_FILE)
static bool is_game_patch(const char *id) {
    return id && (!strncmp(id, "proxyless-game-", 15) || !strncmp(id, "pl-game-week-", 13));
}
static bool game_patch_waits(json_t *fix, json_t *done) {
    const char *id = json_string_value(json_object_get(fix, "id"));
    return hold_game_patch && is_game_patch(id) && !json_object_get(done, id);
}
// 022-5540 on 3.0.0: a game patch that went on earlier stays in force
// while the account patch isn't running this boot (Luma's external modules off, or the account patch put on only this
// boot by an older app), so Badge Arcade signs in with a patched game and an unpatched account module. It comes off
// until the account patch runs; the game then signs in through the proxy (kept on), and it goes back on by itself.
static bool game_patch_off_for_now(json_t *fix, json_t *done) {
    const char *id = json_string_value(json_object_get(fix, "id"));
    return hold_game_patch && !keep_game_patch && is_game_patch(id) && json_object_get(done, id);
}

struct setup_job {
    json_t *done, *versions;
    const SysInfo *info;
    int failed;
    struct { char name[64], why[160]; } failures[8];
};

static void setup_fixes_job(void *arg) {
    struct setup_job *job = arg;
    size_t i;
    json_t *fix;
    int steps = 0;
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix)
        if (setup_applies(fix, job->info) && !game_patch_waits(fix, job->done))
            steps += json_array_size(json_object_get(fix, "install"));
    ui_work_steps(steps);
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix) {
        if (!setup_applies(fix, job->info) || game_patch_waits(fix, job->done)) continue;
        const char *id = json_string_value(json_object_get(fix, "id"));
        const char *name = json_string_value(json_object_get(fix, "name")) ?: id;
        if (setup_run_steps(json_object_get(fix, "install"), name)) {
            // keep how to undo it, so uninstalling works offline too
            json_object_set(job->done, id, json_object_get(fix, "remove"));
            note_fix_version(job->versions, fix);
        } else {
            if (job->failed < 8) {
                snprintf(job->failures[job->failed].name, sizeof job->failures[0].name, "%s", name);
                snprintf(job->failures[job->failed].why, sizeof job->failures[0].why, "%s", setup_error());
            }
            job->failed++;
        }
    }
}

static u64 back_to_game;  // a game sent the player here for a check, and gets opened again after it
static void want_restart(const char *why);
static void luma_files_sync(json_t *state, const SysInfo *info);

// Luma keeps the settings of an older version (or of a 3DS started from its internal memory) where I can't
// write them. Its own menu always can.
#define LUMA_BY_HAND "BadgeCade needs Luma game patching, which I can't switch on for you on this 3DS. Turn it off, " \
    "hold SELECT and turn it on. Tick \"Enable loading external FIRMs and modules\" and \"Enable game patching\", " \
    "then press START to save."  // (both: without the first one the sign-in patches don't load, 022-5540)

// The mark a repair of Luma's external modules leaves. 3.1.5 and older wrote "true" and never cleared it, so when they
// went off again later the 3DS stayed on 022-5540: that old mark no longer counts.
#define LUMA_EXTERNAL_MARK 2
static bool luma_external_repaired(const json_t *state) {
    return json_integer_value(json_object_get(state, "luma_external_restored")) == LUMA_EXTERNAL_MARK;
}

// Luma's external modules, for the sign-in patches (account and SSL) that are on the SD card: without them those don't
// load. Works from the next start. True when it also switched game patching on (Luma 10-12, both in one file).
static bool luma_external_fix(json_t *state, const SysInfo *info) {
    // No more offer to turn off Luma's external modules: that switch also stops Nimbus's account
    // patch, so the 3DS loses its Network ID and games show 022-5540. A 3DS where an earlier BadgeCade turned
    // it off (its backup of config.ini is there) gets it back on, once.
    // 37 of 42 recent 022-5540 reports (20 players) had external modules off with no backup from us. A 3DS
    // with an account patch (act, 0004013000003802: Nimbus's, or our proxyless-account one in the same file) needs them
    // for its Network ID, so it gets them back too.
    // The SSL patch BadgeCade puts on (ssl, 0004013000002F02) is a sysmodule patch too, and Luma 13 loads
    // those only with external modules on: without it HTTPS through the proxy never works (022-5540/2421). 9 of 19
    // players with them off had account errors vs 22 of 144 with them on. Same rule as the account patch.
    // Setup only switched on game patching, so its own restart came up without these patches: 36 of 127
    // new consoles got 022-5540 within a day (8 of 343 that had external modules on already). Setup runs this too now.
    bool bin_patching_on = false;  // switched on in config.bin together with external modules (below)
    bool nimbus_act = sys_exists("/luma/sysmodules/0004013000003802.ips");
    bool ssl_patch = sys_exists("/luma/sysmodules/0004013000002F02.ips");
    if (info->luma_ini && !info->luma_external &&
        (nimbus_act || ssl_patch || sys_exists("/luma/config.ini.badgecade-external-modules-backup")) &&
        !luma_external_repaired(state)) {
        if (sys_luma_external_enable()) {
            json_object_set_new(state, "luma_external_restored", json_integer(LUMA_EXTERNAL_MARK));
            state_save(state);
            log_line("luma: external modules back on (%s; 022-5540)", nimbus_act ? "the account patch needs them" :
                     ssl_patch ? "the SSL patch needs them" : "an earlier BadgeCade turned them off");
            want_restart("Luma's external modules are back on, so your Network ID works again after a restart.");
        } else {
            log_line("luma: couldn't turn external modules back on");
        }
    }
    // Luma 10-12 keep it in /luma/config.bin (bit 2): a player's Luma 10.3 had patching but no external modules, 022-5540.
    if (!info->luma_ini && !info->luma_nand && info->luma_major >= 10 && info->luma_major < 13 &&
        !(info->luma_config & (1u << LUMA_BIN_EXTERNAL_BIT)) && (nimbus_act || ssl_patch) &&
        !luma_external_repaired(state)) {
        u32 running = info->luma_config;
        bool patching_off = !(running & (1u << LUMA_BIN_PATCHING_BIT));
        if (sys_luma_bin_set_bit(running, LUMA_BIN_EXTERNAL_BIT)) {
            json_object_set_new(state, "luma_external_restored", json_integer(LUMA_EXTERNAL_MARK));
            state_save(state);
            log_line("luma: %u.%u external modules switched on in /luma/config.bin (%s needs them; 022-5540)",
                     info->luma_major, info->luma_minor, nimbus_act ? "the account patch" : "the SSL patch");
            // game patching below compares the file with the running word: give it the word now in the file
            if (patching_off) {
                SysInfo with_external = *info;
                with_external.luma_config = running | 1u << LUMA_BIN_EXTERNAL_BIT;
                if (sys_luma_bin_enable(with_external.luma_config)) {
                    bin_patching_on = true;
                    json_object_set_new(state, "luma_changed", json_true());
                    log_line("luma: %u.%u game patching switched on in /luma/config.bin", info->luma_major, info->luma_minor);
                }
            }
            want_restart("Luma's external modules are on now, so your Network ID works after a restart.");
        } else {
            log_line("luma: couldn't switch external modules on in /luma/config.bin");
        }
    }
    return bin_patching_on;
}

// Title-level BadgeCade patches need game patching. External module loading is global: it goes on only for the patches
// luma_external_fix looks for, as it can activate unrelated third-party sysmodule patches.
static void luma_check(json_t *state, const SysInfo *info) {
    if (back_to_game) return;
    // 7 of 114 consoles had them off again later (Luma's settings rewritten, often with a Luma update) and
    // stayed on 022-5540, as this ran once per 3DS. A start with them running ends that repair, so the next one may run.
    if (info->luma_external_running && json_object_get(state, "luma_external_restored")) {
        json_object_del(state, "luma_external_restored");
        state_save(state);
    }
    bool bin_patching_on = luma_external_fix(state, info);
    if (info->luma_running != 0) return;
    if (info->luma_nand) {  // its settings are in nand:/rw/luma/config.ini, which nand_luma_sync keeps on
        log_line("luma: %u.%u started from CTRNAND; game patching set in its settings there, on from the next start",
                 info->luma_major, info->luma_minor);
        return;
    }
    bool in_file = info->luma_ini && info->luma_patching;
    bool was_in_file = in_file;  // on in the file, yet this start runs without it: this Luma doesn't use the file as it is
    if (info->luma_ini && !in_file && sys_luma_enable()) {
        json_object_set_new(state, "luma_changed", json_true());
        in_file = true;
    }
    if (bin_patching_on) in_file = true;
    else if (!info->luma_ini && info->luma_major >= 10 && info->luma_major < 13 && sys_luma_bin_enable(info->luma_config)) {
        json_object_set_new(state, "luma_changed", json_true());
        log_line("luma: %u.%u game patching switched on in /luma/config.bin", info->luma_major, info->luma_minor);
        in_file = true;
    }
    log_line("luma: %u.%u game patching (file: %s, at this start: %s, external modules left unchanged)", info->luma_major,
             info->luma_minor, in_file ? "on" : info->luma_ini ? "off" : "none",
             was_in_file ? "on" : info->luma_ini ? "off" : "none");
    if (in_file) return;  // switched on in Luma's file: they work from the next start (no restart question)
    ui_mood("TalkEarnest_M00");
    ui_top("Luma settings", LUMA_BY_HAND);
    ui_ok("OK");
}

// Games and themes that had lost their ticket (see sys.c) are back: say so once, when it happens.
static void tickets_told(const SysInfo *info) {
    if (!info->tickets_restored) return;
    log_line("tickets: %s", info->tickets);
    if (back_to_game) return;
    ui_mood("TalkGladSmile_M00");
    ui_top("Fixed something!", "%lu of the things installed on your 3DS had lost their licence, so they wouldn't start or "
           "had gone missing. I put the licences back. If something is still missing from the HOME Menu, restart your 3DS.",
           (unsigned long)info->tickets_restored);
    ui_ok("OK");
}

static void proxyless_check(json_t *state, const SysInfo *info);
static void auto_fixes(json_t *state, const SysInfo *info);
static void note_act_installed(json_t *state);
static bool startup_batch;
static char restart_why[600];

// Setup restarted the 3DS for the proxy before the account patch was on the SD card: whether it may go on is the server's
// answer, and only the next start asked for it. That patch then waited for a second restart nobody was told about, so
// the first game got its sign-in from another server (022-2482, 022-5540, 004-3003, 022-2421: most of the reports of
// (players were also without the proxy after that restart). Asked for and put on
// here, it runs after setup's own restart. The game's patch still waits for it (decide_game_patch_hold).
static void patches_before_restart(json_t *state, const SysInfo *info) {
    if (json_object_get(json_object_get(state, "fixes"), "proxyless-account") || badgecade_switched_off(state)) return;
    ui_mood("TalkEarnest_M00");
    ui_top("Setting things up!", "Almost done! Don't turn your 3DS off, okay?");
    proxyless_check(state, info);
    if (!sys_exists(PROXYLESS_FILE)) return;
    startup_batch = true;  // (setup restarts by itself: no question from in here)
    auto_fixes(state, info);
    note_act_installed(state);
    startup_batch = false;
    restart_why[0] = 0;
    log_line("setup: account patch %s before the restart",
             json_object_get(json_object_get(state, "fixes"), "proxyless-account") ? "on" : "not on");
}

// 022-5432: mixed up accounts were only looked for at the next start, and put right from the one after that.
// Last thing before setup's restart: moving Friends takes the 3DS offline.
static void accounts_before_restart(json_t *state) {
    if (!nnid_fix_accounts()) return;
    ui_top("One moment!", "I'm putting your 3DS's accounts in order. Don't turn your 3DS off, okay?");
    bool moved = nnid_move_friends();
    log_line("setup: the 3DS's accounts were mixed up (022-5432): %s", moved ? "Friends moved" : "account changed");
    state_save(state);
}

static void setup(json_t *state, bool again) {
    ui_mood(again ? "TalkNod_M00" : "TalkGreetingsWaveHand_M00");
    ui_top(again ? "Let's check everything!" : "Hey there! Howdy!",
           again ? "I'll look over your 3DS again and fix anything that's missing."
                 : "I'm the Bunny from Badge Arcade! I'll get your 3DS ready for BadgeCade: "
                   "I check your system, install what it needs and set up your Wi-Fi. It only takes a minute!");
    const char *go[] = {"Let's go!", again ? "Back" : "Not now"};  // the Back pill when it's from More options
    if (ui_choose(again ? "Check everything?" : "Ready?", go, 2) != 0) return;

    SysInfo info;
    sys_detect(&info);
    tickets_told(&info);
    char game_line[120];
    if (info.game) snprintf(game_line, sizeof game_line, "from %s%s", region_name(info.game), info.game_update ? "" : " (needs its update!)");
    else snprintf(game_line, sizeof game_line, "not found!");
    ui_mood(info.game ? "TalkNod_M00" : "TalkDisappoint_M00");
    ui_top("Here's what I found", "Your 3DS: %s (HOME Menu v%u)\nBadge Arcade: %s\nLuma settings: %s",
           region_name(info.region), info.home_version, game_line,
           info.luma_running == 1 || (info.luma_ini && info.luma_patching) ? "game patching is on"
           : info.luma_ini ? "I'll enable game patching" : "you'll need to enable game patching");
    if (!info.game) {
        const char *options[] = {"Set up anyway", "Back"};
        if (ui_choose("I can't find Badge Arcade on your 3DS. Install it first! Want me to set up the rest anyway?", options, 2) != 0) return;
    } else {
        ui_ok("Next");
        if (!info.game_update) {  // the game refuses to play without its update (026-2404)
            ui_mood("TalkEarnest_M00");
            ui_top("One thing first", "Your Badge Arcade still needs its free update, or it won't let you play. Get it from the "
                   "Nintendo eShop now, before the proxy goes on: the eShop only works without it. (Already set up? Pick "
                   "\"Turn the proxy off\" in me, update, then turn it back on.)");
            ui_ok("OK");
        }
    }

    // "Check everything again" must preserve the proxyless setup. This pass
    // still downloads fixes and verifies the BadgeCade app login directly,
    // but must not prompt to configure or test the legacy Wi-Fi proxy.
    bool proxyless_setup = again && sys_exists(PROXYLESS_FILE) &&
                           json_is_true(json_object_get(state, "proxyless_off")) &&
                           !json_is_true(json_object_get(state, "proxyless_fallback"));  // (back on the proxy for safety)
    char user[40] = "", password[33] = "";
    const char *saved_user = json_string_value(json_object_get(state, "username"));
    if (saved_user) snprintf(user, sizeof user, "%s", saved_user);
    // "Check everything again": the login is already on this 3DS (the Wi-Fi proxy settings keep its password, also
    // with the proxy turned off), so don't make the player type it again; ask only when it no longer works
    bool have_login = false;
    if (again && user[0]) {
        for (int i = 0; i < 3 && !password[0]; i++) {
            WifiSlot w;
            if (wifi_read(i, &w) && w.proxy_pass[0] && !strcasecmp(w.proxy_user, user))
                snprintf(password, sizeof password, "%s", w.proxy_pass);
        }
        // no login in the Wi-Fi settings (proxyless, a new connection): this 3DS's own app login
        const char *token = json_string_value(json_object_get(state, "app_token"));
        if (!password[0] && token && strlen(token) < sizeof password) snprintf(password, sizeof password, "%s", token);
        if (password[0]) {
            char message[200];
            device_warm();
            struct account_job job = {"/api/app/check", user, password, message, sizeof message, false};
            for (;;) {
                ui_work(account_job_run, &job);
                if (last_login_answer != LOGIN_NO_ANSWER) break;
                // no answer isn't a "no": the login stays, and nobody is asked for it or offered a new one (18 players,
                // 2026-12: most had no internet at that moment)
                log_line("check everything: no answer about the saved login, keeping it");
                ui_mood("TalkThinkCrossHand_M00");
                ui_top("Hmm...", "I couldn't reach my arcade, so I can't check everything right now. Your login is still "
                       "saved!\n\nIs your Wi-Fi on? Try again in a moment.");
                const char *options[] = {"Try again", "Back"};
                if (ui_choose("Try again?", options, 2) != 0 || !aptMainLoop()) {
                    memset(password, 0, sizeof password);
                    return;
                }
            }
            have_login = job.ok;
            if (have_login) {
                app_login_note(password);
                app_login_keep(state);
            }
            log_line("check everything: saved login %s", have_login ? "works" : "refused, asking");
        }
        if (!have_login) password[0] = 0;
    }
    if (!have_login && get_login(user, sizeof user, password, sizeof password)) {
        have_login = true;
        app_login_keep(state);
    }

    int slots[3], slot_count = 0;
    bool manual = true;
    if (have_login && !proxyless_setup) {
        // writing the Wi-Fi settings for you is new and only tried on a few 3DS so far: the safe way is first
        ui_mood("ActAskTiltHead_M00");
        ui_top("Your Wi-Fi", "The BadgeCade proxy goes in your Wi-Fi settings. I can put it in for you (I keep a copy of "
               "your old settings first), or show you what to type yourself.");
        const char *modes[] = {"Do it for me", "Show me how"};
        manual = ui_choose("How should we set up your Wi-Fi?", modes, 2) == 1;
        if (!manual) slot_count = pick_slots(slots);
    }
    log_line("setup: v%s, console %s, HOME v%u, game %s (update %u), luma %u.%u ini %d patching %d external %d running %d nand %d, wifi %s",
             APP_VERSION, info.region, info.home_version, info.game ? info.game : "none", info.game_update,
             info.luma_major, info.luma_minor, info.luma_ini, info.luma_patching, info.luma_external, info.luma_running,
             info.luma_nand, manual ? "manual" : "automatic");

    ui_mood("TalkEarnest_M00");
    ui_top("Setting things up!", "Don't turn your 3DS off, okay?");
    mkdir("sdmc:/3ds", 0777);
    mkdir(HOME_DIR, 0777);
    json_t *done = json_object_get(state, "fixes");
    if (!json_is_object(done)) { done = json_object(); json_object_set_new(state, "fixes", done); }
    decide_game_patch_hold(state, &info);
    struct setup_job job = {.done = done, .versions = fix_versions(state), .info = &info};
    ui_work(setup_fixes_job, &job);
    int failed = job.failed;
    for (int f = 0; f < failed && f < 8; f++) {
        ui_mood("TalkApologize_M00");
        ui_top(job.failures[f].name, "That one didn't work: %s", job.failures[f].why);
        ui_ok("Keep going");
    }
    // both settings before setup's restart, so the patches it put on are all in force after it
    bool external_was = luma_external_repaired(state);
    bool bin_patching_on = luma_external_fix(state, &info);
    if (info.luma_ini && !external_was && luma_external_repaired(state)) info.luma_external = true;  // (now in the file)
    luma_files_sync(state, &info);  // (Luma on CTRNAND: also turns both on in its own settings there)
    if (info.luma_ini && !info.luma_patching) {
        ui_top("Luma settings", "Turning on the settings in Luma that BadgeCade needs. They work after a restart!");
        if (sys_luma_enable()) json_object_set_new(state, "luma_changed", json_true());
    } else if (!info.luma_ini && info.luma_running != 1 && !bin_patching_on) {
        ui_mood("TalkEarnest_M00");
        ui_top("Luma settings", LUMA_BY_HAND);
        ui_ok("OK");
    }

    long proxy_code = 0;
    if (have_login && !proxyless_setup) {
        ui_top("One last check...", "Asking my arcade if your login gets through the proxy.");
        // in the background, so the screen and the Bunny keep going (it can take 10 s or more)
        struct proxy_job pj = {user, password, 0};
        ui_wait(proxy_job_run, &pj);
        proxy_code = pj.code;
        if (proxy_code == 407) {
            ui_mood("TalkApologize_M00");
            ui_top("Hmm...", "My arcade didn't accept that login through the proxy. Run me again and check it!");
            ui_ok("OK");
        } else if (proxy_code != 200) {
            char why[160];
            snprintf(why, sizeof why, "%s", net_error()[0] ? net_error() : "no answer");
            ui_mood("TalkThinkCrossHand_M00");
            ui_top("Hmm...", "I couldn't reach the proxy from here (%s). If this 3DS is on the same network as the BadgeCade server, "
                   "tell Neo. Otherwise try again in a moment!", why);
            ui_ok("OK");
        }
    }
    bool proxy_ok = false;
    if (have_login && manual && !proxyless_setup) show_manual_steps(user, password);
    if (slot_count) {
        ui_top("Your Wi-Fi", "Putting BadgeCade's proxy on your Wi-Fi, with your login. "
               "I keep a copy of your old settings, just in case.");
        // in the background too: writing the system settings can take a while on a real 3DS
        struct wifi_job wj = {slots, slot_count, user, password};
        u64 wifi_started = osGetTime();
        ui_wait(wifi_job_run, &wj);
        log_line("wifi: took %llu ms", (unsigned long long)(osGetTime() - wifi_started));
        if (!wj.backed_up) {
            ui_mood("TalkApologize_M00");
            ui_top("Hmm...", "I couldn't save a copy of your Wi-Fi settings (%s), so I left them alone.", wj.error);
            ui_ok("OK");
        } else {
            json_t *set = json_array();
            for (int k = 0; k < slot_count; k++) {
                if (wj.ok[k]) json_array_append_new(set, json_integer(slots[k]));
                else {
                    ui_mood("TalkApologize_M00");
                    ui_top("Hmm...", "%s", wj.slot_error[k]);
                    ui_ok("OK");
                }
            }
            proxy_ok = json_array_size(set) > 0;
            log_line("wifi: set the proxy on %zu connection(s)", json_array_size(set));
            json_object_set_new(state, "slots", set);
            // a 3DS on BadgeCade without the proxy (beta): the login stays in the Wi-Fi settings (for the safety net),
            // the proxy itself stays off
            if (sys_exists("/3ds/BadgeCade/proxyless") && json_is_true(json_object_get(state, "proxyless_off")) &&
                !json_is_true(json_object_get(state, "proxyless_fallback")))
                log_line("proxyless: setup leaves the proxy off: %s", set_proxy(state, false) ? "done" : "failed");
        }
    }
    if (have_login) {
        json_object_set_new(state, "username", json_string(user));
        json_object_set_new(state, "proxy_host", json_string(proxy_host));
        json_object_set_new(state, "proxy_port", json_integer(proxy_port));
        wifi_keep_app_login(state);
    }
    if (proxyless_setup) {
        // Keep every configured Wi-Fi slot proxy-free when checking/fixing a
        // proxyless installation, including slots added since initial setup.
        if (json_array_size(json_object_get(state, "slots")) > 0) {
            if (!set_proxy(state, false))
                log_line("proxyless: check-everything could not confirm proxy off");
            else
                log_line("proxyless: check-everything kept proxy off");
        }
    }
    memset(password, 0, sizeof password);
    if (proxy_ok && badgecade_switched_off(state)) {
        // set up again after BadgeCade was switched off: it's on again, and so are its patches
        log_line("setup: BadgeCade was switched off, on again now");
        badgecade_back_on(state);
        json_object_del(state, "proxyless_fallback");
        auto_fixes(state, &info);  // the account patch runs after the restart; the game's waits for it
        note_act_installed(state);
    }

    json_object_set_new(state, "region", json_string(info.region));
    if (have_login && !proxyless_setup) patches_before_restart(state, &info);
    bool need_id = have_login && !nnid_linked(NULL, 0);
    if (need_id && (livepatch_ready() || badgecade_proxy_live(state))) {  // already reaches BadgeCade: now
        make_network_id(state, true);
        need_id = !nnid_linked(NULL, 0);
    }
    // No login typed in and none from before: Badge Arcade can't go online yet (022-2482 and friends),
    // so setup isn't done and the next start picks it up at the login again.
    bool no_login = !have_login && !saved_user;
    if (!no_login) json_object_set_new(state, "setup_done", json_true());
    json_object_set_new(state, "version", json_string(APP_VERSION));
    state_save(state);
    if (no_login) {
        log_line("setup: stopped without a login");
        ui_mood("TalkEarnest_M00");
        ui_top("Almost there!", "Everything is installed, but Badge Arcade can't go online without a BadgeCade login, "
               "and you'd only get an error in the game.\n\nOpen me again to make your login or type it in. "
               "It's the last step!");
        ui_ok("OK");
        return;
    }
    // 022-2882: a proxy written to the Wi-Fi settings only takes effect when
    // the 3DS connects again (88 of 104 setups: still no proxy in the same boot). Players who skipped "Restart your
    // 3DS" went straight into Badge Arcade with neither the proxy nor the account patch, so its sign-in went to
    // Nintendo's/Pretendo's own servers. A proxy change may restart, so OK restarts here.
    bool restart_now = proxy_ok && proxy_is_on(state) && !badgecade_proxy_live(state);
    ui_mood(failed ? "TalkNod_M00" : "TalkEcstasy_M00");
    ui_top(failed ? "Mostly done!" : "All set!",
           restart_now ? "%s\n\nI'll restart your 3DS now so the proxy works. Then open Badge Arcade. Have fun!\n\n"
                       : "%s\n\nRestart your 3DS, then open Badge Arcade. Have fun!\n\n"
           "From now on I'm just a little helper here: open me to check things again or uninstall.%s",
           proxyless_setup ? "Everything is still set up without the proxy."
           : !manual && !slot_count && have_login ? "You don't have a Wi-Fi connection saved yet, so set one up in System Settings and open me again."
           : proxy_ok ? "Your Wi-Fi is set up with the proxy." : "",
           !need_id ? "" : "\n\nYour 3DS has no Network ID yet. The next time your 3DS starts, open me once more and I'll make it for you.");
    ui_ok(restart_now ? "Restart" : "OK");
    if (restart_now) {
        accounts_before_restart(state);
        log_line("setup: restarting so the new proxy setting is used (022-2882)");
        APT_HardwareResetAsync();
    }
}

// is the 3DS online through BadgeCade's proxy right now? Only then may a Network ID be made: through
// another server (Pretendo, Nintendo) the account module would try to make it there
static bool act_lost_this_start(json_t *state) {
    time_t booted = time(NULL) - (time_t)(svcGetSystemTick() / SYSCLOCK_ARM11);
    return json_integer_value(json_object_get(state, "proxyless_act_lost_at")) >= (json_int_t)booted;
}
// The proxyless account patch is running on this boot: it went on in an earlier session (patches load when the 3DS
// starts). Then the 3DS reaches BadgeCade's sign-in server by itself, and a Network ID can be made without the proxy.
static bool proxyless_act_active(json_t *state) {
    if (!sys_exists("/3ds/BadgeCade/proxyless") || !json_object_get(json_object_get(state, "fixes"), "proxyless-account"))
        return false;
    json_int_t installed = json_integer_value(json_object_get(state, "proxyless_installed_at"));
    time_t booted = time(NULL) - (time_t)(svcGetSystemTick() / SYSCLOCK_ARM11);
    return installed && installed < (json_int_t)booted && !act_lost_this_start(state);
}

// ...or it was switched on in the running module (livepatch.c). Without this the app kept saying "from the next start"
// and left the proxy on for as long as the 3DS wasn't restarted.
static bool act_running(json_t *state) { return livepatch_ready() || proxyless_act_active(state); }

// When the account patch went on, for proxyless_act_active. Noted in the session that puts it on: the mode switcher
// restarts right after its patches, and noting it only at the next start made the patch look newer than that start. The
// app then took the working game patch off with the proxy already off, so Badge Arcade had neither (004-3003 and other
// connection errors; 16 consoles seen, 2026-12).
static void note_act_installed(json_t *state) {
    bool installed = json_object_get(json_object_get(state, "fixes"), "proxyless-account") != NULL;
    bool noted = json_object_get(state, "proxyless_installed_at") != NULL;
    if (installed == noted) return;
    if (installed) json_object_set_new(state, "proxyless_installed_at", json_integer((json_int_t)time(NULL)));
    else json_object_del(state, "proxyless_installed_at");
    state_save(state);
}

static bool badgecade_proxy_live(json_t *state) {
    bool enabled = false, ours = false;
    char host[0x100] = "";
    Result r = acInit();
    if (R_FAILED(r)) { log_result("acInit", (u32)r); return false; }
    r = ACU_GetProxyEnable(&enabled);
    if (R_FAILED(r)) log_result("ACU_GetProxyEnable", (u32)r);
    if (R_SUCCEEDED(r) && enabled) {
        r = ACU_GetProxyHost(host);
        if (R_FAILED(r)) log_result("ACU_GetProxyHost", (u32)r);
    }
    if (enabled && R_SUCCEEDED(r)) {
        const char *mine = json_string_value(json_object_get(state, "proxy_host"));
        ours = strstr(host, "badgecade") || (mine && *mine && !strcasecmp(host, mine));
    }
    acExit();
    log_line("nnid: proxy %s %s", enabled ? host : "off", ours ? "(BadgeCade)" : "");
    return ours || NNID_TEST;  // test builds: the emulator has no Wi-Fi proxy setting to read
}

// ---- a Network ID for consoles whose System Settings can't make one (Korea, China, Taiwan), and in
// the unstable app for any 3DS with none linked (automatic: without asking first)
static void make_id_later(void) {
    ui_mood("TalkNod_M00");
    ui_top("Your Network ID", "Not yet! My patches start working the next time your 3DS is turned on. Open me then, and I'll "
           "make your Network ID by myself.");
    ui_ok("OK");
}

static void make_network_id(json_t *state, bool automatic) {
    const char *login = json_string_value(json_object_get(state, "username"));
    const char *region = json_string_value(json_object_get(state, "region")) ?: "KOR";
    ui_mood("TalkEarnest_M00");
    // through the proxy this boot is still using (also right after the app switched it off: that only counts from
    // the next start), or through BadgeCade's own sign-in server once the proxyless patch runs
    // Without the proxy the account patch must really be running: put on earlier but with Luma's external modules off it
    // isn't, and the request then goes to Nintendo's or Pretendo's server, which refuses it (C8A14E5A, C8A14EE6: 13
    // consoles, 2026-12)
    bool proxy = badgecade_proxy_live(state);
    if (!proxy && !livepatch_ready() && !(proxyless_act_active(state) && sys_external_running())) {
        if (automatic) {
            log_line("nnid: waits, the account patch isn't running on this start");
            return;
        }
        if (json_object_get(json_object_get(state, "fixes"), "proxyless-account")) {
            make_id_later();
            return;
        }
        ui_mood("TalkApologize_M00");
        ui_top("Your Network ID", "I can only make it while your 3DS is online through the BadgeCade proxy. Turn the proxy on "
               "(restart after setting it up), then open me again.");
        ui_ok("OK");
        return;
    }
    if (automatic)
        ui_top("Your Network ID", "Badge Arcade needs a Network ID, and your 3DS has none linked, so I'm making one for you on "
               "BadgeCade!");
    else if (nnid_region_without(region))
        ui_top("Your Network ID", "Badge Arcade needs a Nintendo Network ID, and your 3DS's System Settings can't make one. "
               "I can make one for you on BadgeCade! Your proxy has to be on (restart after setting it up).");
    else
        ui_top("Your Network ID", "Badge Arcade needs a Network ID, and your 3DS has none linked right now. I can make one for you "
               "on BadgeCade! It works with the BadgeCade proxy on. Want one for Pretendo's other games too? Make a Pretendo "
               "account at pretendo.network instead and link it in System Settings.");
    if (!automatic && !ui_yes("Make a Network ID now?")) return;
    ui_top("Your Network ID", "Making it... this can take a few seconds.");
    char id[17], password[18];
    if (nnid_create(login ? login : "player", region, id, sizeof id, password, sizeof password)) {
        json_object_set_new(state, "network_id", json_string(id));
        state_save(state);
        ui_mood("TalkEcstasy_M00");
        if (nnid_password_saved())
            ui_top("Done!", "Your Network ID is %s\nIts password is %s\n\nWrite the password down, just in case. "
                   "Your 3DS remembers it, so Badge Arcade signs in by itself. Now open Badge Arcade!", id, password);
        else
            ui_top("Almost!", "Your Network ID is %s\nIts password is %s\n\nWrite the password down! I couldn't save it on "
                   "your 3DS (%s). Open me again and pick \"Fix Badge Arcade sign-in\".", id, password, nnid_error());
        memset(password, 0, sizeof password);
    } else if (nnid_restart_needed()) {
        ui_mood("TalkNod_M00");
        ui_top("Almost!", "Your 3DS's accounts were mixed up, so I fixed them. Restart your 3DS and open me again, and I'll make "
               "your Network ID.");
    } else if (nnid_no_connection()) {
        log_line("nnid: waits, the SSL patch isn't running on this start");
        make_id_later();
        return;
    } else if (automatic && strstr(nnid_error(), "already has a Network ID")) {
        // the 3DS turned out to have one after all: nothing to make and nothing to tell the player
        log_line("nnid: automatic, but %s", nnid_error());
        return;
    } else {
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "I couldn't make it: %s\n\nCheck that the proxy is on and try again. If it keeps failing, tell Neo the error.", nnid_error());
    }
    ui_ok("OK");
}

// a Network ID without its password saved: Badge Arcade asks for it, and a Korean 3DS has no
// screen to ask with (003-4199)
static void save_network_id_password(void) {
    ui_mood("TalkEarnest_M00");
    ui_top("Badge Arcade sign-in", "Your 3DS has to remember your Network ID's password, or Badge Arcade can't sign in "
           "(error 003-4199). Type the password I showed you when I made your Network ID.");
    char password[18] = "";
    if (!ui_keyboard("Network ID password", password, sizeof password, true) || !password[0]) return;
    ui_top("Badge Arcade sign-in", "Saving it and signing in once to check...");
    if (nnid_save_password(password)) {
        ui_mood("TalkEcstasy_M00");
        ui_top("Fixed!", "Your 3DS remembers the password now. Open Badge Arcade!");
    } else {
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "That didn't work: %s\n\nCheck the password and that the proxy is on, then try again.", nnid_error());
    }
    memset(password, 0, sizeof password);
    ui_ok("OK");
}

// ---- the Bunny fixes it himself (the "actions" of an error in errors.json, tools/app_errors.py)
static bool proxy_is_on(json_t *state);
static void toggle_proxy(json_t *state);

static void fix_for_me(json_t *state, json_t *actions) {
    size_t i;
    json_t *a;
    bool restart = false;
    json_array_foreach(actions, i, a) {
        const char *act = json_string_value(a);
        if (!act) continue;
        log_line("fix for me: %s", act);
        if (!strncmp(act, "fix:", 4)) {  // one of the setup's own fixes
            json_t *fix = find_fix(act + 4);
            SysInfo info;
            sys_detect(&info);
            if (!fix || !setup_applies(fix, &info)) continue;  // nothing to fix here
            const char *name = json_string_value(json_object_get(fix, "name")) ?: act + 4;
            ui_mood("TalkEarnest_M00");
            ui_top(name, "Fixing it...");
            if (run_steps_with_bar(json_object_get(fix, "install"), name)) {
                json_t *done = json_object_get(state, "fixes");
                if (!json_is_object(done)) { done = json_object(); json_object_set_new(state, "fixes", done); }
                json_object_set(done, json_string_value(json_object_get(fix, "id")), json_object_get(fix, "remove"));
                note_fix_version(fix_versions(state), fix);
                state_save(state);
                restart = true;
            } else {
                ui_mood("TalkApologize_M00");
                ui_top(name, "That didn't work: %s", setup_error());
                ui_ok("OK");
            }
        } else if (!strcmp(act, "proxy-login")) {  // the login typed again, into the Wi-Fi he manages
            char user[40] = "", password[32] = "";
            const char *saved = json_string_value(json_object_get(state, "username"));
            if (saved) snprintf(user, sizeof user, "%s", saved);
            if (!get_login(user, sizeof user, password, sizeof password)) return;
            app_login_keep(state);
            json_t *slots = json_object_get(state, "slots");
            if (!json_array_size(slots)) {
                show_manual_steps(user, password);  // he didn't set the Wi-Fi up: show what to type
            } else {
                size_t k;
                json_t *slot;
                json_array_foreach(slots, k, slot)
                    if (!wifi_set_proxy_login((int)json_integer_value(slot), proxy_host, proxy_port, user, password)) {
                        ui_mood("TalkApologize_M00");
                        ui_top("Hmm...", "%s", wifi_error());
                        ui_ok("OK");
                    }
                restart = true;
            }
            json_object_set_new(state, "username", json_string(user));
            state_save(state);
            wifi_keep_app_login(state);
            memset(password, 0, sizeof password);
        } else if (!strcmp(act, "proxy-off")) {  // the eShop and updates need the proxy off
            if (json_array_size(json_object_get(state, "slots")) && proxy_is_on(state)) {
                toggle_proxy(state);  // tells them, offers the restart
                return;
            }
            ui_mood("TalkEarnest_M00");
            ui_top("Proxy off", "Turn the proxy off in System Settings > Internet Settings > your connection > Change Settings "
                   "> Proxy Settings: No. Update in the eShop, then set it back to Yes.");
            ui_ok("OK");
        } else if (!strcmp(act, "nnid-password")) {
            save_network_id_password();
        } else if (!strcmp(act, "check")) {
            setup(state, true);  // every fix that applies; it ends with the restart question
            return;
        }
    }
    ui_mood(restart ? "TalkEcstasy_M00" : "TalkNod_M00");
    ui_top(restart ? "Fixed!" : "All done", restart ? "It works from the next time your 3DS starts. Then try Badge Arcade again!"
                                                     : "There was nothing for me to change here.");
    if (restart) {
        ui_ok("OK");
    } else {
        ui_ok("OK");
    }
}

// ---- error codes: the same answers as badgecade.com/errors (badgecade.com/app/errors.json)
static void lookup_error(json_t *state) {
    static const char *origins[] = {"Badge Arcade", "3DS system", "Other / not sure"};
    ui_mood("ActAskTiltHead_M00");
    int origin_pick = ui_choose("Where did the error appear?", origins, 3);
    if (origin_pick < 0) return;
    const char *origin = origin_pick == 0 ? "badge_arcade" : origin_pick == 1 ? "3ds_system" : "other";
    ui_top("Error lookup", "Type the code shown on the screen, like 022-2421.");
    char typed[24] = "";
    if (!ui_keyboard("Error code, e.g. 022-2421", typed, sizeof typed, false) || !typed[0]) return;
    char digits[8] = "";
    size_t n = 0;
    for (const char *c = typed; *c && n < 7; c++)
        if (*c >= '0' && *c <= '9') digits[n++] = *c;
    digits[n] = 0;
    if (n != 7) {
        ui_top("Error lookup", "I need all 7 digits from the error code to record it accurately.");
        ui_ok("OK");
        return;
    }
    char code[16];
    snprintf(code, sizeof code, "%.3s-%.4s", digits, digits + 3);
    log_line("ERROR_REPORTED origin=%s code=%s capture=manual_user_entry", origin, code);
    ui_top("Error lookup", "Looking up %s...", code);
    // the answers in the 3DS's language when the website has them (errors.<lang>.json, tools/app_errors.py)
    static const char *const languages[] = {"ja", "en", "fr", "de", "it", "es", "zh", "ko", "nl", "pt", "ru", "zh"};
    u8 language = 1;
    CFGU_GetSystemLanguage(&language);
    const char *lang = language < 12 ? languages[language] : "en";
    size_t size = 0;
    char *body = NULL;
    if (strcmp(lang, "en")) {
        char url[96];
        snprintf(url, sizeof url, SITE "/app/errors.%s.json", lang);
        body = net_get(url, &size, NULL);
    }
    if (!body) body = net_get(SITE "/app/errors.json", &size, NULL);
    json_t *root = body ? json_loadb(body, size, 0, NULL) : NULL;
    free(body);
    if (!root) {
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "I couldn't reach badgecade.com (%s). Look it up on badgecade.com/errors, or ask in the Discord!", net_error());
        ui_ok("OK");
        return;
    }
    json_t *found = NULL, *item;
    size_t i, j;
    json_array_foreach(json_object_get(root, "errors"), i, item) {
        json_t *c;
        json_array_foreach(json_object_get(item, "codes"), j, c)
            if (json_is_string(c) && !strcasecmp(json_string_value(c), code)) found = item;
        if (found) break;
    }
    if (!found) {
        ui_mood("TalkThinkCrossHand_M00");
        ui_top("Hmm...", "I don't know %s yet. Ask in the BadgeCade Discord with a photo of the error, and we'll help you out!", code);
        ui_ok("OK");
    } else {
        json_t *steps = json_object_get(found, "steps");
        size_t count = json_array_size(steps);
        json_t *step;
        json_array_foreach(steps, j, step) {
            ui_mood(j == 0 ? "TalkNod_M00" : "TalkEarnest_M00");
            // the code as the title, what it means under it (long descriptions don't fit a title)
            const char *about = json_string_value(json_object_get(found, "title")) ?: "";
            if (count > 1)
                ui_top(code, "%s\nStep %zu of %zu: %s", about, j + 1, count, json_string_value(step));
            else
                ui_top(code, "%s\n%s", about, json_string_value(step));
            ui_ok(j + 1 < count ? "Next" : "Got it");
        }
        json_t *actions = json_object_get(found, "actions");
        if (json_array_size(actions)) {
            // nothing changes without the player's OK, and they see exactly what would change first
            char plan[400] = "";
            size_t k;
            json_t *a;
            json_array_foreach(actions, k, a) {
                const char *act = json_string_value(a) ?: "";
                const char *what = !strncmp(act, "fix:", 4) ? "apply my fix for it on your SD card"
                                 : !strcmp(act, "proxy-login") ? "ask for your BadgeCade login and put it in your Wi-Fi settings"
                                 : !strcmp(act, "proxy-off") ? "turn the proxy off in your Wi-Fi settings"
                                 : !strcmp(act, "nnid-password") ? "save your Network ID's password on this 3DS"
                                 : !strcmp(act, "check") ? "check everything again and fix what's missing" : NULL;
                if (what) snprintf(plan + strlen(plan), sizeof plan - strlen(plan), "\n- %s", what);
            }
            ui_mood("TalkRecommend_M00");
            ui_top(code, "I can fix this for you. With your OK I'll:%s\n\nNothing changes unless you say yes.", plan);
            const char *options[] = {"Yes, fix it", "No thanks"};
            if (ui_choose("Can I make these changes?", options, 2) == 0) {
                json_incref(actions);
                json_decref(root);
                fix_for_me(state, actions);
                json_decref(actions);
                return;
            }
        }
    }
    json_decref(root);
}

// ---- a login made (or another one used) after setup
static void change_login(json_t *state) {
    char user[40] = "", password[32] = "";
    const char *saved = json_string_value(json_object_get(state, "username"));
    if (saved) snprintf(user, sizeof user, "%s", saved);
    if (!get_login(user, sizeof user, password, sizeof password)) return;
    if (saved && strcasecmp(saved, user)) {
        // A device token belongs to the login that opted in; never carry it to a different login.
        json_object_del(state, "diagnostic_token");
        json_object_del(state, "diagnostic_consent_pending");
        // the app login belongs to the old login too: the new one's (from this check) replaces it
        json_object_del(state, "app_token");
        json_object_del(state, "passwordless");
    }
    app_login_keep(state);
    json_object_set_new(state, "username", json_string(user));
    state_save(state);
    json_t *slots = json_object_get(state, "slots");
    if (!json_array_size(slots)) {  // the player typed the Wi-Fi settings: show the new ones
        show_manual_steps(user, password);
        memset(password, 0, sizeof password);
        return;
    }
    size_t i;
    json_t *slot;
    bool ok = true;
    json_array_foreach(slots, i, slot)
        if (!wifi_set_proxy_login((int)json_integer_value(slot), proxy_host, proxy_port, user, password)) {
            ok = false;
            ui_mood("TalkApologize_M00");
            ui_top("Hmm...", "%s", wifi_error());
            ui_ok("OK");
        }
    memset(password, 0, sizeof password);
    wifi_keep_app_login(state);
    if (!ok) return;
    ui_mood("TalkEcstasy_M00");
    ui_top("All set!", "Your Wi-Fi uses the login %s now. It works from the next time your 3DS connects.", user);
    ui_ok("OK");
}

// ---- a new password: proven with the one in the 3DS's proxy settings, or with a reset code from Miiverse
static bool password_call(const char *user, const char *proof_key, const char *proof, const char *fresh,
                          char *message, size_t size) {
    json_t *body = json_pack("{s:s, s:s, s:s}", "username", user, proof_key, proof, "new_password", fresh);
    add_device(body);  // the server hands this 3DS a fresh app login (a new password ends the old ones)
    char *text = json_dumps(body, JSON_COMPACT);
    json_decref(body);
    char url[128];
    snprintf(url, sizeof url, "%s/api/app/password", ACCOUNTS);
    got_app_token[0] = 0;
    long status = 0;
    char *answer = net_post_json(url, text, &status);
    memset(text, 0, strlen(text));
    free(text);
    message[0] = 0;
    if (!answer) {
        snprintf(message, size, "I couldn't reach badgecade.com. Is your Wi-Fi on?");
        return false;
    }
    json_t *reply = json_loads(answer, 0, NULL);
    memset(answer, 0, strlen(answer));
    free(answer);
    const char *said = json_string_value(json_object_get(reply, "message"));
    if (said) snprintf(message, size, "%s", said);
    bool ok = status == 200 && json_is_true(json_object_get(reply, "ok"));
    const char *token = ok ? json_string_value(json_object_get(reply, "app_token")) : NULL;
    if (token && strlen(token) < sizeof got_app_token) snprintf(got_app_token, sizeof got_app_token, "%s", token);
    json_decref(reply);
    return ok;
}

// a login made with only a username: a one-time code for badgecade.com or another 3DS, typed where the password goes
static void show_signin_code(const char *user, const char *token) {
    json_t *body = json_pack("{s:s, s:s}", "username", user, "app_token", token);
    add_device(body);
    char *text = json_dumps(body, JSON_COMPACT);
    json_decref(body);
    ui_top("A sign-in code", "Just a sec!");
    long status = 0;
    char *answer = net_post_json(ACCOUNTS "/api/app/code", text, &status);
    memset(text, 0, strlen(text));
    free(text);
    json_t *reply = answer ? json_loads(answer, 0, NULL) : NULL;
    free(answer);
    const char *code = json_string_value(json_object_get(reply, "code"));
    if (status == 200 && json_is_true(json_object_get(reply, "ok")) && code) {
        ui_mood("TalkGladSmile_M00");
        ui_top("Your sign-in code", "%s\n\nType it where the password goes: on badgecade.com, or in me on your other 3DS "
               "(\"Yes, I have one\"). It works once, for %d minutes.", code,
               (int)json_integer_value(json_object_get(reply, "minutes")));
    } else {
        const char *said = json_string_value(json_object_get(reply, "message"));
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "%s", said ? said : "I couldn't reach badgecade.com. Is your Wi-Fi on?");
    }
    json_decref(reply);
    ui_ok("OK");
}

static void change_password(json_t *state) {
    char user[40] = "", current[33] = "", fresh[32] = "", code[16] = "", message[200];
    const char *saved = json_string_value(json_object_get(state, "username"));
    if (saved) snprintf(user, sizeof user, "%s", saved);
    device_warm();
    const char *token = json_string_value(json_object_get(state, "app_token"));
    if (user[0] && token && json_is_true(json_object_get(state, "passwordless"))) {
        ui_mood("TalkEarnest_M00");
        ui_top("Your login", "%s has no password: this 3DS is its key. For badgecade.com or your other 3DS I can show you a "
               "sign-in code, or you can give your login a password.", user);
        const char *options[] = {"Show a sign-in code", "Give it a password", "Back"};
        int pick = ui_choose("What would you like?", options, 3);
        if (pick == 0) show_signin_code(user, token);
        if (pick != 1) return;
    }
    ui_mood("TalkEarnest_M00");
    ui_top("Your password", "I can give your BadgeCade login a new password, and put it in your Wi-Fi settings too.");
    if (!user[0] && !ui_keyboard("BadgeCade username", user, sizeof user, false)) return;
    // the password the 3DS already has in its proxy settings proves it's you
    for (int i = 0; i < 3; i++) {
        WifiSlot w;
        if (wifi_read(i, &w) && w.proxy_pass[0] && !strcasecmp(w.proxy_user, user)) {
            snprintf(current, sizeof current, "%s", w.proxy_pass);
            break;
        }
    }
    // no password in the Wi-Fi settings (proxyless, or only a username): this 3DS's own app login proves it's you
    if (!current[0] && token && saved && !strcasecmp(saved, user) && strlen(token) < sizeof current)
        snprintf(current, sizeof current, "%s", token);
    ui_mood("TalkRecommend_M00");
    ui_top("A new password", "For %s: 12 to 31 letters, numbers or symbols, no spaces. Write it down!", user);
    if (!ask_password(fresh, sizeof fresh, true, "A new password")) return;
    ui_top("Changing it...", "Just a sec!");
    bool ok = current[0] && password_call(user, "password", current, fresh, message, sizeof message);
    while (!ok) {
        // no password in the Wi-Fi settings, or not the right one: a reset code from Miiverse instead
        ui_mood("TalkEarnest_M00");
        ui_top("A reset code", "%s%sOpen Miiverse with the BadgeCade proxy on, tap My Menu, and pick \"Website password "
               "reset code\". Then type the code here (it works for 15 minutes).",
               message[0] ? message : "", message[0] ? "\n\n" : "");
        code[0] = 0;
        if (!ui_keyboard("Reset code", code, sizeof code, false) || !code[0]) break;
        ui_top("Changing it...", "Just a sec!");
        ok = password_call(user, "code", code, fresh, message, sizeof message);
    }
    memset(current, 0, sizeof current);
    if (!ok) {
        memset(fresh, 0, sizeof fresh);
        return;
    }
    // the new password ended this login's app logins: this 3DS's fresh one
    if (got_app_token[0]) json_object_set_new(state, "app_token", json_string(got_app_token));
    else json_object_del(state, "app_token");
    memset(got_app_token, 0, sizeof got_app_token);
    json_object_set_new(state, "passwordless", json_false());
    state_save(state);
    // the new password into the Wi-Fi connections that use this login
    bool wrote = false, failed = false;
    for (int i = 0; i < 3; i++) {
        WifiSlot w;
        if (!wifi_read(i, &w) || strcasecmp(w.proxy_user, user)) continue;
        if (wifi_set_proxy_login(i, w.proxy_host, w.proxy_port, w.proxy_user, fresh)) wrote = true;
        else failed = true;
    }
    wifi_keep_app_login(state);  // the Wi-Fi keeps this 3DS's app login, not the new password
    ui_mood("TalkEcstasy_M00");
    if (wrote && !failed) {
        ui_top("New password set!", "%s has its new password, and your Wi-Fi settings have it too. It works from the next "
               "time your 3DS connects.", user);
        memset(fresh, 0, sizeof fresh);
        ui_ok("OK");
        return;
    }
    ui_top("New password set!", "%s has its new password. Put it in your Wi-Fi settings: System Settings > Internet Settings "
           "> your connection > Change Settings > Proxy Settings > Detailed Setup, Password.\n\nNew password: %s", user, fresh);
    memset(fresh, 0, sizeof fresh);
    ui_ok("OK");
}

// "My login" in More options: the login and its password in one place
static void my_login(json_t *state) {
    const char *user = json_string_value(json_object_get(state, "username"));
    ui_mood("TalkNod_M00");
    if (user && user[0]) ui_top("My login", "This 3DS uses the BadgeCade login %s.", user);
    else ui_top("My login", "This 3DS has no BadgeCade login yet.");
    const char *options[] = {"Change my password", "Use another login", "Back"};
    int pick = ui_choose("What would you like?", options, 3);
    if (pick == 0) change_password(state);
    else if (pick == 1) change_login(state);
}

// ---- after setup: the little helper
static bool proxy_is_on(json_t *state) {
    size_t i;
    json_t *v;
    WifiSlot w;
    json_array_foreach(json_object_get(state, "slots"), i, v)
        if (wifi_read(json_integer_value(v), &w) && w.proxy_on) return true;
    return false;
}

// turn the proxy on or off on every Wi-Fi connection the app wrote, without asking anything; false if one didn't take
static bool set_proxy(json_t *state, bool on) {
    size_t i;
    json_t *v;
    bool ok = json_array_size(json_object_get(state, "slots")) > 0;
    json_array_foreach(json_object_get(state, "slots"), i, v) {
        int slot = (int)json_integer_value(v);
        WifiSlot w;
        bool done = wifi_proxy_enable(slot, on) && wifi_read(slot, &w) && w.proxy_on == on;
        log_line("proxy %s on connection %d: %s", on ? "on" : "off", slot + 1, done ? "done" : wifi_error());
        ok = ok && done;
    }
    return ok;
}

// ---- proxyless BadgeCade (testers first): the server says whether this login may have the proxyless patches
// (setup.json's proxyless-* fixes need PROXYLESS_FILE) and whether nex.badgecade.com has seen this 3DS sign in
// without the proxy. The 3DS's certificate goes along, so a 3DS the proxy never saw can sign in. Quiet: a failed
// check changes nothing.
// the request: Wi-Fi and account details (system calls: the main thread); NULL when there's no login to send
static char *proxyless_request(json_t *state, const SysInfo *info) {
    const char *user = json_string_value(json_object_get(state, "username"));
    // this 3DS's own app login; the password from the Wi-Fi proxy settings only until it has one (the first start
    // after the update: the server answers with an app login, so no player types anything again)
    const char *token = json_string_value(json_object_get(state, "app_token"));
    char password[33] = "", cert[600] = "";
    for (int i = 0; user && !token && i < 3 && !password[0]; i++) {
        WifiSlot w;
        if (wifi_read(i, &w) && w.proxy_pass[0] && !strcasecmp(w.proxy_user, user))
            snprintf(password, sizeof password, "%s", w.proxy_pass);
    }
#ifdef PROXYLESS_TEST  // emulator test build: no Wi-Fi password there; act as a tester not signed in yet, show the certificate
    {
        bool got = nnid_device_cert(cert, sizeof cert);
        log_line("proxyless test: device %lu certificate %s", nnid_device_id(), got ? cert : "not read");
        FILE *mark = fopen(PROXYLESS_FILE, "w");
        if (mark) fclose(mark);
        json_object_set_new(state, "proxyless_ready", json_false());
        return NULL;
    }
#endif
    if (!user || (!password[0] && !token)) return NULL;
    bool has_cert = nnid_device_cert(cert, sizeof cert);
    char home[17];
    snprintf(home, sizeof home, "%016llX", info->home_title);
    // which versions this 3DS runs: a patch only goes on the version it was made for (China's may differ)
    json_t *body = json_pack("{s:s, s:s, s:I, s:s, s:{s:s, s:s, s:I, s:I, s:I, s:I, s:s, s:I}}", "username", user,
                             "password", password, "device_id", (json_int_t)nnid_device_id(), "device_cert", has_cert ? cert : "",
                             "versions", "console", info->region ? info->region : "", "home", home,
                             "home_version", (json_int_t)info->home_version, "nim", (json_int_t)info->nim_version,
                             "act", (json_int_t)info->act_version, "boss", (json_int_t)info->boss_version,
                             "game", info->game ? info->game : "", "game_update", (json_int_t)info->game_update);
    // the theme packs on this 3DS: the Theme Shop then never lists one it has from Nintendo (009-4998)
    json_t *packs = json_object();
    for (u32 i = 0; i < info->theme_pack_count; i++) {
        char id[17];
        snprintf(id, sizeof id, "0004008C0000%04X", info->theme_packs[i].low);
        json_object_set_new(packs, id, json_integer(info->theme_packs[i].version));
    }
    json_object_set_new(body, "theme_packs", packs);
    if (token) json_object_set_new(body, "app_token", json_string(token));
    // the Network ID this 3DS uses now, every start: the details were only sent with a login
    // check, so a 3DS switched to Pretendo later signed in with an ID the proxy had no profile for
    json_t *console = nnid_console_info();
    if (console) json_object_set_new(body, "console", console);
    memset(password, 0, sizeof password);
    // Consent is sent only after the player chooses Enable/Turn off in More options.
    json_t *consent = json_object_get(state, "diagnostic_consent_pending");
    if (json_is_true(consent) || json_is_false(consent))
        json_object_set_new(body, "diagnostic_consent", json_boolean(json_is_true(consent)));
    char *text = json_dumps(body, JSON_COMPACT);
    json_decref(body);
    log_line("proxyless: certificate %s, %u theme packs, %s", has_cert ? "read" : "not read", (unsigned)info->theme_pack_count,
             token ? "app login" : "Wi-Fi password");
    return text;
}

// the server's answer (from the background check, or proxyless_check)
static bool week_changed;  // the game patches swap now, not at the next start (bg_take)
static void proxyless_answer(json_t *state, long status, const char *answer) {
    json_t *reply = answer ? json_loads(answer, 0, NULL) : NULL;
    if (status == 200 && json_is_true(json_object_get(reply, "ok"))) {
        bool tester = json_is_true(json_object_get(reply, "proxyless"));
        bool ready = json_is_true(json_object_get(reply, "ready"));
        const char *new_login = json_string_value(json_object_get(reply, "app_token"));
        if (new_login && strlen(new_login) >= 20 && strlen(new_login) <= 40) {
            json_object_set_new(state, "app_token", json_string(new_login));
            state_save(state);
            log_line("proxyless: this 3DS has its own app login now");
        }
        json_object_set_new(state, "proxyless_tester", json_boolean(tester));  // shows the mode switcher
        // The stable app: BadgeCade without the proxy only for players who chose it (the switcher's BadgeCade square
        // + Confirm). A 3DS already using it (the beta app
        // put it on) counts as chosen. The beta app keeps putting it on by itself.
        if (sys_exists(PROXYLESS_FILE) && !json_object_get(state, "proxyless_optin")) {
            json_object_set_new(state, "proxyless_optin", json_true());
            state_save(state);
        }
        // proxyless is BadgeCade's only way now: every
        // player gets it unless they switched BadgeCade off in the switcher (proxyless_optin false, proxyless-off)
        bool chosen = APP_UNSTABLE || !json_is_false(json_object_get(state, "proxyless_optin"));
        // the eShop app's store patch: the server's eShop testers only, for now
        json_object_set_new(state, "proxyless_eshop", json_boolean(tester && json_is_true(json_object_get(reply, "eshop"))));
        if (tester && chosen && !sys_exists("/3ds/BadgeCade/proxyless-off")) {
            FILE *mark = fopen(PROXYLESS_FILE, "w");
            if (mark) fclose(mark);
        } else {
            remove(PROXYLESS_FILE);
        }
        // the weekly download through Cloudflare (setup.json's pl-game-week-*): the server's choice for this 3DS,
        // and never in a start where the game patch is held back (one would come off and the other wait)
        bool week = ready && json_is_true(json_object_get(reply, "week")) && sys_exists("/3ds/BadgeCade/proxyless");
        if (week != sys_exists(WEEK_SD_PATH) && !hold_game_patch) {
            log_line("proxyless: weekly download %s", week ? "through Cloudflare" : "from BadgeCade itself");
            FILE *mark = week ? fopen(WEEK_FILE, "w") : NULL;
            if (mark) fclose(mark);
            if (!week) remove(WEEK_FILE);
            week_changed = true;
        }
        // Pretendo mode with a Network ID only BadgeCade knows: Pretendo refuses its password, so
        // setup.json's pl-account-made-id sends its sign-ins to BadgeCade. Only Pretendo mode's own account counts.
        if (nnid_pretendo_mode() && nnid_linked(NULL, 0)) {
            bool made = json_is_true(json_object_get(reply, "made_id")) && sys_exists("/3ds/BadgeCade/proxyless");
            if (made != sys_exists(MADE_ID_SD_PATH)) {
                log_line("proxyless: Pretendo-mode sign-ins go to %s", made ? "BadgeCade (its own Network ID)" : "Pretendo");
                FILE *mark = made ? fopen(MADE_ID_FILE, "w") : NULL;
                if (mark) fclose(mark);
                if (!made) remove(MADE_ID_FILE);
                week_changed = true;
            }
        }
        json_object_set_new(state, "proxyless_ready", json_boolean(tester && ready));
        json_t *diagnostic_status = json_object_get(reply, "diagnostics_enabled");
        if (json_is_true(diagnostic_status)) {
            const char *token = json_string_value(json_object_get(reply, "diagnostic_token"));
            if (token && strlen(token) >= 32 && strlen(token) <= 80)
                json_object_set_new(state, "diagnostic_token", json_string(token));
            json_object_del(state, "diagnostic_consent_pending");
            state_save(state);
        } else if (json_is_false(diagnostic_status)) {
            json_object_del(state, "diagnostic_token");
            json_object_del(state, "diagnostic_consent_pending");
            state_save(state);
        }
        log_line("proxyless: tester %d, signed in without the proxy %d", tester, ready);
        wifi_keep_app_login(state);
    } else if (status == 200 && json_is_true(json_object_get(reply, "app_token_refused"))) {
        // ended by a new password: next start uses the Wi-Fi password again, or "Check everything again" asks
        json_object_del(state, "app_token");
        state_save(state);
        log_line("proxyless: app login refused, dropped");
    } else {
        log_line("proxyless: no answer (%ld)", status);
    }
    json_decref(reply);
}

static void proxyless_check(json_t *state, const SysInfo *info) {
    char *text = proxyless_request(state, info);
    if (!text) return;
    long status = 0;
    char *answer = net_post_json(ACCOUNTS "/api/app/proxyless", text, &status);
    free(text);
    proxyless_answer(state, status, answer);
    free(answer);
}

// No detached diagnostic-log upload thread: reports are sent only after a menu confirmation.
static bool log_finish(void) { return true; }

// After the patches: once this 3DS has signed in without the proxy, the proxy goes off (once: a player who turns it
// back on keeps it); when the proxyless patches come off again, the proxy goes back on.
// One restart instead of several: while the app starts up,
// each step that needs a restart only notes why; helper() asks once at the end.
static bool startup_batch;
static char restart_why[600];

static void want_restart(const char *why) {
    size_t used = strlen(restart_why);
    snprintf(restart_why + used, sizeof restart_why - used, "%s%s", used ? " " : "", why);
}

// No restart questions: what was done works from the next time the 3DS starts. Only the switcher's Confirm (and the proxy button)
// restart.
static void ask_restart(void) {
    if (!restart_why[0]) return;
    log_line("restart: not asked (works from the next start): %s", restart_why);
    restart_why[0] = 0;
}

// A player who typed BadgeCade's proxy in by hand: the app never wrote it, so it had no slots to turn off and the proxy
// stayed on for good. BadgeCade's proxy on any connection (our host, a badgecade
// name, or this login as the proxy user) becomes one of the app's slots.
static void adopt_proxy_slots(json_t *state) {
    if (json_array_size(json_object_get(state, "slots")) > 0) return;
    const char *user = json_string_value(json_object_get(state, "username"));
    json_t *set = json_array();
    for (int slot = 0; slot < 3; slot++) {
        WifiSlot w;
        if (!wifi_read(slot, &w) || !w.set || !w.proxy_on) continue;
        char host[sizeof w.proxy_host];
        for (size_t k = 0; k < sizeof host; k++) host[k] = (char)tolower((unsigned char)w.proxy_host[k]);
        host[sizeof host - 1] = 0;
        if (!strcasecmp(w.proxy_host, proxy_host) || strstr(host, "badgecade") ||
            (user && w.proxy_user[0] && !strcasecmp(w.proxy_user, user)))
            json_array_append_new(set, json_integer(slot));
    }
    log_line("proxyless: BadgeCade's proxy typed in by hand on %zu connection(s)", json_array_size(set));
    if (json_array_size(set)) {
        json_object_set_new(state, "slots", set);
        state_save(state);
    } else {
        json_decref(set);
    }
}

// Every proxyless patch this 3DS needs is on: the account, its Badge Arcade, SpotPass, the shop parts, the Theme
// Shop and Miiverse (the setup.json fixes for its region). Only then does the proxy come off: a 3DS whose game
// update or a system module is another version gets only some of them, and without the proxy its week or its
// purchases would go to Nintendo's closed servers. It stays on the proxy instead (getting ready for stable,
//
// A fix made for one version (HOME Menu v30720) can have variants for other versions ("variant": its id, own id
// without the proxyless- prefix so apps before 1.9.11 don't ask for it): USA HOME Menu v29697 has its Theme Shop
// addresses elsewhere. The main fix not fitting this 3DS, a variant
// that fits and is on counts for it.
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
    // The purchase screen, the game and the Theme Shop are ordinary programs: their patches need Luma's game patching. With
    // only the system modules patched, Badge Arcade signs in without the proxy, but the purchase screen asks Nintendo:
    // "Insufficient Funds", balance 0.00, no free plays, no Miiverse. The proxy
    // needs none of those patches, so it stays on (or comes back) until game patching runs. -1: a Luma that can't tell.
    if (info->luma_running == 0) {
        log_line("proxyless: Luma's game patching is not active this boot; keeping the proxy enabled");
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

// BadgeCade is no longer "off" (the mode switcher's file and answer): the patches may go on again, and the proxy goes off
// the usual way, once the account patch runs (proxyless_switch).
static void badgecade_back_on(json_t *state) {
    remove(PROXYLESS_OFF_FILE);
    json_object_set_new(state, "proxyless_optin", json_true());
    json_object_del(state, "plain_proxy_on");
    // the patches are off: a time left from before would make the new account patch look like it already runs, and the
    // proxy would go off too early (022-2882)
    if (!json_object_get(json_object_get(state, "fixes"), "proxyless-account")) json_object_del(state, "proxyless_installed_at");
    if (json_is_true(json_object_get(state, "proxyless_tester"))) {
        FILE *mark = fopen(PROXYLESS_FILE, "w");
        if (mark) fclose(mark);
    }
    state_save(state);
}

static bool badgecade_switched_off(json_t *state) {
    return sys_exists("/3ds/BadgeCade/proxyless-off") || json_is_false(json_object_get(state, "proxyless_optin"));
}

// BadgeCade's own proxy is on, on a connection this app wrote
static bool our_proxy_is_on(json_t *state) {
    size_t i;
    json_t *v;
    WifiSlot w;
    json_array_foreach(json_object_get(state, "slots"), i, v)
        if (wifi_read(json_integer_value(v), &w) && w.proxy_on &&
            (!strcasecmp(w.proxy_host, proxy_host) || strstr(w.proxy_host, "badgecade"))) return true;
    return false;
}

// Switched off once, then set up again: setup put the proxy back on, but BadgeCade still counted as off, so its patches
// never came back and the 3DS stayed on the proxy for good, without the fixes that need them (18 consoles, 2026-12).
// Before the patches at every start. Plain Nintendo or Pretendo has the proxy off and stays as it is.
static void badgecade_recover(json_t *state) {
    if (!badgecade_switched_off(state)) return;
    switch (choice_at_start(true, our_proxy_is_on(state), json_is_true(json_object_get(state, "plain_proxy_on")))) {
    case START_BACK_ON:
        log_line("proxyless: BadgeCade was switched off, but its proxy is on again: BadgeCade is on");
        badgecade_back_on(state);
        break;
    case START_FINISH_OFF: {
        bool off = set_proxy(state, false);
        log_line("proxyless: BadgeCade is off, its proxy too now: %s", off ? "done" : "failed");
        if (!off) break;
        json_object_del(state, "plain_proxy_on");
        state_save(state);
        break;
    }
    case START_KEEP: break;
    }
}

static void proxyless_switch(json_t *state, const SysInfo *info) {
    bool tester = sys_exists("/3ds/BadgeCade/proxyless");
    if (tester) adopt_proxy_slots(state);
    bool installed = json_object_get(json_object_get(state, "fixes"), "proxyless-account") != NULL;
    note_act_installed(state);  // (it runs from the next start: proxyless_act_active)
    bool turned_off = json_is_true(json_object_get(state, "proxyless_off"));
    bool mine = json_array_size(json_object_get(state, "slots")) > 0;
    bool ready = json_is_true(json_object_get(state, "proxyless_ready"));
    bool fallback = json_is_true(json_object_get(state, "proxyless_fallback"));
    struct proxy_facts facts = {
        .proxyless_file = tester, .off_file = sys_exists("/3ds/BadgeCade/proxyless-off"), .installed = installed,
        .complete = installed && proxyless_complete(state, info), .active = act_running(state),
        .turned_off = turned_off, .fallback = fallback, .ready = ready, .mine = mine, .proxy_on = mine && proxy_is_on(state),
        .manifest = manifest != NULL};
    enum proxy_step step = choice_proxy_step(&facts);
    if (step == PROXY_WAIT_FOR_RESTART) {
        // 022-2882: the account patch only runs after the 3DS restarts, and
        // the app asks for no restarts. Turning the proxy off together with the patches left a 3DS
        // that went straight into Badge Arcade with neither: its sign-in went to Nintendo's/Pretendo's own servers.
        // So the proxy stays on (it signs in as before) until the account patch is running.
        static bool told;
        if (!told) log_line("proxyless: the account patch runs from the next start: the proxy stays on until then");
        told = true;
    } else if (step == PROXY_OFF) {
        // the proxy goes off once the account patch is running (proxyless_act_active: it went on before this start),
        // so a 3DS is never without both
        bool off = !mine || !proxy_is_on(state) || set_proxy(state, false);
        log_line("proxyless: proxy off %s (signed in without it before: %d)", off ? "done" : "failed", ready);
        if (!off) return;
        json_object_set_new(state, "proxyless_off", json_true());
        json_object_set_new(state, "proxyless_unready", json_integer(0));
        json_object_set_new(state, "proxyless_off_at", json_integer((json_int_t)time(NULL)));
        json_object_del(state, "proxyless_fallback");
        state_save(state);
        if (mine) want_restart("BadgeCade works without the proxy now, so I turned the proxy off.");
    } else if (step == PROXY_OFF_AGAIN) {
        // it came back on (a setup, a hand edit): off again, by itself
        bool off = set_proxy(state, false);
        log_line("proxyless: proxy was on again, off %s", off ? "done" : "failed");
        if (!off) return;
        // a new time without the proxy: the safety net counts openings and hours from now, not from the last time

        json_object_set_new(state, "proxyless_unready", json_integer(0));
        json_object_set_new(state, "proxyless_off_at", json_integer((json_int_t)time(NULL)));
        state_save(state);
        want_restart("Your proxy was on again, so I turned it off. BadgeCade works without it.");
    } else if (step == PROXY_BACK_PATCH_GONE) {
        // off the proxy, but a patch it needs isn't on any more (a game or system update to another version): back
        // on the proxy, where everything works without the patches, until they fit again
        bool on = set_proxy(state, true);
        log_line("proxyless: a needed patch is off now, proxy back on %s", on ? "done" : "failed");
        if (!on) return;
        json_object_del(state, "proxyless_off");
        state_save(state);
        want_restart("Some of my patches don't fit your 3DS since an update, so I put the proxy back on for now.");
    } else if (step == PROXY_COUNT_OPENING) {
        // safety net: Badge Arcade hasn't signed in without the proxy after a few openings of the app: the proxy
        // comes back, so nobody is stuck; once a sign-in without it works (through the proxy too), it goes off again

        // openings without a Network ID don't show anything: once there is one, it gets the whole time (one player:
        // the ID was made minutes before the proxy came back on)
        bool linked = nnid_linked(NULL, 0);
        if (choice_count_restarts(linked, json_is_true(json_object_get(state, "proxyless_unlinked")))) {
            json_object_set_new(state, "proxyless_unready", json_integer(0));
            json_object_set_new(state, "proxyless_off_at", json_integer((json_int_t)time(NULL)));
        }
        if (linked) json_object_del(state, "proxyless_unlinked");
        else json_object_set_new(state, "proxyless_unlinked", json_true());
        json_int_t opens = json_integer_value(json_object_get(state, "proxyless_unready")) + 1;
        json_object_set_new(state, "proxyless_unready", json_integer(opens));
        json_int_t since = json_integer_value(json_object_get(state, "proxyless_off_at"));
        if (!since) json_object_set_new(state, "proxyless_off_at", json_integer(since = (json_int_t)time(NULL)));
        state_save(state);
        if (opens >= 4 && (json_int_t)time(NULL) - since >= 6 * 3600 && mine && set_proxy(state, true)) {
            log_line("proxyless: no sign-in without the proxy after %d openings: proxy back on", (int)opens);
            json_object_del(state, "proxyless_off");
            json_object_set_new(state, "proxyless_fallback", json_true());
            state_save(state);
            want_restart("Badge Arcade hasn't signed in without the proxy yet, so I put the proxy back on for now.");
        }
    } else if (step == PROXY_BACK_NOT_ALLOWED) {
        bool on = !mine || proxy_is_on(state) || set_proxy(state, true);
        log_line("proxyless: test over, proxy back on %s", on ? "done" : "failed");
        if (!on) return;
        json_object_del(state, "proxyless_off");
        json_object_del(state, "proxyless_told");
        state_save(state);
        want_restart("BadgeCade without the proxy is off here now, so I put the proxy back on.");
    }
}

// the linked Network ID is the one this app made (state "network_id"; the 3DS doesn't keep the ID's
// e-mail, which would say @3ds.badgecade.com, so the app's own note is the proof)
static bool network_id_made_here(json_t *state) {
    char id[32] = "";
    const char *made = json_string_value(json_object_get(state, "network_id"));
    return made && *made && nnid_linked(id, sizeof id) && !strcasecmp(id, made);
}

// Pretendo mode with a Network ID BadgeCade made: that slot is for the player's Pretendo account, and ours
// only works with the proxy on (Juxtaposition and Pretendo's games asked for a password no one has).
// One question; the app takes ours off, turns the proxy off and restarts. The next time it opens with a
// Pretendo account linked, it turns the proxy back on by itself (Badge Arcade works with a Pretendo account).
static void pretendo_account_move(json_t *state) {
    bool waiting = json_is_true(json_object_get(state, "pnid_move"));
    if (waiting) {
        if (!nnid_linked(NULL, 0) || network_id_made_here(state)) return;  // not linked yet: leave the proxy off
        json_object_del(state, "pnid_move");
        state_save(state);
        // BadgeCade switched off since: plain Pretendo stays off the proxy (badgecade_recover would read it as on)
        if (badgecade_switched_off(state)) return;
        bool on = set_proxy(state, true);
        ui_mood("TalkEcstasy_M00");
        ui_top("All set!", on ? "Your Pretendo account is linked, and I turned the proxy back on. Restarting your 3DS now, "
                                "then Badge Arcade and Pretendo both work."
                              : "Your Pretendo account is linked! Now set your Wi-Fi's Proxy Settings back to Yes "
                                "(proxy.badgecade.com, port 8080) and restart.");
        ui_ok(on ? "Restart" : "OK");
        if (on) APT_HardwareResetAsync();
        return;
    }
    if (json_is_true(json_object_get(state, "pnid_move_no")) || !nnid_pretendo_mode() || !nnid_linked(NULL, 0)
        || !network_id_made_here(state))
        return;
    ui_mood("TalkEarnest_M00");
    ui_top("Your Pretendo account", "Pretendo mode is using a Network ID I made, and that one only works with the proxy on. "
           "Got a Pretendo account? I can set it up here so Juxtaposition and Pretendo's games work too.");
    const char *choices[] = {"Use my Pretendo account", "Keep it as it is"};
    if (ui_choose("Use your Pretendo account here?", choices, 2) != 0) {
        json_object_set_new(state, "pnid_move_no", json_true());
        state_save(state);
        return;
    }
    if (!nnid_unlink()) {
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "I couldn't take my Network ID off (%s). Ask in the BadgeCade Discord and we'll help.", nnid_error());
        ui_ok("OK");
        return;
    }
    json_object_set_new(state, "pnid_move", json_true());
    state_save(state);
    bool off = set_proxy(state, false);
    ui_mood("TalkNod_M00");
    ui_top("Almost done!", off ? "I took my Network ID off and turned the proxy off. After the restart, go to System Settings > "
                                 "Nintendo Network ID Settings and sign in with your Pretendo account. Then open me again "
                                 "and I'll turn the proxy back on."
                               : "I took my Network ID off. Set your Wi-Fi's Proxy Settings to No, restart, then sign in with "
                                 "your Pretendo account in System Settings > Nintendo Network ID Settings. Open me again after.");
    ui_ok(off ? "Restart" : "OK");
    if (off) APT_HardwareResetAsync();
}

static void toggle_proxy(json_t *state) {
    bool on = !proxy_is_on(state);
    size_t i;
    json_t *v;
    json_array_foreach(json_object_get(state, "slots"), i, v) {
        int slot = (int)json_integer_value(v);
        WifiSlot w;
        // a write call that succeeds isn't proof: read the connection back
        char why[96] = "";
        if (!wifi_proxy_enable(slot, on)) snprintf(why, sizeof why, "%s", wifi_error());
        else if (!wifi_read(slot, &w) || w.proxy_on != on) snprintf(why, sizeof why, "Wi-Fi connection %d didn't keep the change", slot + 1);
        log_line("proxy %s on connection %d: %s", on ? "on" : "off", slot + 1, *why ? why : "done");
        if (*why) {
            ui_mood("TalkApologize_M00");
            ui_top("Hmm...", "I couldn't turn the proxy %s: %s\n\nYou can change it in System Settings > Internet Settings.",
                   on ? "on" : "off", why);
            ui_ok("OK");
            return;
        }
    }
    // the 3DS only reads proxy settings when it connects, so nothing changes until it reconnects
    ui_mood(on ? "TalkGladSmile_M00" : "TalkNod_M00");
    ui_top(on ? "Proxy on!" : "Proxy off!",
           on ? "Welcome back to the arcade! Restart your 3DS and you're in."
              : "Restart your 3DS and it goes online without BadgeCade (for system updates or the eShop). "
                "Badge Arcade won't connect until you turn me back on.");
    const char *end[] = {"Restart now", "Later"};
    if (ui_choose("Restart your 3DS now?", end, 2) == 0) APT_HardwareResetAsync();
}

static void uninstall_job(void *arg) {
    json_t *fixes = arg;
    const char *key;
    json_t *steps;
    int count = 0;
    json_object_foreach(fixes, key, steps) {
        json_t *fix = manifest ? find_fix(key) : NULL;
        count += json_array_size(fix ? json_object_get(fix, "remove") : steps);
    }
    ui_work_steps(count);
    json_object_foreach(fixes, key, steps) {
        json_t *fix = manifest ? find_fix(key) : NULL;
        setup_run_steps(fix ? json_object_get(fix, "remove") : steps, key);
    }
}

static bool uninstall(json_t *state) {
    ui_mood("TalkDisappoint_M00");
    ui_top("Uninstall BadgeCade?", "I'll take out everything I put in, take the proxy off your Wi-Fi and then remove myself. "
           "Your badges stay in your badge collection!");
    const char *options[] = {"Yes, uninstall", "Back"};
    if (ui_choose("Really uninstall?", options, 2) != 0) return false;
    if (!scribblelit_give_back()) return false;
    if (letters_on()) letters_remove();
    ui_top("Uninstalling...", "");
    sl_forward_off();  // no game may keep pointing at an app that's going away
    size_t i;
    json_t *v;
    json_array_foreach(json_object_get(state, "slots"), i, v) {
        int slot = (int)json_integer_value(v);
        if (!wifi_clear_proxy(slot)) {
            log_line("uninstall: couldn't clear proxy on connection %d: %s", slot + 1, wifi_error());
            ui_mood("TalkApologize_M00");
            ui_top("I couldn't finish", "I couldn't clear the proxy from Wi-Fi connection %d: %s\n\n"
                   "I kept BadgeCade installed so you can try uninstalling again.", slot + 1, wifi_error());
            ui_ok("OK");
            return false;
        }
    }
    ui_work(uninstall_job, json_object_get(state, "fixes"));
    luma_old_remove(state);
    if (luma_nand_mode()) luma_nand_sync(NULL, state, false, 0, 0);  // its patches in the 3DS's own memory too
    remove(STATE_FILE);
    for (int s = 1; s <= 3; s++) {
        char path[64];
        snprintf(path, sizeof path, HOME_DIR "/wifi-slot-%d.bin", s);
        remove(path);
    }
    remove(UNSTABLE_FILE);
    rmdir(HOME_DIR);
    ui_mood("ActBowDeeply_M00");
    ui_top("Bye-bye!", "Thanks for playing at my arcade! Come back any time.");
    ui_ok("Bye!");
    update_remove_self();
    return true;
}

// fixes marked "auto" go on by themselves whenever the app opens, no menu to find (a setup.json
// fix that protects the player shouldn't wait for "Check everything"); one marked "undo_when_unfit"
// comes off again when it no longer fits this 3DS (a code patch for a game version it doesn't have)


// what a fix needs on this 3DS: 0 nothing, 1 take it off, 2 put it on, 3 put its new version on
// a file this fix put on that something else replaced (a Nimbus update puts its own juxt-prod.pem back)
static bool fix_file_replaced(json_t *fix) {
    json_t *keep = json_object_get(fix, "keep");
    const char *file = json_string_value(json_object_get(keep, "path"));
    json_int_t size = json_integer_value(json_object_get(keep, "size"));
    // CENTER crash 0x1F4DA0: a Center.sarc on the SD with the wrong bytes (written by
    // the 2.0.2-2.1.7 shared download buffer) never loads as an archive, and Badge Arcade crashes looking up
    // Center.msbp in it at every start. Every downloaded file that has a checksum in setup.json is checked.
    size_t i;
    json_t *step;
    json_array_foreach(json_object_get(fix, "install"), i, step) {
        const char *type = json_string_value(json_object_get(step, "type"));
        const char *sha = json_string_value(json_object_get(step, "sha256"));
        const char *to = json_string_value(json_object_get(step, "path"));
        if (!type || strcmp(type, "download") || !sha || !to) continue;
        char sd_path[300];
        snprintf(sd_path, sizeof sd_path, "sdmc:%s", to);
        if (!sl_sha256_matches(sd_path, sha)) {
            log_line("check: %s isn't the file it should be, putting it on again", to);
            return true;
        }
    }
    if (!file || size <= 0) return false;
    char path[300];
    snprintf(path, sizeof path, "sdmc:%s", file);
    struct stat st;
    return stat(path, &st) != 0 || (json_int_t)st.st_size != size;
}

// "auto_if_free": by itself too, unless a file of its is there already (someone's own region file stays as it is).
// Apps before 3.1.6 don't know it: for them the fix isn't automatic, as before.
static bool auto_if_free(json_t *fix) {
    if (!json_is_true(json_object_get(fix, "auto_if_free"))) return false;
    size_t i;
    json_t *step;
    json_array_foreach(json_object_get(fix, "install"), i, step) {
        const char *path = json_string_value(json_object_get(step, "path"));
        if (path && sys_exists(path)) return false;
    }
    return true;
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

struct auto_job { json_t *done, *versions; const SysInfo *info; bool changed, restart; };

// An edited patch shares its file with others: its old bytes come out before the new ones go in.
// If the new fix is taking ownership of the whole file (ACT/Nimbus share the base-URL hook), also
// reapply any records the old remove recipe restores. The following move then saves that restored
// file as the exact pre-BadgeCade patch set instead of backing up our old bytes or an empty file.
static void take_out_old_bytes(json_t *remove, json_t *install) {
    bool preserving_original = false;
    size_t i;
    json_t *step;
    json_array_foreach(install, i, step) {
        const char *type = json_string_value(json_object_get(step, "type")) ?: "";
        const char *to = json_string_value(json_object_get(step, "to")) ?: "";
        if (!strcmp(type, "move") && strstr(to, ".badgecade-original")) preserving_original = true;
    }
    json_t *old = json_array();
    json_array_foreach(remove, i, step) {
        const char *type = json_string_value(json_object_get(step, "type")) ?: "";
        if (!strcmp(type, "ips_remove") || (preserving_original && !strcmp(type, "ips_add")))
            json_array_append(old, step);
    }
    if (json_array_size(old)) setup_run_steps(old, "");
    json_decref(old);
}

static void auto_fixes_job(void *arg) {
    struct auto_job *job = arg;
    size_t i;
    json_t *fix;
    int steps = 0;
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix) {
        int action = auto_fix_action(fix, job->done, job->versions, job->info);
        if (action) steps += json_array_size(json_object_get(fix, action == 1 ? "remove" : "install"));
    }
    ui_work_steps(steps);
    // what comes off goes first: two fixes can share a file (Game style's two code patches)
    for (int pass = 0; pass < 2; pass++) json_array_foreach(json_object_get(manifest, "fixes"), i, fix) {
        int action = auto_fix_action(fix, job->done, job->versions, job->info);
        if (!action || (action == 1) != (pass == 0)) continue;
        const char *id = json_string_value(json_object_get(fix, "id"));
        const char *name = json_string_value(json_object_get(fix, "name")) ?: id;
        log_line("auto: %s %s", action == 1 ? "taking off" : action == 2 ? "putting on" : "updating", id);
        u64 fix_started = osGetTime();
        if (action == 3) take_out_old_bytes(json_object_get(job->done, id), json_object_get(fix, "install"));
        json_t *steps = json_object_get(fix, action == 1 ? "remove" : "install");
        bool fix_ok = setup_run_steps(steps, name);
        if (fix_ok && setup_steps_need_restart(steps)) job->restart = true;
        log_line("auto: %s took %llu ms", id, (unsigned long long)(osGetTime() - fix_started));
        if (fix_ok) {
            if (action == 1) {
                json_object_del(job->done, id);
                json_object_del(job->versions, id);
            } else {
                json_object_set(job->done, id, json_object_get(fix, "remove"));
                note_fix_version(job->versions, fix);
            }
            job->changed = true;
        } else {
            log_line("auto: %s failed: %s", id, setup_error());
        }
    }
}

// the switcher: patches go on without their own screens
static bool auto_quiet;

// Luma started from CTRNAND reads every patch and its settings from nand:/rw/luma, not the SD card (luma_nand.c):
// BadgeCade's files go there too, each start, so its patches load.
static void nand_luma_sync(json_t *state, const SysInfo *info) {
    if (!info->luma_nand || !manifest) return;
    LumaNandResult r = luma_nand_sync(manifest, state, info->luma_external, info->luma_major, info->luma_config);
    // like in luma_files_sync: its account patch never ran before, whatever the app counted
    if (r.account_new) json_object_set_new(state, "proxyless_act_lost_at", json_integer((json_int_t)time(NULL)));
    state_save(state);
    if (r.needs_restart) want_restart("Luma starts from your 3DS's system memory, so I put BadgeCade's patches and settings there too.");
}

// BadgeCade's files also go where this 3DS's Luma reads them: Luma 10-12 (luma_old.c; 12 of 26 such consoles had
// 022-5540 or 022-2882), then Luma on CTRNAND.
static void luma_files_sync(json_t *state, const SysInfo *info) {
    LumaOldResult r = luma_old_sync(state, info->luma_major);
    // Its account patch never ran before, though the app may have counted it as running and switched the proxy off:
    // it runs from the next start, like after Nimbus replaced it
    if (r.account_new) json_object_set_new(state, "proxyless_act_lost_at", json_integer((json_int_t)time(NULL)));
    if (r.copied || r.removed) {
        state_save(state);
        want_restart("Your Luma keeps system patches in another folder, so I put BadgeCade's there too.");
    }
    nand_luma_sync(state, info);
}

// Nimbus writes its own account patch over ours each time it runs, and the 3DS then starts with that one: Badge Arcade
// (patched) got its sign-in from Pretendo's or Nintendo's server, which doesn't know it (022-2482, 022-2882: 17 of 87
// and 5 of 45 reports came right before this app found our patch gone). The file gets put back, but this start keeps
// running without it, also the next times the app opens. "proxyless_act_lost_at" is when that was seen.
static void note_act_lost(json_t *state) {
    if (!json_object_get(json_object_get(state, "fixes"), "proxyless-account")) return;
    size_t i;
    json_t *fix;
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix) {
        const char *id = json_string_value(json_object_get(fix, "id"));
        if (!id || strcmp(id, "proxyless-account") || !setup_ips_missing(fix)) continue;
        log_line("proxyless: the account patch was replaced, so this start doesn't have it");
        json_object_set_new(state, "proxyless_act_lost_at", json_integer((json_int_t)time(NULL)));
        state_save(state);
    }
}

// The SSL and account patches also go into the running modules, so Badge Arcade works without a restart (livepatch.c).
// Only while this start doesn't have them yet. setup.json's "live_patches" is the percentage of consoles that do it
// (none without it): always the same ones, so it can start small, and 0 switches it off without a new app.
static void live_patches(json_t *state, const SysInfo *info) {
    int percent = (int)json_integer_value(json_object_get(manifest, "live_patches"));
    if (percent <= 0 || auto_quiet || livepatch_ready()) return;
    if (info->luma_external_running && proxyless_act_active(state)) return;
    u64 console = 0;
    if (R_FAILED(cfguInit())) return;
    Result res = CFGU_GenHashConsoleUnique(0xBADCE, &console);
    cfguExit();
    if (R_FAILED(res) || (int)(console % 100) >= percent) return;
    livepatch_apply(info, sys_exists("/luma/sysmodules/0004013000002F02.ips"),
                    json_object_get(json_object_get(state, "fixes"), "proxyless-account") != NULL);
}

static void auto_fixes(json_t *state, const SysInfo *info) {
    json_t *done = json_object_get(state, "fixes");
    if (!json_is_object(done)) { done = json_object(); json_object_set_new(state, "fixes", done); }
    log_line("auto: console %s, HOME v%u, NIM v%u, act v%u, BOSS v%u, mint v%u, game %s (update %u%s%s)", info->region,
             info->home_version, info->nim_version, info->act_version, info->boss_version, info->mint_version,
             info->game ? info->game : "none", info->game_update, info->update_unusable ? ", unusable: " : "",
             info->update_unusable ? info->update_unusable : "");
    u8 model = 255;  // 0 3DS, 1 3DS XL, 2 New 3DS, 3 2DS, 4 New 3DS XL, 5 New 2DS XL
    if (R_SUCCEEDED(cfguInit())) { if (R_FAILED(CFGU_GetSystemModel(&model))) model = 255; cfguExit(); }
    log_line("auto: model %u, Luma %u.%u, settings %08lx", model, info->luma_major, info->luma_minor,
             (unsigned long)info->luma_config);
    if (info->tickets) log_line("auto: %s", info->tickets);
    json_t *versions = fix_versions(state);
    note_act_lost(state);  // (before the file is put back)
    live_patches(state, info);
    decide_game_patch_hold(state, info);
    size_t i;
    json_t *fix;
    bool any = false, noted = false;
    json_array_foreach(json_object_get(manifest, "fixes"), i, fix) {
        any = any || auto_fix_action(fix, done, versions, info);
        const char *id = json_string_value(json_object_get(fix, "id"));
        if (id && json_object_get(done, id) && !json_object_get(versions, id)) {
            note_fix_version(versions, fix);
            noted = true;
        }
    }
    if (noted) state_save(state);
    if (!any) { luma_files_sync(state, info); return; }
    if (!auto_quiet) {
        ui_mood("TalkEarnest_M00");
        ui_top("Installing patches!", "This won't take long. Don't turn your 3DS off, okay?");
    }
    struct auto_job job = {done, versions, info, false};
    u64 started = osGetTime();
    if (auto_quiet) auto_fixes_job(&job);  // the switcher: straight through, nothing drawn meanwhile (no waiting on frames)
    else ui_work(auto_fixes_job, &job);
    log_line("auto: patches took %llu ms", (unsigned long long)(osGetTime() - started));
    if (job.changed) state_save(state);
    note_act_installed(state);
    luma_files_sync(state, info);
    // only a change that loads at start-up asks for a restart; the rest works the next time that program opens
    if (job.changed && job.restart && !back_to_game && !auto_quiet) {  // on the way back to a game, nothing stops the player
        want_restart("I put new patches on.");  // (noted in the log only, see ask_restart)
        if (!startup_batch) ask_restart();
    }
    // the account patch went on just now and runs already: the game patch that waited for it goes on too
    if (job.changed && hold_game_patch) {
        live_patches(state, info);
        if (livepatch_ready()) auto_fixes(state, info);
    }
}

// Game style: Nintendo's game with nothing added, or with BadgeCade's extras. The choice is a file on the SD card (which
// fixes fit) and a setting on the server (the week and budget it sends), so it takes the player's password once.
static void game_style(json_t *state, const SysInfo *info) {
    bool original = sys_exists(STYLE_SD_PATH);
    ui_mood("TalkNod_M00");
    ui_top("Game style", "Now: %s.\n\nOriginal is Badge Arcade the way Nintendo made it, with a daily budget. "
           "BadgeCade adds extras like leaving a catcher early and your own badges.", original ? "Original" : "BadgeCade");
    const char *choices[] = {"Original", "BadgeCade", "Back"};
    int pick = ui_choose("Which style would you like?", choices, 3);
    if (pick != 0 && pick != 1) return;
    if ((pick == 0) == original) return;
    const char *user = json_string_value(json_object_get(state, "username"));
    char password[32] = "";
    ui_top("Your password", "Your BadgeCade password, so I can save this for your login.");
    if (!user || !ui_keyboard("Password", password, sizeof password, true)) return;
    json_t *body = json_pack("{s:s, s:s, s:s}", "username", user, "password", password, "style", pick == 0 ? "original" : "badgecade");
    char *text = json_dumps(body, JSON_COMPACT);
    json_decref(body);
    long status = 0;
    char *answer = net_post_json("https://badgecade.com/api/gallery/style", text, &status);
    free(text);
    free(answer);
    if (status != 200) {
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", status == 403 ? "That password didn't work. Nothing changed." : "I couldn't reach badgecade.com. Nothing changed.");
        ui_ok("OK");
        return;
    }
    if (pick == 0) {
        FILE *mark = fopen(STYLE_FILE, "w");
        if (mark) fclose(mark);
    } else {
        remove(STYLE_FILE);
    }
    auto_fixes(state, info);
}

// Games open the helper first when a check is due (setup.json "forward": hours, unstable_only;
// no "forward", no patch: taking it out of setup.json takes it off everyone's games as they open).
static u32 forward_hours(void) {
    json_t *forward = json_object_get(manifest, "forward");
    if (!forward) return 0;
    if (json_is_true(json_object_get(forward, "unstable_only")) && !APP_UNSTABLE) return 0;
    return (u32)json_integer_value(json_object_get(forward, "hours"));
}

// The eShop's own store patch (setup.json proxyless-eshop-*, client-patches/proxyless-shop tiger.ips) was made for eShop
// v29696 (the same code in USA, EUR/AUS and JPN): it may only go on that version. setup.json can't name an eShop
// version, so this file is the condition ("exists"); apps before 1.10.1 never write it, so they never put it on.
#define ESHOP_MARKER "sdmc:/3ds/BadgeCade/proxyless-eshop"
#define ESHOP_VERSION 29696

static void eshop_marker(json_t *state) {
    static const u64 eshops[] = {0x0004001000021900ULL, 0x0004001000022900ULL, 0x0004001000020900ULL};  // USA, EUR, JPN
    bool fits = false;
    u16 seen = 0;
    // proxyless, an eShop tester and eShop v29696
    if (sys_exists("/3ds/BadgeCade/proxyless") && json_is_true(json_object_get(state, "proxyless_eshop"))) {
        for (int i = 0; i < 3 && !fits; i++) {
            u64 id = eshops[i];
            AM_TitleInfo title;
            if (R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_NAND, 1, &id, &title))) {
                seen = title.version;
                fits = title.version == ESHOP_VERSION;
            }
        }
    }
    bool had = sys_exists("/3ds/BadgeCade/proxyless-eshop");
    if (fits && !had) {
        FILE *mark = fopen(ESHOP_MARKER, "w");
        if (mark) fclose(mark);
        log_line("eshop: v%u, its store patch fits", seen);
    } else if (!fits && had) {
        remove(ESHOP_MARKER);
        log_line("eshop: store patch doesn't fit now (v%u)", seen);
    }
}

// Everything a new version needs, with nobody asked; true = the games are ready to go back to.
static bool apply_and_point_games(json_t *state, const SysInfo *info) {
    if (!proxyless_in_background) proxyless_check(state, info);  // before the fixes: it decides whether the proxyless ones fit
    eshop_marker(state);
    auto_fixes(state, info);
    scribblelit_take_in();
    if (scribblelit_here()) sl_apply_after_update();
    if (!manifest) return true;  // nothing known about "forward": leave things as they are
    u32 hours = forward_hours();
    if (hours) return sl_forward_install(TITLE_ID, hours, true);
    sl_forward_off();
    return true;
}

// The mode switcher's Confirm: Nintendo/Pretendo (the accounts, as Nimbus does) and BadgeCade on/off (the
// proxyless patches; off = plain Nintendo or Pretendo, proxy off too), then the patches go on or off and the 3DS
// restarts into what was picked.
static void apply_switch(json_t *state, const UiSwitch *sw, const SysInfo *info) {
    // to Pretendo only with a Pretendo Network ID linked (022-5540 otherwise); checked before anything changes
    if (sw->mode == 1 && sw->mode != sw->cur_mode && !nnid_mode_linked(true)) {
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "I can't switch to Pretendo: %s.", nnid_error());
        ui_ok("OK");
        return;
    }
    ui_black();  // like the 3DS restarting: black from Confirm on (the patches go on meanwhile, nothing to see)
    // BadgeCade only changes when its square changed: a mode switch alone leaves the proxy and the patches as they are
    // (a stable player on the proxy who only switched to Pretendo must keep the proxy)
    // (on, but only by its proxy: Confirm puts the patches back too)
    bool bc_changed = choice_switch_changes(sw->badgecade, sw->cur_badgecade, sw->proxy, sw->cur_proxy,
                                            sys_exists("/3ds/BadgeCade/proxyless"));
    if (bc_changed) {
        json_object_set_new(state, "proxyless_optin", json_boolean(sw->badgecade));  // (what the stable app goes by)
        if (sw->badgecade) {  // without the proxy: the patches, then the proxy off below
            badgecade_back_on(state);
            json_object_del(state, "proxyless_fallback");  // the player's own choice: a new try, with a new count
        } else {  // with the proxy, or off: the patches come off
            FILE *mark = fopen(PROXYLESS_OFF_FILE, "w");
            if (mark) fclose(mark);
            remove(WEEK_FILE);
            remove(MADE_ID_FILE);
            remove(PROXYLESS_FILE);
            json_object_del(state, "proxyless_off");
            bool mine = json_array_size(json_object_get(state, "slots")) > 0;
            bool done = !mine || proxy_is_on(state) == sw->proxy || set_proxy(state, sw->proxy);
            // the proxy still on by mistake must not look like BadgeCade set up again (badgecade_recover)
            if (!done && !sw->proxy) json_object_set_new(state, "plain_proxy_on", json_true());
            else json_object_del(state, "plain_proxy_on");
        }
    }
    state_save(state);
    auto_quiet = true;
    auto_fixes(state, info);  // the proxyless patches on (BadgeCade) or off (plain Nintendo/Pretendo)
    auto_quiet = false;
    // the account switch last: it takes the 3DS offline until the restart, and the patches above need the internet
    if (sw->mode != sw->cur_mode && !nnid_switch_mode(sw->mode == 1)) {
        ui_unblack();
        ui_mood("TalkApologize_M00");
        ui_top("Hmm...", "I couldn't switch to %s: %s.", sw->mode == 1 ? "Pretendo" : "Nintendo", nnid_error());
        ui_ok("OK");
        return;
    }
    json_object_set_new(state, "proxyless_mode", json_string(sw->mode == 1 ? "pretendo" : "nintendo"));
    if (bc_changed && sw->badgecade && proxyless_complete(state, info)) {
        // the proxy off in the same restart (not one more on the next start)
        adopt_proxy_slots(state);
        bool mine = json_array_size(json_object_get(state, "slots")) > 0;
        if (!mine || !proxy_is_on(state) || set_proxy(state, false)) {
            json_object_set_new(state, "proxyless_off", json_true());
            json_object_set_new(state, "proxyless_unready", json_integer(0));
            json_object_set_new(state, "proxyless_off_at", json_integer((json_int_t)time(NULL)));
        }
    }
    state_save(state);
    log_line("switch: %s%s, restarting", sw->mode == 1 ? "Pretendo" : "Nintendo",
             sw->badgecade ? " + BadgeCade" : sw->proxy ? " + BadgeCade (proxy)" : "");
    APT_HardwareResetAsync();
}

// ---- the start-up check, in the background. It used to hold the player on a "checking badgecade.com" screen, then ask the proxyless question
// with the screen frozen (4-6 s on testers' 3DSes, 20 s on one), then ask about an update. Now the app opens on the
// setup.json it saved last time; this thread fetches the new one, asks the proxyless question and downloads a newer
// app. The main screen takes what it found (bg_take) and puts on anything new; a downloaded app goes in when the player
// leaves (or at the next start, if the app was closed from the HOME Menu).
#define MANIFEST_CACHE HOME_DIR "/setup-saved.json"
#define PROXYLESS_CACHE HOME_DIR "/proxyless-saved.json"

static struct {
    Thread thread;
    char *known;                   // the saved setup.json this session opened on
    size_t known_size;
    char *proxyless_body;          // the proxyless request (made on the main thread), NULL: not this time
    const char *tidy_game;         // Badge Arcade's SpotPass copies to tidy behind the screen (once), NULL: done
    char *report_body;             // the automatic error/crash report (autoreport.c), NULL: nothing new
    json_t *badge_owner;           // who the badge box's list belongs to (badge_list.c), NULL: no app login yet
    volatile bool badge_fixes_done;  // the start-up badge fixes are through with the badge box's file
    json_t *fresh;                 // the new setup.json, for bg_take
    bool fresh_changed;
    long proxyless_status;
    char *proxyless_reply;
    volatile bool done;            // setup.json and the proxyless answer are in (or failed)
    bool news;                     // ...and something differs from last time (set before done)
    volatile bool wake;            // the main screen comes back: news, or a new version is downloaded
    volatile bool update_ready;    // a newer app is out: the main screen shows Update (nothing is downloaded here)
    char update_version[24];
    char update_url[256];          // where it is: the BadgeCade updater downloads and installs it
    bool taken;
} bg;

static char *file_read(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *data = n > 0 ? malloc(n + 1) : NULL;
    if (data && fread(data, 1, n, f) != (size_t)n) { free(data); data = NULL; }
    fclose(f);
    if (data) { data[n] = 0; if (size) *size = n; }
    return data;
}

static void file_write(const char *path, const char *data, size_t size) {
    char part[300];
    snprintf(part, sizeof part, "%s.part", path);
    FILE *f = fopen(part, "wb");
    if (!f) return;
    bool ok = fwrite(data, 1, size, f) == size;
    if (fclose(f) != 0) ok = false;
    remove(path);
    if (ok) rename(part, path);
    else remove(part);
}

// which app to download: an unstable app keeps to the unstable channel, otherwise the stable one
static void pick_update(json_t *m, char *url, size_t url_size, char *version, size_t version_size) {
    json_t *app = json_object_get(m, "app");
    const char *latest = json_string_value(json_object_get(app, "latest"));
    if (!latest) latest = json_string_value(json_object_get(app, "version"));
    const char *cia = json_string_value(json_object_get(app, "cia"));
    json_t *channel = json_object_get(app, "unstable");
    const char *unstable = json_string_value(json_object_get(channel, "version"));
    const char *unstable_cia = json_string_value(json_object_get(channel, "cia"));
    if (!unstable_cia) unstable = NULL;
    if (APP_UNSTABLE && unstable && version_compare(unstable, APP_VERSION) > 0 && (!latest || version_compare(unstable, latest) >= 0)) {
        snprintf(url, url_size, "%s", unstable_cia);
        snprintf(version, version_size, "%s", unstable);
    } else if (latest && cia && version_compare(latest, APP_VERSION) > 0) {
        snprintf(url, url_size, "%s", cia);
        snprintf(version, version_size, "%s", latest);
    }
}

static void bg_run(void *arg) {
    (void)arg;
    ui_quiet(true);
    // old SpotPass copies (004-6006): behind the screen, not while it's black at start-up
    if (bg.tidy_game) {
        u64 t = osGetTime();
        spotpass_tidy(bg.tidy_game);
        bg.tidy_game = NULL;
        log_line("spotpass: tidy took %llu ms (in the background)", (unsigned long long)(osGetTime() - t));
    }
    net_background(true);
    u64 started = osGetTime();
    char *body = NULL, url[300] = "", version[24] = "";
    size_t size = 0;
    bool news = false;
    // Opened right after a restart (which the app itself often asks for), the 3DS hasn't joined its Wi-Fi yet: the check
    // failed at once ("Could not resolve host", Wi-Fi 0/3, or 3/3 a moment later before DHCP had given it a DNS server;
    // 141 such failures in testers' logs). In the background it can simply wait and try again.
    json_t *got = NULL;
    for (int attempt = 0; attempt < 8 && !net_stopping(); attempt++) {
        if (attempt) {
            log_line("check: no answer yet (%s), trying again", setup_error());
            for (int i = 0; i < 25 && !net_stopping(); i++) svcSleepThread(200000000LL);  // 5 s
        }
        if ((got = setup_manifest_keep(&body, &size))) break;
    }
    if (got) {
        bg.fresh_changed = !bg.known || size != bg.known_size || memcmp(body, bg.known, size) != 0;
        if (bg.fresh_changed) file_write(MANIFEST_CACHE, body, size);
        news = bg.known && bg.fresh_changed;  // (no saved copy: the start waited for this one)
        pick_update(got, url, sizeof url, version, sizeof version);
        bg.fresh = got;
    }
    free(body);
    if (bg.proxyless_body && !net_stopping()) {
        long status = 0;
        char *answer = net_post_json(ACCOUNTS "/api/app/proxyless", bg.proxyless_body, &status);
        for (int attempt = 1; attempt < 3 && status != 200 && (status == 0 || status >= 500) && !net_stopping(); attempt++) {
            free(answer);
            for (int i = 0; i < 25 && !net_stopping(); i++) svcSleepThread(200000000LL);
            answer = net_post_json(ACCOUNTS "/api/app/proxyless", bg.proxyless_body, &status);
        }
        bg.proxyless_status = status;
        bg.proxyless_reply = answer;
        if (status == 200 && answer) {
            char *old = file_read(PROXYLESS_CACHE, NULL);
            if (!old || strcmp(old, answer)) {
                file_write(PROXYLESS_CACHE, answer, strlen(answer));
                news = true;
            }
            free(old);
        }
    }
    if (bg.report_body && !net_stopping()) {
        long status = 0;
        char *answer = net_post_json(ACCOUNTS "/api/app/diagnostics/auto", bg.report_body, &status);
        free(answer);
        if (status == 200) autoreport_commit();
        log_line("report: sent (%ld)", status);
    }
    free(bg.report_body);
    bg.report_body = NULL;
    log_line("check: in the background, %llu ms, setup.json %s%s", (unsigned long long)(osGetTime() - started),
             got ? (bg.fresh_changed ? "new" : "the same") : setup_error(), news ? " (something new)" : "");
    bg.news = news;
    bg.done = true;
    if (news) bg.wake = true;  // (after done: the main screen wakes up to take it)
    // only a check: when a newer app is out, the main screen shows Update; the BadgeCade
    // updater downloads and installs it when Update is picked
    if (url[0]) {
        log_line("update: %s is out", version);
        snprintf(bg.update_url, sizeof bg.update_url, "%s", url);
        snprintf(bg.update_version, sizeof bg.update_version, "%s", version);
        bg.update_ready = true;
        bg.wake = true;
    }
    // the badge box's list, for getting back badges the save doesn't have (from before Nintendo closed the arcade)
    if (bg.badge_owner) {
        for (int i = 0; i < 5 * 60 && !bg.badge_fixes_done && !net_stopping(); i++) svcSleepThread(200000000LL);  // 1 min
        if (net_stopping()) json_decref(bg.badge_owner);
        else badge_list_send(bg.badge_owner);
        bg.badge_owner = NULL;
    }
    net_background(false);
    // players keep the app open for a long time and never saw Update for a version that came out meanwhile
    // Every 15 minutes, a quiet look for a newer app
    // only. Stops as soon as the app closes (bg_finish) or Update shows. (net_stop_requested, not net_stopping: that
    // one only answers while net_background is on, so 3.0.11-3.0.13 never saw Exit and froze there)
    while (!bg.update_ready && !net_stop_requested()) {
        for (int i = 0; i < 15 * 60 * 5 && !net_stop_requested(); i++) svcSleepThread(200000000LL);  // 15 min
        if (net_stop_requested()) break;
        net_background(true);
        char *again = NULL, later_url[300] = "", later_version[24] = "";
        size_t again_size = 0;
        json_t *later = setup_manifest_keep(&again, &again_size);
        free(again);
        if (later) {
            pick_update(later, later_url, sizeof later_url, later_version, sizeof later_version);
            json_decref(later);
        }
        net_background(false);
        if (later_url[0] && !net_stop_requested()) {
            log_line("update: %s is out (seen while the app was open)", later_version);
            snprintf(bg.update_url, sizeof bg.update_url, "%s", later_url);
            snprintf(bg.update_version, sizeof bg.update_version, "%s", later_version);
            bg.update_ready = true;
            bg.wake = true;
        }
    }
}

static void bg_start(void) {
    bg.done = bg.news = bg.taken = bg.wake = false;
    net_stop_background(false);
    s32 priority = 0x30;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    // behind the screen: it waits on the network nearly all the time, and the menu stays smooth
    bg.thread = threadCreate(bg_run, NULL, 128 * 1024, priority < 0x3F ? priority + 1 : priority, -1, false);
    if (!bg.thread) bg_run(NULL);  // no room for a thread: the same check, now
}

// the app is closing: the background check stops where it is (a half download starts again next time)
static void bg_finish(void) {
    if (!bg.thread) return;
    net_stop_background(true);
    threadJoin(bg.thread, U64_MAX);
    threadFree(bg.thread);
    bg.thread = NULL;
}

// a start that can't go on without it: wait for the check (with the Bunny hopping), until the deadline
static void bg_wait_job(void *arg) {
    u64 until = *(u64 *)arg;
    while (!bg.done && osGetTime() < until) svcSleepThread(20000000LL);
}

// the main thread takes what the background check found; true when something in it is new
static bool bg_take(json_t *state) {
    if (!bg.done || bg.taken) return false;
    bg.taken = true;
    bool news = bg.news;
    bg.news = false;
    if (bg.fresh) {
        if (bg.fresh_changed || !manifest) {
            json_decref(manifest);
            manifest = bg.fresh;
        } else {
            json_decref(bg.fresh);
        }
        bg.fresh = NULL;
    }
    if (bg.proxyless_body && state) {
        week_changed = false;
        proxyless_answer(state, bg.proxyless_status, bg.proxyless_reply);
        state_save(state);
        news = news || week_changed;
    }
    free(bg.proxyless_body);
    free(bg.proxyless_reply);
    bg.proxyless_body = bg.proxyless_reply = NULL;
    return news;
}

static void helper(json_t *state, const SysInfo *start_info) {
    if (!aptMainLoop()) return;  // closed from the HOME Menu: no checks, straight out
    const char *saved_host = json_string_value(json_object_get(state, "proxy_host"));
    if (saved_host) {
        snprintf(proxy_host, sizeof proxy_host, "%s", saved_host);
        proxy_port = (int)json_integer_value(json_object_get(state, "proxy_port"));
        if (proxy_port <= 0) proxy_port = PROXY_PORT;
    }
    SysInfo info = *start_info;
    if (info.region) json_object_set_new(state, "region", json_string(info.region));
    tickets_told(&info);
    startup_batch = true;  // the steps below note what needs a restart; one question at the end
    badgecade_recover(state);
    apply_and_point_games(state, &info);
    proxyless_switch(state, &info);
    luma_check(state, &info);
    bool moving = false;
    if (nnid_fix_accounts()) {  // 022-5432 everywhere until this 3DS restarts
        want_restart("Your 3DS's accounts were mixed up (error 022-5432), so I fixed them.");
        moving = nnid_friends_wanted();
    }
    if (moving) {
        // Friends moves now, not after the badge steps: those take up to a minute with hundreds of badges, and whoever
        // left before kept the 022-5432. It takes the 3DS offline, so the background
        // check gets a moment first. The badge steps need the account that this unloads: they run at the next start.
        u64 until = osGetTime() + 10000;
        if (bg.thread) ui_wait(bg_wait_job, &until);
        if (bg_take(state)) {
            apply_and_point_games(state, &info);
            proxyless_switch(state, &info);
        }
        nnid_move_friends();
    }
    if (!moving) {
    // "you don't have any badges yet" after Decorate with Badges closed by itself: HOME Menu emptied
    // its badge files, and Badge Arcade only rewrites them when they're gone (its own repair, no restart)
    nnid_badge_home_reset_fix();
    // "the badges can't be recognized": the HOME Menu's badge file still names the old account
    if (nnid_badge_owner_fix() == 1)
        want_restart("Your HOME Menu badges still belonged to your old account, so I gave them to this one.");
    // badges from Anemone3DS or GYTB and Badge Arcade's together: a badge tool wipes Badge Arcade's,
    // Badge Arcade writes its pictures over the tool's; whichever went missing comes back
    if (nnid_badge_homebrew_merge() == 1)
        want_restart("Your badges from Badge Arcade and from other apps are all back in your badge box.");
    // badges from Anemone3DS or GYTB: no "badge data is corrupted" reset, no set icons swapped by Badge Arcade
    if (nnid_badge_sets_fix() == 1)
        want_restart("Some HOME Menu badges from another app could clash with Badge Arcade, so I fixed them.");
    // shortcut badges caught with another region's app id: open this 3DS's own apps
    if (nnid_badge_shortcut_fix() == 1)
        want_restart("Some shortcut badges opened nothing, so I fixed them.");
    }
    bg.badge_fixes_done = true;
    // no Network ID linked (in this Nimbus mode): make one right away, no button to find. Not in Pretendo
    // mode: that account is the player's Pretendo account, and a BadgeCade one there only works with the
    // proxy on, so Juxtaposition and Pretendo's other games stop working without it.
    // A Pretendo account works with BadgeCade too.
    if (!moving) pretendo_account_move(state);
    if (!moving && (NNID_TEST || !nnid_linked(NULL, 0))) {
        if (!NNID_TEST && (nnid_pretendo_mode() || json_is_true(json_object_get(state, "pnid_move")))) {
            if (json_is_true(json_object_get(state, "pnid_move"))) {  // pretendo_account_move is on its way
                ui_mood("TalkNod_M00");
                ui_top("Your Pretendo account", "Sign in with your Pretendo account in System Settings > Nintendo Network ID "
                       "Settings, then open me again. I'll do the rest!");
                ui_ok("OK");
            } else if (!json_is_true(json_object_get(state, "pretendo_id_told"))) {
                ui_mood("TalkEarnest_M00");
                ui_top("Your Pretendo account", "Your 3DS is in Pretendo mode and has no Pretendo account linked. Badge Arcade "
                       "works with one! Make it at pretendo.network, turn the proxy off, link it in System Settings > Nintendo "
                       "Network ID Settings, then turn the proxy back on. Or switch Nimbus to Nintendo mode and open me again.");
                ui_ok("OK");
                json_object_set_new(state, "pretendo_id_told", json_true());
                state_save(state);
            }
        } else {
            make_network_id(state, true);  // test builds: always
        }
    }
    startup_batch = false;
    ask_restart();
    // what the main screen shows comes from slow system calls (Wi-Fi settings, the account and friends modules):
    // read once, and again only after something that can change it, so Back is instant (it took ~1.5 s, on
    // a real 3DS)
    bool fresh = false, mine = false, on = false, linked = false, pretendo = false;
    const char *extra = NULL;
    for (;;) {
        // the background check is in: anything new in setup.json (or the proxyless answer) goes on now
        bg.wake = false;
        if (bg_take(state)) {
            log_line("check: something new, putting it on");
            startup_batch = true;
            apply_and_point_games(state, &info);
            proxyless_switch(state, &info);
            // A fresh manifest can add a checksum to a previously installed download. Recheck fixes
            // now, not on the next BadgeCade launch, so a stale/corrupt Center.sarc is repaired before
            // the player opens Badge Arcade again.
            auto_fixes(state, &info);
            startup_batch = false;
            ask_restart();
            fresh = false;
        }
        if (!fresh) {
            mine = json_array_size(json_object_get(state, "slots")) > 0;  // the app wrote the Wi-Fi itself
            on = mine && proxy_is_on(state);
            // Korea, China, Taiwan: no Network ID menu in System Settings, so the app makes one and
            // saves its password (a file 3ds/BadgeCade/network-id-test offers this on any console)
            bool no_menu = nnid_region_without(info.region) || sys_exists("/3ds/BadgeCade/network-id-test");
            linked = nnid_linked(NULL, 0);
            extra = !linked || NNID_TEST ? "Make my Network ID"
                  : no_menu && !nnid_password_saved() ? "Fix Badge Arcade sign-in" : NULL;
            pretendo = nnid_pretendo_mode();
            fresh = true;
        }
        ui_mood("TalkGladWaveHand_M00");
        ui_top("Welcome back!", "What can I do for you?");
        // a few buttons: the everyday ones, the rest under "More options"
        const char *options[6];
        int n = 0, act[6];
        bool switcher = json_is_true(json_object_get(state, "proxyless_tester"));
        options[n] = "Game style"; act[n++] = 5;  // first in the list, no longer under More options
        // no proxy button: BadgeCade is proxyless, and the proxy is only the app's quiet fallback when that isn't
        // working
        options[n] = "Look up an error code"; act[n++] = 1;
        if (extra) { options[n] = extra; act[n++] = 2; }  // Korea, China, Taiwan: until the Network ID is set up
        options[n] = "More options"; act[n++] = 3;
        options[n] = "Exit"; act[n++] = 4;
        int pick;
        if (switcher) {  // testers: the mode switcher over the buttons
            UiSwitch sw;
            sw.cur_mode = sw.mode = pretendo ? 1 : 0;
            sw.cur_badgecade = sw.badgecade = sys_exists("/3ds/BadgeCade/proxyless");
            // the proxy fallback counts as BadgeCade On: players never see or choose the proxy
            sw.cur_badgecade = sw.badgecade = sw.badgecade || (mine && on);
            sw.can_proxy = false;
            sw.cur_proxy = sw.proxy = false;
            ui_mood("TalkGladWaveHand_M00");
            // off: Badge Arcade then signs in with Nintendo's or Pretendo's own servers and gets 022-2882 or 022-2482

            if (!sw.badgecade)
                ui_top("BadgeCade is off", "Badge Arcade can't connect while it's off (error 022-2882 or 022-2482). "
                                           "To play, pick the BadgeCade icon, then Confirm.");
            else
                ui_top("Welcome back!", "Pick Nintendo or Pretendo, and BadgeCade on or off, then Confirm. Or pick a button below.");
            // a new version is downloaded: Update waits in the bar's right corner
            ui_update_button(bg.update_ready);
            ui_wake_on(&bg.wake);
            pick = ui_switcher(&sw, options, n);
            ui_wake_on(NULL);
            if (pick == UI_WAKE) continue;
            if (pick == UI_UPDATE) {  // in goes the new me, through the BadgeCade updater
                ui_update_button(false);
                ui_mood("TalkNod_M00");
                ui_top("See you in a second!", "Putting the new me in. Don't turn your 3DS off, okay?");
                if (update_start(bg.update_url, bg.update_version)) {
                    handed_over = true;
                    return;
                }
                ui_mood("TalkDisappoint_M00");
                ui_top("Hmm...", "I couldn't open the updater: %s. Try again in a moment.", update_error());
                continue;
            }
            if (pick == UI_CONFIRM) {
                apply_switch(state, &sw, &info);
                fresh = false;
                continue;
            }
        } else {
            ui_update_button(bg.update_ready);
            ui_wake_on(&bg.wake);
            pick = ui_choose("What would you like?", options, n);
            ui_wake_on(NULL);
            if (pick == UI_WAKE) continue;
            if (pick == UI_UPDATE) {  // in goes the new me, through the BadgeCade updater
                ui_update_button(false);
                ui_mood("TalkNod_M00");
                ui_top("See you in a second!", "Putting the new me in. Don't turn your 3DS off, okay?");
                if (update_start(bg.update_url, bg.update_version)) {
                    handed_over = true;
                    return;
                }
                ui_mood("TalkDisappoint_M00");
                ui_top("Hmm...", "I couldn't open the updater: %s. Try again in a moment.", update_error());
                continue;
            }
        }
        ui_update_button(false);  // only on the main screen
        int what = pick < 0 ? 4 : act[pick];
        if (what == 5) {
            game_style(state, &info);
        } else if (what == 0) {
            if (mine) toggle_proxy(state);
            else show_manual_steps(json_string_value(json_object_get(state, "username")), NULL);
            fresh = false;
        } else if (what == 1) {
            lookup_error(state);
        } else if (what == 2) {
            if (!linked || NNID_TEST) make_network_id(state, false);
            else save_network_id_password();
            fresh = false;
        } else if (what == 3) {
            ui_mood("TalkNod_M00");
            // fixing first, then the login, ScribbleLit, and uninstalling last on its own
            bool has_sl = scribblelit_here(), has_letters = !has_sl && letters_on();
            ui_top("More options", has_sl ? "A full check-up, your login, ScribbleLit, or uninstalling."
                                          : has_letters ? "A full check-up, your login, letters, or uninstalling."
                                          : "A full check-up, your login, or uninstalling.");
            const char *more[6] = {"Check everything again", "My login"};
            // (no Diagnostic reports / Browse crash dumps: errors and crash dumps are reported automatically,
            // source/autoreport.c)
            int count = 2, scribblelit = -1;
            if (has_sl || has_letters) {  // (letters: only where they're on; reporting one has to be possible)
                scribblelit = count;
                more[count++] = has_sl ? "ScribbleLit" : "Letters";
            }
            int uninstall_at = count;
            more[count++] = "Uninstall BadgeCade";
            more[count++] = "Back";
            int m = ui_choose("What would you like?", more, count);
            if (m >= 0 && m < count - 1) fresh = false;  // anything but Back can change what the main screen shows
            if (m == 0) {
                setup(state, true);
                letters_offer(true);
            }
            else if (m == 1) my_login(state);
            else if (m >= 0 && m == scribblelit) has_sl ? scribblelit_menu() : letters_menu();
            else if (m == uninstall_at && uninstall(state)) { uninstalled = true; return; }
        } else {
            return;
        }
    }
}

int main(void) {
    bool home_menu_closing, chained = false;
    json_t *state = NULL;
    SysInfo info;
    // a game sent the player here for a check, or an update of that check just finished
    back_to_game = sl_forward_caller();
    u64 after_update = sl_forward_remembered(APP_VERSION);
    if (!back_to_game) back_to_game = after_update;
    osSetSpeedupEnable(true);  // New 3DS: the fast CPU (needs 804MHz in the app's spec; no effect on an Old 3DS)
    ui_init();
    ui_start_black();  // black and silent until the first screen to use (the menu, usually)
    music_init();
    cfguInit();
    amInit();
    update_cleanup_updater();
    bool online = net_init();
    log_line("start v%s%s, network %d", APP_VERSION, APP_UNSTABLE ? " unstable" : "", (int)online);
    notify_start();  // the HOME Menu dot for a new version: seen now, and asked for again from this version
    if (APP_UNSTABLE) {
        mkdir("sdmc:/3ds", 0777);
        mkdir(HOME_DIR, 0777);
        FILE *mark = fopen(UNSTABLE_FILE, "w");
        if (mark) fclose(mark);
        mark = fopen(UNSTABLE_HAS_IPS_FILE, "w");
        if (mark) fclose(mark);
    } else {
        remove(UNSTABLE_FILE);
        remove(UNSTABLE_HAS_IPS_FILE);
    }
    {
        mkdir("sdmc:/3ds", 0777);
        mkdir(HOME_DIR, 0777);
        FILE *mark = fopen(HAS_IPS_FILE, "w");
        if (mark) fclose(mark);
    }
    // the player left while a new version was ready: it went in on the way out, and the player is still leaving
    if (update_quit_after()) {
        log_line("update: in on the way out, closing again");
        goto out;
    }

    // straight away, so a game can't send the player back here again if anything below goes wrong
    if (back_to_game && !sl_forward_install(TITLE_ID, 1, true)) {
        log_line("forward: couldn't write the game patches");
        back_to_game = 0;
    }
    // a newer app downloaded before and not put in yet (the player said Later): the main screen asks again. An update
    // goes in only when the player taps Update now: it used to go in by itself at start-up or on leaving the app, and
    // the updater seemed to open at random
    update_waiting();  // (clears what an older app left from a background download)

    // no "checking badgecade.com" screen: the app opens on the setup.json it saved last time, and the background check
    // (bg_run) brings the new one, the proxyless answer and any newer app while the player carries on
    bg.known = file_read(MANIFEST_CACHE, &bg.known_size);
    if (bg.known) manifest = json_loadb(bg.known, bg.known_size, 0, NULL);
    state = state_load();
    u64 detect_from = osGetTime();
    sys_detect(&info);
    log_line("start: system read in %llu ms", (unsigned long long)(osGetTime() - detect_from));
    // old SpotPass copies fill Badge Arcade's 16-file extdata (004-6006): keep the newest, every start. Online, the
    // background check does it while the menu shows (the screen stays black until then); offline, here
    if (online) bg.tidy_game = info.game;
    else spotpass_tidy(info.game);
    if (info.luma_crash_dump_count)
        log_line("LUMA_CRASH_DUMPS count=%u latest=%s bytes=%llu origin=unknown contents_not_read",
                 info.luma_crash_dump_count, info.luma_crash_dump_latest,
                 (unsigned long long)info.luma_crash_dump_bytes);
    if (online) {
        if (json_is_true(json_object_get(state, "setup_done"))) {
            bg.proxyless_body = proxyless_request(state, &info);
            proxyless_in_background = bg.proxyless_body != NULL;
        }
        bg.report_body = autoreport_prepare(state, info.game);
        const char *badge_user = json_string_value(json_object_get(state, "username"));
        const char *badge_token = json_string_value(json_object_get(state, "app_token"));
        static char badge_cert[600];
        if (badge_user && badge_token && nnid_device_cert(badge_cert, sizeof badge_cert))
            bg.badge_owner = json_pack("{s:s, s:s, s:I, s:s, s:s}", "username", badge_user, "app_token", badge_token,
                                       "device_id", (json_int_t)nnid_device_id(), "device_cert", badge_cert,
                                       "app_version", APP_VERSION);
        bg_start();
    }
    // no saved setup.json yet (the first start): setup needs it, so this once the start waits for it. On the way
    // back to a game: a few seconds at most, then the game with what's known
    if (online && (!manifest || back_to_game)) {
        ui_top("Hi there!", back_to_game ? "Your game's coming right up!" : "Let me get things ready...");
        for (;;) {
            u64 until = manifest ? osGetTime() + 4000 : U64_MAX;
            ui_wait(bg_wait_job, &until);
            bg_take(state);
            if (manifest || back_to_game) break;
            ui_mood("TalkThinkCrossHand_M00");
            ui_top("Hmm...", "I can't reach badgecade.com (%s). Is your Wi-Fi on?", setup_error());
            const char *options[] = {"Try again", "Continue without it", "Exit"};
            int pick = ui_choose("What now?", options, 3);
            if (pick == 1) break;
            if (pick != 0) goto out;
            bg_finish();
            bg_start();
        }
    }
    music_loading(false);  // (the main tune)

    if (!aptMainLoop()) goto out;
    if (back_to_game && json_is_true(json_object_get(state, "setup_done"))) {
        if (apply_and_point_games(state, &info)) {
            log_line("forward: back to %016llX", back_to_game);
            aptSetChainloader(back_to_game, MEDIATYPE_SD);
            chained = true;
            goto out;
        }
        // the patches couldn't be written: the game would just send the player back, so stay here
    }
    if (!manifest && !json_is_true(json_object_get(state, "setup_done"))) {
        ui_top("I need the internet", "To set things up I need badgecade.com. Connect to Wi-Fi and open me again!");
        ui_ok("OK");
    } else if (json_is_true(json_object_get(state, "setup_done"))) {
        if (online) letters_offer(false);
        helper(state, &info);
    } else {
        bg_take(state);  // (whatever the background check has found by now)
        setup(state, false);
    }

out:
    // HOME Menu may already have suspended DSP when it asks us to close. libctru's
    // ndspExit waits for a DSP shutdown reply without a timeout, which can hang here.
    // Process teardown reclaims the audio thread and buffers on this path.
    home_menu_closing = !aptMainLoop();
    bg_finish();
    bg_take(state);  // (frees what it found)
    // a newer app came down in the background: it goes in now, on the way out (the updater opens it and it closes again
    // at once). Closed from the HOME Menu, there's no handing over: it goes in at the next start
    (void)chained;
    json_decref(state);
    free(bg.known);
    // Restore the normal New 3DS clock before handing control back to HOME Menu.
    // The speedup flag otherwise stays set across the applet transition on some systems.
    osSetSpeedupEnable(false);
    json_decref(manifest);
    notify_exit();
    if (!home_menu_closing) music_exit();
    // never shut the network down under a transfer still running (the process ending takes the thread with it)
    if (log_finish()) net_exit();
    amExit();
    cfguExit();
    ui_exit();
    log_close();
    return 0;
}
