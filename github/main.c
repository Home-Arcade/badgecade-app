// The BadgeCade CIA on GitHub: a small starter without anything of Nintendo's in it. Opened for the first time, it puts
// the updater on (updater/, the same one the app uses), which downloads the normal BadgeCade from badgecade.com and
// installs it in this one's place. From then on it is the same app as the website's, with nothing left to do.
// Copyright (C) 2026 BadgeCade (neotechspurts). GPL-3.0-or-later, see LICENSE.
#include <3ds.h>
#include <stdio.h>
#include <sys/stat.h>
#include "log.h"
#include "net.h"
#include "ui.h"
#include "update.h"

#define CIA "https://badgecade.com/app/BadgeCade.cia"
#define STARTED "sdmc:/3ds/BadgeCade/starter"  // it was handed to the updater before, and this one is still here

// what source/update.c shows and downloads with in the app: here it only puts the updater on
void ui_top(const char *title, const char *fmt, ...) { (void)title; (void)fmt; }
void ui_progress(const char *what, double done, double total, double speed_kib) { (void)what; (void)done; (void)total; (void)speed_kib; }
bool net_download(const char *url, const char *path, const char *what) { (void)url; (void)path; (void)what; return false; }
const char *net_error(void) { return ""; }

static bool wait_for_a(void) {  // A or a tap: true. B, START or closed: false
    printf("\n\n  \x1b[1;33mA: get BadgeCade     B: close\x1b[0m\n");
    while (aptMainLoop()) {
        hidScanInput();
        u32 keys = hidKeysDown();
        if (keys & (KEY_A | KEY_TOUCH)) return true;
        if (keys & (KEY_B | KEY_START)) return false;
        gspWaitForVBlank();
    }
    return false;
}

static void page(const char *text) {
    consoleClear();
    printf("\n  \x1b[1;33mBadgeCade\x1b[0m\n\n  %s\n", text);
    gspWaitForVBlank();
}

int main(void) {
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    amInit();
    romfsInit();
    struct stat st;
    bool go = true;
    if (stat(STARTED, &st) == 0) {
        page("Let's get the rest of BadgeCade.\n  Your 3DS needs Wi-Fi for this.");
        go = wait_for_a();
    }
    while (go) {
        page("Getting BadgeCade ready. Just a moment...");
        if (update_start(CIA, "now")) {  // (the updater says "Downloading BadgeCade now." and opens when this closes)
            FILE *f = fopen(STARTED, "w");
            if (f) fclose(f);
            break;
        }
        log_line("starter: %s", update_error());
        page("That didn't work:");
        printf("  %.150s\n", update_error());
        go = wait_for_a();
    }
    log_close();
    romfsExit();
    amExit();
    gfxExit();
    return 0;
}
