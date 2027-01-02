/* StickWalk - browser entry point. page.html calls these functions; the game
 * itself is the same game.c and audio.c the PSP runs. */
#include <string.h>
#include <emscripten.h>
#include "../src/game.h"
#include "../src/audio.h"

static uint16_t canvas[STRIDE * VIEW_H];
static uint32_t rgba[VIEW_W * VIEW_H];
static int16_t sound[4096 * 2];
static char loaded[256] __attribute__((aligned(8)));
static const void *to_save;
static int save_slot;

EMSCRIPTEN_KEEPALIVE void web_init(void) { game_init(); audio_init(); }
EMSCRIPTEN_KEEPALIVE int web_fps(void) { return game_fps(); }
EMSCRIPTEN_KEEPALIVE int web_idle(void) { return game_idle(); }
EMSCRIPTEN_KEEPALIVE void web_frame_time(int shown, int work) { game_frame_time(shown, work); }

/* Saves: the page copies bytes into web_load_buffer, or out of web_save_data. */
EMSCRIPTEN_KEEPALIVE char *web_load_buffer(void) { return loaded; }
EMSCRIPTEN_KEEPALIVE int web_load(int size) { return game_load(loaded, size); }
EMSCRIPTEN_KEEPALIVE int web_save(void) { return game_save(&to_save, &save_slot, 0); }
EMSCRIPTEN_KEEPALIVE const void *web_save_data(void) { return to_save; }
EMSCRIPTEN_KEEPALIVE int web_save_slot(void) { return save_slot; }
EMSCRIPTEN_KEEPALIVE void web_save_done(int ok) { game_save_done(ok, 1); }

/* What was pressed since the last step. The first five are a gamepad's buttons.
 * The rest are keys, which mean different things in menus and in the game. */
enum { CROSS = 1, CIRCLE = 2, SQUARE = 4, TRIANGLE = 8, START = 16,
       ENTER = 32, ESC = 64, SPACE = 128, UP = 256, AUTO = 512, PAUSE = 1024 };

EMSCRIPTEN_KEEPALIVE void web_step(int dir, int vert, int run, int mods, int p) {
    int at = web_context(), walking = at == IN_GAME, pausable = walking || at == IN_PAUSE;
    Input in = { .dir = dir, .vert = vert, .run = run, .l_up = mods };
    in.cross = p & (CROSS | SPACE) || (walking ? p & UP : p & ENTER);
    in.circle = p & CIRCLE || (walking && p & AUTO) || (!pausable && p & ESC);
    in.start = p & START || (pausable && p & (ESC | PAUSE));
    in.square = (p & SQUARE) != 0;
    in.triangle = (p & TRIANGLE) != 0;
    game_update(&in);
}

EMSCRIPTEN_KEEPALIVE uint32_t *web_draw(void) {
    game_draw(canvas);
    for (int y = 0; y < VIEW_H; y++)
        for (int x = 0; x < VIEW_W; x++) {
            uint32_t p = canvas[y * STRIDE + x], r = p & 31, g = p >> 5 & 63, b = p >> 11;
            rgba[y * VIEW_W + x] = 0xFF000000u | (b << 3 | b >> 2) << 16
                                 | (g << 2 | g >> 4) << 8 | (r << 3 | r >> 2);
        }
    return rgba;
}

EMSCRIPTEN_KEEPALIVE int16_t *web_sound(int frames) {
    audio_render(sound, frames);
    return sound;
}
