#pragma once
#include <stdbool.h>

void music_init(void);
void music_exit(void);
// loading screens: true cross-fades to the loading tune, false back to the main one
void music_loading(bool on);  // the app starts with it on, for the start-up check
void music_tick(float seconds);  // every frame, for the fades
void music_click(void);
void music_mute(bool on);  // true: silent at once; false: fades back in  // a short tick: something was tapped or pressed
