// SPDX-License-Identifier: GPL-3.0-or-later
// ScribbleLit's menu inside the helper. It appears once ScribbleLit's own app has moved in here
// (it stays out of the way for everyone else). Below it: Swapdoodle's letters as a part of BadgeCade itself.
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "log.h"
#include "setup.h"
#include "sl_core.h"
#include "sl_glue.h"
#include "sys.h"
#include "ui.h"

int sl_choose(const char *title, const char *text, const char *const *buttons, int count) {
    ui_top(title, "%s", text);
    return ui_choose(title, (const char **)buttons, count);
}

void sl_busy(const char *title, const char *text) { ui_top(title, "%s", text); }

bool scribblelit_here(void) { return sl_file_exists(SL_IN_BADGECADE); }

// The patches only work after a restart. On a real 3DS the HOME Menu can also lose this app's icon
// after ScribbleLit's setup, until another app is opened; a restart redraws the icons.
static void offer_restart(void) {
    static const char *const end[] = {"Restart now", "Later"};
    if (sl_choose("Restart your 3DS now?", "ScribbleLit starts working after a restart. If my icon is missing from the HOME Menu, a restart brings it back.", end, 2) == 0)
        APT_HardwareResetAsync();
}

// ScribbleLit was set up with its own app before this helper came: it moves in.
void scribblelit_take_in(void) {
    if (scribblelit_here() || !sl_own_app_installed() || !sl_is_set_up()) return;
    if (sl_move_to_helper()) {
        sl_tell("ScribbleLit moved in", "ScribbleLit now lives here, under More options, so its own icon is gone. Your notes keep working.");
        offer_restart();
    }
}

// Uninstalling BadgeCade: ScribbleLit goes back to its own app, patches untouched. False = stop uninstalling.
bool scribblelit_give_back(void) {
    static const char *const choices[] = {"Try again", "Uninstall anyway", "Keep BadgeCade"};
    while (scribblelit_here()) {
        sl_busy("ScribbleLit", "Giving ScribbleLit its own app back first...");
        if (sl_move_to_own_app()) return true;
        int pick = sl_choose("ScribbleLit", "I couldn't download ScribbleLit's own app. If you uninstall anyway, its patches stay, and you can get the app from sl.badgecade.com.", choices, 3);
        if (pick == 1) return true;
        if (pick != 0) return false;
    }
    return true;
}

void scribblelit_menu(void) {
    static const char *const menu[] = {"Set up ScribbleLit", "Report a note", "Remove ScribbleLit", "Back"};
    frdInit(true);
    for (bool open = true; open;) {
        int pick = sl_choose("ScribbleLit", "Friend notes for Swapdoodle and Swapnote, and Flipnote Studio 3D's gallery.", menu, 4);
        if (pick == 0) {
            if (sl_set_up()) offer_restart();
        } else if (pick == 1) sl_report_note();
        else if (pick == 2) open = !sl_remove_all();
        else open = false;
    }
    frdExit();
}

// ---- Swapdoodle letters, with your Badge Arcade badges as stickers ----

#define SPOTPASS_PATCH "sdmc:/luma/sysmodules/0004013000003402.ips"
#define LETTERS_ON "sdmc:/3ds/BadgeCade/letters-on"
#define LETTERS_ASKED "sdmc:/3ds/BadgeCade/letters-asked"

// Where SpotPass sends letters (system 11.17's module, the same places as sl_patches.h BOSS_IPS). They share the
// file with BadgeCade's own policy list record (setup.json "proxyless-spotpass"), which stays when it's there.
static const unsigned char PLAIN_HTTP[] = {0x01, 0xE0};
static const unsigned char LETTERS_HOST[23] = "sl.badgecade.com:18100";
static const unsigned char LETTERS_POLICY[36] = "http://sl.badgecade.com:18100";
static const unsigned char BADGECADE_POLICY[36] = "https://npdl.badgecade.com";
static const IpsRecord SPOTPASS[] = {
    {0x00F088, PLAIN_HTTP, sizeof PLAIN_HTTP},
    {0x047E59, LETTERS_HOST, sizeof LETTERS_HOST},
    {0x0074F0, LETTERS_POLICY, sizeof LETTERS_POLICY},
};

