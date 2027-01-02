/* StickWalk - platform independent game logic and pixel renderer. */
#ifndef GAME_H
#define GAME_H
#include <stdint.h>

#ifdef WEB
#define GAME_VERSION "3.4.0"
#else
#define GAME_VERSION "2.2.0" /* the PSP version is on hold */
#endif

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
    int cross, circle, triangle, square, start;
} Input;

void game_init(void);
void game_update(const Input *in); /* one 60 Hz step */
int game_idle(void); /* paused or in a menu */
int game_fps(void);  /* the chosen frame rate, 60 or 30 */
/* For the FPS counter, once per frame, in microseconds: how long the last frame
 * stayed on screen, and how much of that was spent working. */
void game_frame_time(unsigned shown, unsigned work);
/* Saving. Hand game_load every save file found; the newest good one wins.
 * game_save returns how many bytes need writing now, to save file 0 or 1, or 0;
 * after writing, call game_save_done. The files take turns, so losing power
 * halfway leaves the older one intact. */
int game_load(const void *data, int size); /* 1 if it was a good save */
int game_save_size(void);
int game_save(const void **data, int *file, int quitting);
/* If the save being written has to be listed in the PSP's Saved Data Utility as
 * well, fills in its texts and returns 1. */
int game_save_listing(char title[64], char detail[128]);
void game_save_done(int ok, int listed);
void game_draw(uint16_t *fb);      /* STRIDE * VIEW_H pixels, GU 5650 */

#ifdef WEB /* keys and clicks */
enum { IN_MENU, IN_MODS, IN_PAUSE, IN_GAME };
int web_context(void);
int web_state(void);
void web_set_touch(int on);
int web_hover(int x, int y);
int web_click(int x, int y, int reach);
#endif

#ifdef WEB /* playing with friends; see the end of game.c */
enum { WEB_NOTHING, WEB_HOST, WEB_JOIN, WEB_LEAVE, WEB_OPEN };
int net_request(void);
int net_code(void);
int net_screen(void); /* 1 typing a code, 2 a name, 3 a name after one was taken,
                        * 4 the list of friends, 5 waiting after being removed */
char *net_name_buffer(void);
void net_named(int i);
void net_info(int i, int ping, int mic);
void net_name_done(int ok);
void net_kicked(int i); /* the next time i goes, say that the host removed them */
void net_type(int digit);
void net_ready(int code, int slot);
void net_failed(int notice);
void net_go(double at);
int net_playing(void);
void net_enter(int slot, double at);
void net_lead(int on);
void net_join_code(int code);
void net_pals_done(int roam);
void net_pal(int i, int state); /* 0 stranger, 1 asked them, 2 friend, 3 they asked */
void net_cooldown(int ms);
void net_wait(int ms);
void net_latency(int ms);
void net_host(int i);
double net_mine(int field);
void net_friend(int i, int used, int who, double pos, double speed, double phase,
                double height, double rise, double moving);
double net_world(int field);
void net_set_world(double anim, double time);
#endif
#endif
