/* StickWalk - platform independent game logic and pixel renderer. */
#ifndef GAME_H
#define GAME_H
#include <stdint.h>

/* Exactly half the PSP's 480x272 screen; main.c scales it up 2x. */
#define VIEW_W 240
#define VIEW_H 136
#define STRIDE 256 /* GU textures need a power-of-two width */

typedef struct {
    int dir;   /* -1 left, 0 none, +1 right */
    int run;   /* held */
    int cross; /* pressed this frame: toggle auto-walk */
    int start; /* pressed this frame: toggle pause */
    int triangle; /* pressed this frame: toggle music */
} Input;

void game_init(void);
void game_update(const Input *in); /* one 60 Hz step */
int game_paused(void);
void game_draw(uint16_t *fb);      /* STRIDE * VIEW_H pixels, GU 5650 */
#endif
