#pragma once
#include <citro2d.h>
#include <stdbool.h>

// The Badge Arcade Bunny in 3D: the game's model and moves (romfs/bunny, from
// tools/bunny_convert.py), posed on the CPU and drawn into his own picture each frame.
bool bunny_init(void);
void bunny_exit(void);
void bunny_act(const char *name);      // a move once ("TalkNod_M00"...), then his idle
bool bunny_acting(void);               // a move from bunny_act is still playing
void bunny_talk(float seconds);        // his mouth moves for a while
void bunny_update(float seconds);      // advance his animation
void bunny_render(void);               // into his picture (call inside a frame, before 2D)
C2D_Image bunny_image(void);           // his picture, to draw with citro2d
