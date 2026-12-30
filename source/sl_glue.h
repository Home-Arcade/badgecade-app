// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
bool scribblelit_here(void);
void scribblelit_menu(void);
void scribblelit_take_in(void);
bool scribblelit_give_back(void);

// Swapdoodle letters without ScribbleLit: asked once, only when the game is on this 3DS.
bool letters_on(void);
void letters_offer(bool ask_again);
void letters_menu(void);
void letters_remove(void);  // uninstalling, or turned off
