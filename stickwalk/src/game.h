/* StickWalk - platform independent game logic and pixel renderer. */
#ifndef GAME_H
#define GAME_H
#include <stdint.h>

#define GAME_VERSION "1.3.2"

/* Exactly half the PSP's 480x272 screen; main.c scales it up 2x. */
#define VIEW_W 240
#define VIEW_H 136
#define STRIDE 256 /* GU textures need a power-of-two width */

typedef struct {
    /* held */
    int dir;  /* -1 left, 0 none, +1 right */
    int vert; /* -1 up, 0 none, +1 down (menu only) */
    int run;
    int l_up; /* L and Up together: open or close the mod menu */
    /* pressed this frame */
    int cross, circle, triangle, start;
} Input;

void game_init(void);
void game_update(const Input *in); /* one 60 Hz step */
int game_idle(void); /* paused or in a menu */
int game_fps(void);  /* the chosen frame rate, 60 or 30 */
/* For the FPS counter, once per frame, in microseconds: how long the last frame
 * stayed on screen, and how much of that was spent working. */
void game_frame_time(unsigned shown, unsigned work);
void game_draw(uint16_t *fb);      /* STRIDE * VIEW_H pixels, GU 5650 */
#endif