static void marker(const char *path) {
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/BadgeCade", 0777);
    FILE *f = fopen(path, "w");
    if (f) fclose(f);
}

// What the SpotPass patch file holds: BadgeCade's policy list, another app's letters (NetPass)
static void spotpass_file(bool *own_policy, bool *others) {
    static const IpsRecord policy = {0x0074F0, BADGECADE_POLICY, sizeof BADGECADE_POLICY};
    static unsigned char held[0x4000];
    *own_policy = *others = false;
    FILE *f = fopen(SPOTPASS_PATCH, "rb");
    if (!f) return;
    size_t got = fread(held, 1, sizeof held, f);
    fclose(f);
    *own_policy = ips_contains(held, got, &policy, 1);
    for (size_t i = 0; i + 7 <= got && !*others; i++) *others = !memcmp(held + i, "netpass", 7);
}

bool letters_on(void) { return sl_file_exists(LETTERS_ON); }

static bool letters_set_up(void) {
    char why[200] = "";
    bool own_policy, others;
    sl_busy("Setting up letters...", "One moment!");
    frdInit(true);
    bool ok = sl_letters_join(why, sizeof why);
    frdExit();
    if (ok) ok = sl_letters_games(why, sizeof why);
    if (ok) {
        spotpass_file(&own_policy, &others);
        ok = setup_ips_change(SPOTPASS_PATCH, SPOTPASS, own_policy ? 2 : 3, true);
        if (!ok) snprintf(why, sizeof why, "%.190s", setup_error());
    }
    if (!ok) {
        letters_remove();
        log_line("letters: not set up: %s", why);
        sl_tell("Letters aren't set up", why);
        return false;
    }
    marker(LETTERS_ON);
    log_line("letters: set up");
    return true;
}

void letters_offer(bool ask_again) {
    static const char *const answers[] = {"Yes, please", "No, thanks"};
    static const char *const end[] = {"Restart now", "Later"};
    bool own_policy, others;
    if (letters_on() || scribblelit_here() || sl_own_app_installed() || !sl_letters_possible()) return;
    if (!ask_again && sl_file_exists(LETTERS_ASKED)) return;
    spotpass_file(&own_policy, &others);
    if (others) {  // NetPass carries this 3DS's letters: leave them there
        log_line("letters: another app's SpotPass patch is here, not asked");
        return;
    }
    int pick = sl_choose("Letters with your badges!",
                         "You have Swapdoodle! I can bring its letters back, and you can put your badges on them.\n\n"
                         "Letters go through BadgeCade to the friends you pick. They aren't encrypted on the way. To know "
                         "it's you, I send a code made from your friend account, not your password.", answers, 2);
    if (pick < 0) return;  // (B, or the HOME Menu closing us: ask another time)
    marker(LETTERS_ASKED);
    if (pick != 0 || !letters_set_up()) return;
    if (sl_choose("Letters are ready!", "After a restart, open Swapdoodle and write a friend. They need letters turned on too.",
                  end, 2) == 0)
        APT_HardwareResetAsync();
}

void letters_remove(void) {
    if (sl_file_exists(SPOTPASS_PATCH) && !setup_ips_change(SPOTPASS_PATCH, SPOTPASS, 3, false))
        log_line("letters: SpotPass patch not removed: %s", setup_error());
    sl_letters_games_off();
    remove(LETTERS_ON);
}

void letters_menu(void) {
    static const char *const menu[] = {"Report a letter", "Turn letters off", "Back"};
    int pick = sl_choose("Swapdoodle letters", "Did someone send you something mean? Report it here.", menu, 3);
    if (pick == 0) {
        frdInit(true);
        sl_report_note();
        frdExit();
    } else if (pick == 1) {
        letters_remove();
        sl_tell("Letters are off", "Restart your 3DS. Letters you already have stay in Swapdoodle.");
    }
}
