/* StickWalk - game logic and pixel renderer.
 *
 * Nothing in the world is stored: every shop, stall and jeepney is derived
 * from a hash of its position, so Colon Street never ends and never repeats, and
 * is the same when you walk back. */
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "game.h"
#include "audio.h"

#define HORIZON 97         /* the city covers everything from here down */
#define GROUND 110        /* y of the near traffic lane */
#define PX_PER_M 16
#define SIGN_PX (50 * PX_PER_M) /* a distance sign every 50 m */
#define DAY_FRAMES (120 * 60)   /* a full day lasts two minutes */
#define WALK_SPEED 0.62f  /* pixels per frame */
#define RUN_SPEED 1.5f
#define GRAVITY 0.14f
#define JUMP_SPEED 2.12f  /* 16 pixels high, about half a second */
#define PI 3.14159265f

#ifndef START_TIME
#define START_TIME 0.0f   /* 0 day, .42 sunset, .7 night, .92 dawn */
#endif

enum { CLEAR, SUNNY, FOGGY, SNOWY, SNOWSTORM, LIGHT_RAIN, MEDIUM_RAIN, HEAVY_RAIN,
       STORM, TORNADO, NWEATHER };

/* Each kind of weather is a mix of these, 0..1. The current mix eases towards
 * the chosen one, so the weather rolls in rather than switching. */
typedef union {
    struct { float clouds, rays, fog, dark, white, flakes, wind, rain, funnel; };
    float v[9];
} Weather;

static const Weather weathers[NWEATHER] = {
    /*               clouds rays  fog   dark  white flakes wind rain funnel */
    [CLEAR]     = {{ .66f, 0,    0,    0,    0,    0,    0,    0,   0 }},
    [SUNNY]     = {{ 0,    1,    0,    0,    0,    0,    0,    0,   0 }},
    [FOGGY]     = {{ 0,    0,    .9f,  0,    0,    0,    0,    0,   0 }},
    [SNOWY]     = {{ .8f,  0,    .25f, .2f,  1,    .5f,  .1f,  0,   0 }},
    [SNOWSTORM] = {{ 0,    0,    .7f,  .3f,  1,    1,    1,    0,   0 }},
    [LIGHT_RAIN]  = {{ .9f, 0,   .05f, .2f,  0,    0,    .05f, .25f, 0 }},
    [MEDIUM_RAIN] = {{ 1,   0,   .12f, .4f,  0,    0,    .15f, .55f, 0 }},
    [HEAVY_RAIN]  = {{ 1,   0,   .3f,  .6f,  0,    0,    .25f, 1,    0 }},
    [STORM]     = {{ 1,    0,    .1f,  .75f, 0,    0,    .45f, 1,   0 }},
    [TORNADO]   = {{ 1,    0,    .1f,  .7f,  0,    0,    1,    0,   1 }},
};

static struct {
    int speed, jump; /* multipliers, 1..5 */
    int freeze;      /* day/night cycle stopped */
    int weather;
    int show_fps; /* FPS_OFF, FPS_NUMBER or FPS_GRAPH */
    int open, row;
    int combo; /* L + Up held last step */
} mod;

enum { PLAYING, MAIN_MENU, OPTIONS, CONTROLS, ABOUT, CHARACTERS,
       NAMES, PICK, FRIENDS, JOIN, LOBBY, NOTICE, COOLDOWN, PALS /* browser only */ };

static struct {
    int screen, row;
    int version;       /* shown on the About page */
    int held, repeat;  /* key repeat, shared by every menu */
    int cheats, fps;   /* options */
    int who;           /* chosen character */
} ui;

/* What goes in the save file. Settings are kept up to date by themselves; the
 * walk only changes when the player saves it. */
typedef struct {
    uint32_t magic, count;  /* the file with the highest count is the newest */
    struct { int32_t who, cheats, fps, show_fps, music; } set;
    int32_t has_walk, speed, jump, freeze, weather, facing, autowalk;
    float time;
    int64_t pos;
    uint32_t listed, sum;   /* listed: given to the Saved Data Utility too */
} Save;

#define SAVE_MAGIC 0x31575453u /* "STW1" */
enum { MSG_NONE, MSG_SAVING, MSG_SAVED, MSG_UNLISTED, MSG_FAILED, NMESSAGES };

static Save saved, next_save; /* as on the memory stick, and being written */
static struct { int walk, list, message, skip_frame; } saving;

static Weather wx;

#define FRAME_US 16683 /* one screen refresh */
#define HISTORY 80     /* frames in the graph, one pixel column each */
enum { FPS_OFF, FPS_NUMBER, FPS_GRAPH, FPS_MODES };

static unsigned frame_goal(void) { return FRAME_US * (60 / ui.fps); }

static struct {
    unsigned shown[HISTORY], work[HISTORY]; /* ring buffers, microseconds */
    int next, stutters;
    unsigned frames, time, work_sum, busiest; /* the current half second */
    int fps, load, frame_tenths, work_tenths; /* the last one; 0.1 ms units */
} perf;

static struct {
    int64_t pos;   /* world position, 1/256 pixel */
    float speed;   /* signed, pixels per frame */
    float phase;   /* walk cycle, 0..1 */
    float time;    /* time of day, 0..1 */
    int facing, autowalk, paused;
    unsigned frame; /* since the walk began; stops in the mod menu */
    unsigned anim;  /* weather and sky keep moving behind the menu */
    float height, rise; /* above the road, and upward speed */
    int jump_wait;  /* remembers a press made just before landing */
    float drift, fall; /* how far wind and gravity have carried snow and rain */
    int next_bolt, flash, thunder_in;
    uint32_t bolt_seed;
} g;

static uint16_t *fb;

/* ---- helpers ---------------------------------------------------------- */

static int between(int v, int lo, int hi) { return v >= lo && v <= hi; }

static uint32_t hash(int x, uint32_t seed) {
    uint32_t h = (uint32_t)x * 374761393u + seed * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    h *= 2246822519u;
    return h ^ (h >> 15);
}

/* Smooth 1D noise, 0..1, with a feature every 2^shift pixels. Neighbouring
 * columns share their two corner values, so those are kept between calls. */
static float noise(int x, int shift, uint32_t seed) {
    static struct { int cell, used; float a, b; } cache[128];
    int cell = x >> shift;
    typeof(cache[0]) *c = &cache[seed & 127];
    if (!c->used || c->cell != cell) {
        c->used = 1;
        c->cell = cell;
        c->a = (hash(cell, seed) & 1023) * (1 / 1023.0f);
        c->b = (hash(cell + 1, seed) & 1023) * (1 / 1023.0f);
    }
    float f = (float)(x - cell * (1 << shift)) / (float)(1 << shift);
    f = f * f * (3 - 2 * f);
    return c->a + (c->b - c->a) * f;
}

/* Table sine for effects that need hundreds a frame; sinf is slow on PSP. */
static float wave(float a) {
    static float table[256];
    if (table[64] == 0)
        for (int i = 0; i < 256; i++) table[i] = sinf(i * (PI / 128));
    return table[(int)(a * (128 / PI)) & 255];
}

static inline void px(int x, int y, uint16_t c) {
    if ((unsigned)x < VIEW_W && (unsigned)y < VIEW_H) fb[y * STRIDE + x] = c;
}

typedef uint32_t __attribute__((may_alias)) pair; /* two pixels at once */

static void rect(int x, int y, int w, int h, uint16_t c) {
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > VIEW_W) x1 = VIEW_W;
    if (y1 > VIEW_H) y1 = VIEW_H;
    if (x >= x1) return;
    const uint32_t cc = c | (uint32_t)c << 16;
    for (; y < y1; y++) {
        uint16_t *p = fb + y * STRIDE + x;
        int n = x1 - x;
        if (x & 1) { *p++ = c; n--; }
        for (; n >= 2; n -= 2, p += 2) *(pair *)p = cc;
        if (n) *p = c;
    }
}

static void disc(int cx, int cy, int r, uint16_t c) {
    for (int y = -r; y <= r; y++) {
        int x = r;
        while (x * x + y * y > r * r + r / 2) x--;
        rect(cx - x, cy + y, 2 * x + 1, 1, c);
    }
}

static void line(float x0, float y0, float x1, float y1, uint16_t c) {
    float dx = x1 - x0, dy = y1 - y0;
    int n = (int)(fmaxf(fabsf(dx), fabsf(dy)) + 0.5f);
    for (int i = 0; i <= n; i++) {
        float t = n ? (float)i / n : 0;
        int x = (int)floorf(x0 + dx * t + 0.5f);
        int y = (int)floorf(y0 + dy * t + 0.5f);
        px(x, y, c);
        px(x + 1, y, c); /* two pixels thick */
    }
}

/* ---- palette ---------------------------------------------------------- */

enum { SKY_TOP, SKY_LOW, MOUNT, SNOW, FAR, FAR_WIN, ASPHALT, ROAD_LINE, POLE,
       WIRE, PAVE, PAVE_SEAM, PAVE_WORN, SHADOW, TYRE, CLOUD, INK, HUD, NCOL };

static const uint32_t keys[4][NCOL] = {
    /* day */
    { 0x4AA3E8, 0xC4ECF5, 0x7FB39A, 0xF2F8FC, 0xA9C0D0, 0x8AA5BA, 0x8C8E96,
      0xE8E4D0, 0xA39C90, 0x3A3A44, 0xD2C8B4, 0xB0A590, 0xC4B8A2, 0x6C6E78,
      0x2C2C34, 0xFFFFFF, 0x1B1B24, 0x1B2A3C },
    /* sunset and dawn */
    { 0x5B4B8A, 0xFFB070, 0x8A6480, 0xFFD2B8, 0xA0708A, 0xFFD088, 0x7C6A78,
      0xE8C0A0, 0x80686C, 0x34283A, 0xC09A88, 0x9A7870, 0xB08C7C, 0x5C4C5C,
      0x281E2C, 0xFFCFB0, 0x1E1420, 0xFFF0D8 },
    /* night */
    { 0x0B1030, 0x2C3C6C, 0x1C2C4C, 0x5C6C98, 0x222E56, 0xC8A860, 0x2C3048,
      0x8088A0, 0x464A64, 0x0C0E1E, 0x444A68, 0x343A56, 0x3C4260, 0x1E2238,
      0x10121E, 0x3A4878, 0xE8ECFF, 0xE8ECFF },
    /* midnight */
    { 0x04061A, 0x151F45, 0x101C38, 0x414E78, 0x151E40, 0x806C48, 0x1E2136,
      0x5C6480, 0x343850, 0x060812, 0x30354F, 0x242840, 0x2A2F48, 0x141728,
      0x0A0C16, 0x242F56, 0xE8ECFF, 0xE8ECFF },
};

/* Paint for walls, vehicles, goods and clothes. The light of the hour is
 * applied to all of it at once. RED to WHITE are also the sign colours. */
enum { CREAM, PINK, MINT, PALE_BLUE, CONCRETE, OCHRE, RED, BLUE, GREEN, ORANGE,
       WHITE, STEEL, WOODEN, LEAFY, SKIN, DARK_PAINT, NPAINT };

static const uint32_t paints[NPAINT] = {
    0xEADFC0, 0xE0A9A0, 0xA9CDB4, 0xA4C2D8, 0xB9B6AE, 0xF0C04C, 0xD8403C,
    0x3468B8, 0x2E9858, 0xF08A30, 0xF6F4EC, 0xC6CCD4, 0x9A6A44, 0x4FA04A,
    0xB57C54, 0x50505E };

static uint16_t paint[NPAINT], shade[NPAINT]; /* lit side, and its shadow */
static uint16_t sign[NPAINT];                 /* glows at night */
static float hour_light[3];
static uint16_t glass_dark, glass_lit, glass_shop, glass_lamp;
static uint16_t pal[NCOL];
static float sky_top[3], sky_low[3], murk[3]; /* murk: fog and storm cloud */
static uint16_t fog_col, storm_col, storm_lit;
static float night; /* 0..1, how dark it is */

static uint16_t pack(float r, float gr, float b) {
    return (uint16_t)(((int)r >> 3) | (((int)gr >> 2) << 5) | (((int)b >> 3) << 11));
}

static void mix(uint32_t a, uint32_t b, float f, float out[3]) {
    for (int i = 0; i < 3; i++) {
        int s = 16 - 8 * i;
        float u = (a >> s) & 255, v = (b >> s) & 255;
        out[i] = u + (v - u) * f;
    }
}

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static void blend(float c[3], const float to[3], float f) {
    for (int i = 0; i < 3; i++) c[i] += (to[i] - c[i]) * f;
}

static uint16_t pack3(const float c[3]) { return pack(c[0], c[1], c[2]); }

/* Tints the colours of the time of day to suit the weather. */
static void weather_palette(float col[NCOL][3]) {
    /* Distance decides how much fog swallows a layer. */
    static const float depth[NCOL] = {
        [MOUNT] = .9f, [SNOW] = .6f, [FAR] = .75f, [FAR_WIN] = .8f,
        [ASPHALT] = .25f, [ROAD_LINE] = .25f, [POLE] = .35f, [WIRE] = .4f,
        [PAVE] = .15f, [PAVE_SEAM] = .15f, [PAVE_WORN] = .15f, [SHADOW] = .2f,
        [TYRE] = .2f, [CLOUD] = .6f };
    static const float snow_on[NCOL] = {
        [MOUNT] = .6f, [FAR] = .35f, [ASPHALT] = .45f, [ROAD_LINE] = .3f,
        [PAVE] = .75f, [PAVE_SEAM] = .5f, [PAVE_WORN] = .6f };
    static const float black[3] = { 0, 0, 0 }, gold[3] = { 255, 235, 120 };
    static const float white[3] = { 255, 255, 255 };
    float snow[3], lum = (sky_low[0] + sky_low[1] + sky_low[2]) / 3;

    for (int i = 0; i < 3; i++) {
        snow[i] = col[SNOW][i];
        murk[i] = (lum * .7f + sky_low[i] * .3f) * (1 - .6f * wx.dark);
        murk[i] += night * (26 + i * 13); /* moonlit, or it all goes black */
    }
    blend(sky_top, murk, clamp01(wx.fog + wx.dark * .9f));
    blend(sky_low, murk, clamp01(wx.fog + wx.dark * .5f));
    for (int c = 0; c < INK; c++) {
        blend(col[c], snow, snow_on[c] * wx.white);
        blend(col[c], black, wx.dark * .35f);
        blend(col[c], murk, depth[c] * wx.fog);
    }
    blend(col[PAVE], gold, .15f * wx.rays * (1 - night));

    float f = g.flash * .04f; /* lightning: one soft glow, not a strobe */
    blend(sky_top, white, f);
    blend(sky_low, white, f);

    float s[3] = { murk[0], murk[1], murk[2] };
    fog_col = pack3(murk);
    blend(s, black, .35f);
    storm_col = pack3(s);
    blend(s, white, .12f + .1f * night);
    storm_lit = pack3(s);
}

/* light: how much red, green and blue the sky gives at this hour. */
static void paint_palette(const float light[3]) {
    static const float gold[3] = { 255, 235, 120 };
    for (int p = 0; p < NPAINT; p++) {
        float raw[3], lit[3], glow[3];
        mix(paints[p], paints[p], 0, raw);
        for (int i = 0; i < 3; i++) {
            lit[i] = raw[i] * light[i] * (1 - .3f * wx.dark);
            glow[i] = raw[i] * (1 - .2f * night);
        }
        blend(lit, gold, .1f * wx.rays * (1 - night));
        blend(lit, murk, .4f * wx.fog);
        blend(glow, murk, .25f * wx.fog);
        paint[p] = pack3(lit);
        sign[p] = pack3(glow);
        for (int i = 0; i < 3; i++) lit[i] *= .76f;
        shade[p] = pack3(lit);
    }
    /* Lights come on at night and in a storm. */
    float on = clamp01(fmaxf(night * 1.5f, wx.dark)), c[3];
    mix(0x5C7488, 0x1C2440, night, c);
    blend(c, murk, .4f * wx.fog);
    glass_dark = pack3(c);
    mix(0x7C98AC, 0xE0A850, on, c);
    blend(c, murk, .3f * wx.fog);
    glass_lit = pack3(c);
    mix(0xC8B898, 0x94683C, on, c); /* never as bright as the stickman at night */
    blend(c, murk, .3f * wx.fog);
    glass_shop = pack3(c);
    mix(0xF0ECD0, 0xFFE890, on, c);
    glass_lamp = pack3(c);
}

static void update_palette(void) {
    static const struct { float t; int key; } stops[] = {
        { 0, 0 }, { .32f, 0 }, { .42f, 1 }, { .52f, 2 },
        { .68f, 3 }, { .82f, 2 }, { .92f, 1 }, { 1.0f, 0 }
    };
    int i = 0;
    while (i < 6 && g.time >= stops[i + 1].t) i++;
    float f = (g.time - stops[i].t) / (stops[i + 1].t - stops[i].t);
    int a = stops[i].key, b = stops[i + 1].key;
    float col[NCOL][3];
    for (int c = 0; c < NCOL; c++) mix(keys[a][c], keys[b][c], f, col[c]);
    mix(keys[a][SKY_TOP], keys[b][SKY_TOP], f, sky_top);
    mix(keys[a][SKY_LOW], keys[b][SKY_LOW], f, sky_low);
    night = (a >= 2) * (1 - f) + (b >= 2) * f;
    weather_palette(col);
    static const float lights[4][3] = {
        { 1, 1, 1 }, { 1, .80f, .74f }, { .38f, .42f, .60f }, { .26f, .29f, .46f } };
    for (int k = 0; k < 3; k++) hour_light[k] = lights[a][k] + (lights[b][k] - lights[a][k]) * f;
    paint_palette(hour_light);
    for (int c = 0; c < NCOL; c++) pal[c] = pack3(col[c]);

    /* These switch instead of fading: halfway they would match the scenery. */
    uint32_t ink = keys[night > 0.35f ? 2 : 0][INK];
    uint32_t hud = keys[(g.time > 0.37f && g.time < 0.96f) || wx.dark > .4f ? 2 : 0][HUD];
    pal[INK] = pack(ink >> 16, ink >> 8 & 255, ink & 255);
    pal[HUD] = pack(hud >> 16, hud >> 8 & 255, hud & 255);
}

/* ---- playing with friends (browser only) ------------------------------- */

#ifdef WEB
/* Everyone runs their own walker and sends where it is. The host passes that on
 * and decides the time of day and the traffic. Nobody has mods. page.html does the talking. */
#define HUD_DOWN 14 /* the ping has the top right corner */
#define PLAYERS 4 /* in a private game */
#define CROWD 50  /* in the open freeroam, whose host can change */
#define NAME_MAX 12
enum { NET_OFF, NET_CONNECTING, NET_LOBBY, NET_PLAYING };

typedef struct {
    int used, who, facing;
    float speed, phase, height, rise, moving; /* moving: real pixels per frame */
    double pos;                               /* pixels */
    char name[NAME_MAX + 1];
    int kicked;
    int pal;       /* PAL_NONE and so on: are we friends? */
    int ping, mic; /* ms to the server and back; -1 unknown */
} Friend;

static struct {
    int state, hosting, me, code, request;
    int taken;           /* asked for another name, to try the same game again */
    int digit[3], at;    /* the code being typed */
    int notice, back;    /* a message to show, and where to go after it */
    int kick, sure;      /* a seat the host may be removing, and steps left to confirm */
    double last_pos;
    int host;            /* the seat of whoever hosts; it can change */
    int open;            /* in, or on the way to, the freeroam */
    int details;         /* the panel behind the ping is open */
    int log[HISTORY], log_next, log_wait; /* the ping, twice a second */
    int back_row, wait;  /* wait: ms before a removed player may come back */
    Friend f[CROWD];
    struct { char text[40]; int slot, left; } news[3]; /* oldest first; left: steps to show */
} net;

enum { PAL_NONE, PAL_SENT, PAL_FRIEND, PAL_ASKS };
#define WAIT_MS 180000 /* three minutes */

static const char *const notices[] = { "", "NO GAME FOUND WITH THAT CODE", "THAT GAME IS FULL",
    "COULD NOT REACH THE GAME SERVICE", "THE HOST LEFT THE GAME", "CONNECTION LOST",
    "FRIENDS ONLY WORK ON THE PUBLIC WEB PAGE", "THE HOST REMOVED YOU FROM THE GAME" };
#define HOST_LEFT 4
#define NAME_TAKEN 8 /* not a notice: the name page says it */
#define NNOTICES ((int)(sizeof notices / sizeof *notices))

static int net_on(void) { return net.state == NET_PLAYING; }

static uint16_t slot_color(int i) {
    static const uint32_t rgb[8] = { 0xFFD65A, 0x7BE08A, 0xFF9AB0, 0x8CC8FF, 0xFFB070,
                                     0xC8A8FF, 0xF2F2F2, 0x6FE0D8 };
    i &= 7;
    return pack(rgb[i] >> 16, rgb[i] >> 8 & 255, rgb[i] & 255);
}

static int lane(int i) { return GROUND + 9 + (i & 3) * 4; } /* so nobody hides the others */
#else
static int net_on(void) { return 0; }
#define HUD_DOWN 0
#endif

/* ---- text (pixel font, 5 rows high) ------------------------------------ */

typedef struct { uint8_t w, row[5]; } Glyph; /* leftmost pixel = highest bit */

static const Glyph *glyph(char c) {
    static const Glyph digits[10] = {
        { 3, { 7, 5, 5, 5, 7 } }, { 3, { 2, 6, 2, 2, 7 } }, { 3, { 7, 1, 7, 4, 7 } },
        { 3, { 7, 1, 7, 1, 7 } }, { 3, { 5, 5, 7, 1, 1 } }, { 3, { 7, 4, 7, 1, 7 } },
        { 3, { 7, 4, 7, 5, 7 } }, { 3, { 7, 1, 1, 1, 1 } }, { 3, { 7, 5, 7, 5, 7 } },
        { 3, { 7, 5, 7, 1, 7 } } };
    static const Glyph letters[26] = {
        /* A */ { 3, { 2, 5, 7, 5, 5 } }, { 3, { 6, 5, 6, 5, 6 } },
        /* C */ { 3, { 3, 4, 4, 4, 3 } }, { 3, { 6, 5, 5, 5, 6 } },
        /* E */ { 3, { 7, 4, 6, 4, 7 } }, { 3, { 7, 4, 6, 4, 4 } },
        /* G */ { 3, { 3, 4, 5, 5, 3 } }, { 3, { 5, 5, 7, 5, 5 } },
        /* I */ { 3, { 7, 2, 2, 2, 7 } }, { 3, { 1, 1, 1, 5, 2 } },
        /* K */ { 3, { 5, 5, 6, 5, 5 } }, { 3, { 4, 4, 4, 4, 7 } },
        /* M */ { 5, { 17, 27, 21, 17, 17 } }, { 4, { 9, 13, 11, 9, 9 } },
        /* O */ { 3, { 7, 5, 5, 5, 7 } }, { 3, { 6, 5, 6, 4, 4 } },
        /* Q */ { 3, { 2, 5, 5, 7, 3 } }, { 3, { 6, 5, 6, 5, 5 } },
        /* S */ { 3, { 3, 4, 2, 1, 6 } }, { 3, { 7, 2, 2, 2, 2 } },
        /* U */ { 3, { 5, 5, 5, 5, 7 } }, { 3, { 5, 5, 5, 5, 2 } },
        /* W */ { 5, { 17, 17, 21, 27, 17 } }, { 3, { 5, 5, 2, 5, 5 } },
        /* Y */ { 3, { 5, 5, 2, 2, 2 } }, { 3, { 7, 1, 2, 4, 7 } } };
    static const Glyph dash = { 3, { 0, 0, 7, 0, 0 } }, colon = { 1, { 0, 1, 0, 1, 0 } },
                       dot = { 1, { 0, 0, 0, 0, 1 } },
                       less = { 3, { 1, 2, 4, 2, 1 } }, more = { 3, { 4, 2, 1, 2, 4 } },
                       plus = { 3, { 0, 2, 7, 2, 0 } },
                       percent = { 3, { 5, 1, 2, 4, 5 } },
                       comma = { 2, { 0, 0, 0, 1, 2 } },
                       slash = { 3, { 1, 1, 2, 4, 4 } }, space = { 3, { 0 } };
    if (c >= '0' && c <= '9') return &digits[c - '0'];
    if (c >= 'A' && c <= 'Z') return &letters[c - 'A'];
    switch (c) {
    case '-': return &dash;
    case ':': return &colon;
    case '.': return &dot;
    case '<': return &less;
    case '>': return &more;
    case '+': return &plus;
    case '%': return &percent;
    case ',': return &comma;
    case '/': return &slash;
    default: return &space;
    }
}

static int text_width(const char *s) {
    int w = -1;
    while (*s) w += glyph(*s++)->w + 1;
    return w;
}

static void text(int x, int y, const char *s, int scale, uint16_t c) {
    for (; *s; s++) {
        const Glyph *gl = glyph(*s);
        for (int r = 0; r < 5; r++)
            for (int i = 0; i < gl->w; i++)
                if (gl->row[r] >> (gl->w - 1 - i) & 1)
                    rect(x + i * scale, y + r * scale, scale, scale, c);
        x += (gl->w + 1) * scale;
    }
}

static void text_center(int cx, int y, const char *s, int scale, uint16_t c) {
    text(cx - text_width(s) * scale / 2, y, s, scale, c);
}

/* Big lettering with an outline, readable over the sun, moon and clouds. */
static void outlined(int cx, int y, const char *s, int scale, uint16_t c) {
    uint16_t edge = pal[night > 0.35f ? SKY_TOP : INK];
    for (int dy = -1; dy <= 2; dy++)
        for (int dx = -1; dx <= 1; dx++) text_center(cx + dx, y + dy, s, scale, edge);
    text_center(cx, y, s, scale, c);
}

static void title(int cx, int y, const char *s, int scale) {
    outlined(cx, y, s, scale, pal[night > 0.35f ? HUD : SNOW]);
}

/* ---- scenery ---------------------------------------------------------- */

static void draw_sky(void) {
    static const uint8_t bayer[4][4] = {
        { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    const int bands = 10;
    uint16_t band[11];
    for (int i = 0; i <= bands; i++) {
        float f = (float)i / bands;
        band[i] = pack(sky_top[0] + (sky_low[0] - sky_top[0]) * f,
                       sky_top[1] + (sky_low[1] - sky_top[1]) * f,
                       sky_top[2] + (sky_low[2] - sky_top[2]) * f);
    }
    for (int y = 0; y < HORIZON; y++) {
        int level = y * bands * 16 / GROUND; /* band * 16 + dither amount */
        uint16_t pat[4];
        for (int x = 0; x < 4; x++)
            pat[x] = band[(level >> 4) + ((level & 15) > bayer[y & 3][x])];
        uint32_t a = pat[0] | (uint32_t)pat[1] << 16, b = pat[2] | (uint32_t)pat[3] << 16;
        pair *row = (pair *)(fb + y * STRIDE);
        for (int x = 0; x < VIEW_W / 2; x += 4) {
            row[x] = a; row[x + 1] = b; row[x + 2] = a; row[x + 3] = b;
        }
    }

    float veil = clamp01(wx.fog + wx.dark * 1.4f); /* hides sun, moon, stars */
    if (night > 0.3f && veil < .3f) {
        uint16_t bright = pack(255, 255, 240), dim = pack(120, 135, 190);
        for (int i = 0; i < 60; i++) {
            uint32_t h = hash(i, 90);
            int twinkle = ((g.anim >> 4) + h) % 23 == 0;
            if ((h >> 20 & 15) / 16.0f < night)
                px(h % VIEW_W, (h >> 8) % 72, (i % 3 || twinkle) ? dim : bright);
        }
    }

    /* The sun crosses by day (dawn .9 to sunset .46), the moon by night. */
    float day = g.time + (g.time >= 0.9f ? -0.9f : 0.1f);
    if (day < 0.56f) {
        float a = day / 0.56f;
        int x = (int)(a * (VIEW_W + 30)) - 15;
        int y = 88 - (int)(sinf(a * PI) * 66);
        float rim[3] = { 255, 226, 130 }, core[3] = { 255, 246, 190 };
        blend(rim, sky_low, veil);
        blend(core, sky_low, veil);
        if (wx.rays > .1f) {
            float len = (6 + sinf(g.anim * .05f) * 1.5f) * wx.rays;
            for (int i = 0; i < 12; i++) {
                float t = i * PI / 6 + g.anim * .004f, r = len * (i & 1 ? .6f : 1);
                line(x + cosf(t) * 12, y + sinf(t) * 12, x + cosf(t) * (12 + r),
                     y + sinf(t) * (12 + r), pack3(rim));
            }
        }
        disc(x, y, 9, pack3(rim));
        disc(x, y, 7, pack3(core));
    } else {
        float a = (day - 0.56f) / 0.44f;
        int x = (int)(a * (VIEW_W + 30)) - 15;
        int y = 84 - (int)(sinf(a * PI) * 62);
        float face[3] = { 232, 236, 250 }, pit[3] = { 190, 196, 220 };
        blend(face, sky_low, veil);
        blend(pit, sky_low, veil);
        uint16_t crater = pack3(pit);
        disc(x, y, 7, pack3(face));
        disc(x - 2, y - 2, 1, crater);
        disc(x + 3, y + 1, 1, crater);
        px(x - 1, y + 4, crater);
    }
}

static void draw_clouds(int cam) {
    int scroll = (cam >> 4) + (int)(g.anim >> 4);
    for (int c = (scroll >> 6) - 1; c <= (scroll + VIEW_W) >> 6; c++) {
        uint32_t h = hash(c, 7);
        if (h % 100 >= wx.clouds * 100) continue;
        int x = c * 64 - scroll + (h >> 4) % 24;
        int y = 14 + (h >> 10) % 34;
        int w = 18 + (h >> 16) % 16;
        rect(x, y, w, 3, pal[CLOUD]);
        rect(x + 3, y - 2, w - 8, 2, pal[CLOUD]);
        rect(x + 6, y - 4, w / 3, 2, pal[CLOUD]);
        rect(x + 4, y + 3, w - 10, 1, pal[CLOUD]);
    }
}

static void column(int x, int y0, int y1, uint16_t c) {
    if (y0 < 0) y0 = 0;
    for (uint16_t *p = fb + y0 * STRIDE + x; y0 < y1; y0++, p += STRIDE) *p = c;
}

/* The green hills of Busay, behind the city. */
static void draw_mountains(int scroll) {
    for (int x = 0; x < VIEW_W; x++) {
        int w = x + scroll;
        float h = noise(w, 6, 1) * 34 + noise(w, 4, 2) * 9 + noise(w, 2, 3) * 2;
        int top = 78 - (int)h;
        column(x, top, HORIZON, pal[MOUNT]);
        if (wx.white > .3f) /* only when it snows, which it never does here */
            column(x, top, top + 3 + (int)(hash(w >> 1, 4) % 3), pal[SNOW]);
    }
}

/* Uptown towers in the haze. */
static void draw_skyline(int scroll) {
    for (int c = (scroll >> 4) - 2; c <= (scroll + VIEW_W) >> 4; c++) {
        uint32_t h = hash(c, 11);
        int x = c * 16 - scroll, w = 12 + h % 12;
        int top = 76 - (h >> 4) % 14 - ((h >> 9) % 4 == 0) * 16;
        rect(x, top, w, HORIZON - top, pal[FAR]);
        if ((h >> 12) % 3 == 0) rect(x + w / 2, top - 5, 1, 5, pal[FAR]);
        for (int y = top + 3; y < HORIZON - 2; y += 4)
            for (int i = 2; i < w - 2; i += 3)
                if (hash(c * 64 + y * 8 + i, 13) % 3 == 0) px(x + i, y, pal[FAR_WIN]);
    }
    rect(0, HORIZON - 6, VIEW_W, GROUND - HORIZON + 6, pal[FAR]);
}

static int floor_div(int a, int b) { return a / b - (a % b < 0); }

static void roof_snow(int x, int y, int w) {
    if (wx.white > .3f) rect(x, y - 1, w, 2, pal[SNOW]);
}

static void draw_palm(int x, int base, int tall) {
    rect(x - 1, base - tall, 2, tall, shade[WOODEN]);
    for (int i = -9; i <= 9; i++) { /* drooping fronds */
        int a = i < 0 ? -i : i, y = base - tall;
        rect(x + i, y - 3 + a * a / 12, 1, 3, paint[LEAFY]);
        if (a < 7) rect(x + i, y - 5 - a / 2 + a * a / 8, 1, 2, shade[LEAFY]);
    }
    rect(x - 2, base - tall, 2, 2, paint[OCHRE]);
    rect(x + 1, base - tall + 1, 2, 2, paint[OCHRE]);
}

#define LOT 56      /* each building's stretch of the street */
#define SHOP_Y 98   /* where the buildings meet the far pavement */

static void draw_building(int x, int c) {
    static const char *const shops[16] = {
        "LECHON", "UKAY-UKAY", "PAWNSHOP", "BAKERY", "CINEMA", "SARI-SARI",
        "SHOES", "BOTICA", "TEXTILES", "SALON", "MANGOES", "HARDWARE",
        "BARBER", "CARENDERIA", "LOAD", "JEWELRY" };
    static const uint8_t walls[6] = { CREAM, PINK, MINT, PALE_BLUE, CONCRETE, OCHRE };
    static const uint8_t boards[5] = { RED, BLUE, GREEN, ORANGE, WHITE };
    uint32_t h = hash(c, 21);

    if (h % 9 == 0) { /* an empty lot: a wall, a palm and a view */
        draw_palm(x + 16 + (h >> 4) % 24, SHOP_Y, 30 + (h >> 8) % 10);
        rect(x, SHOP_Y - 12, LOT, 12, paint[CONCRETE]);
        rect(x, SHOP_Y - 12, LOT, 1, paint[WHITE]);
        for (int i = 6; i < LOT; i += 12) rect(x + i, SHOP_Y - 11, 1, 11, shade[CONCRETE]);
        roof_snow(x, SHOP_Y - 12, LOT);
        return;
    }

    /* Neighbours never share a colour or a trade. */
    int wall = walls[((c & 1) * 3 + (h >> 4) % 3)];
    int board = boards[(h >> 8) % 5];
    const char *name = shops[(c * 5 + floor_div(c, 16) * 3) & 15];
    int w = LOT - ((h >> 12) % 3 == 0 ? 5 : 0), floors = (h >> 14) % 7;
    floors = floors < 2 ? 1 : floors < 6 ? 2 : 3;
    int top = SHOP_Y - 34 - floors * 11;

    rect(x, top, w, SHOP_Y - top, paint[wall]);
    rect(x + w - 2, top, 2, SHOP_Y - top, shade[wall]);
    rect(x - 1, top, w + 1, 2, shade[wall]); /* parapet */
    roof_snow(x - 1, top, w + 1);
    if ((h >> 17) % 3 == 0) { /* water tank */
        rect(x + 8, top - 7, 9, 5, paint[STEEL]);
        rect(x + 8, top - 5, 9, 1, shade[STEEL]);
        rect(x + 9, top - 2, 1, 2, shade[STEEL]);
        rect(x + 15, top - 2, 1, 2, shade[STEEL]);
    }

    int style = (h >> 19) % 3;
    for (int f = 0; f < floors; f++) {
        int y = top + 4 + f * 11;
        if (style == 0) { /* one long band of louvres */
            rect(x + 4, y, w - 9, 6, glass_dark);
            for (int i = 0; i < 4; i++)
                if (hash(c * 32 + f * 4 + i, 22) % 3 == 0) rect(x + 5 + i * 11, y, 10, 6, glass_lit);
            for (int i = 15; i < w - 9; i += 11) rect(x + i, y, 1, 6, shade[wall]);
            rect(x + 4, y + 2, w - 9, 1, shade[wall]);
        } else for (int i = 0; i < 4; i++) {
            uint32_t k = hash(c * 32 + f * 4 + i, 22);
            int wx0 = x + 5 + i * 12;
            rect(wx0, y, 7, 6, k % 3 ? glass_dark : glass_lit);
            if (style == 1) { /* old capiz windows with an arch and a sill */
                rect(wx0 + 3, y, 1, 6, paint[wall]);
                px(wx0, y, paint[wall]); px(wx0 + 6, y, paint[wall]);
                rect(wx0 - 1, y + 6, 9, 1, paint[WHITE]);
            } else rect(wx0, y + 6, 7, 1, shade[wall]);
            if ((k >> 4) % 5 == 0) { /* air conditioner, dripping */
                rect(wx0 + 1, y + 3, 5, 3, paint[STEEL]);
                rect(wx0 + 1, y + 5, 5, 1, shade[STEEL]);
                rect(wx0 + 2, y + 7, 1, 4, shade[wall]);
            }
        }
    }

    /* Signboard, lit up at night. */
    int y = SHOP_Y - 34;
    rect(x + 1, y, w - 3, 9, sign[board]);
    rect(x + 1, y + 8, w - 3, 1, shade[board]);
    text_center(x + w / 2 - 1, y + 2, name, 1, board == WHITE ? sign[RED] : sign[WHITE]);

    /* Ground floor: an open shop on one side, a shutter on the other. */
    int flip = (h >> 22) & 1, half = w / 2 - 3;
    int open_x = x + 3 + (flip ? half : 0), shut_x = x + 3 + (flip ? 0 : half);
    y = SHOP_Y - 20;
    rect(open_x, y, half, 20, glass_shop);
    for (int r = 0; r < 2; r++) { /* goods on shelves */
        rect(open_x, y + 9 + r * 6, half, 1, shade[WOODEN]);
        for (int i = 1; i < half - 2; i += 4) {
            uint32_t k = hash(c * 64 + r * 16 + i, 23);
            rect(open_x + i, y + 7 - k % 2 + r * 6, 3, 2 + k % 2, paint[RED + (k >> 4) % 5]);
        }
    }
    rect(open_x, SHOP_Y - 4, half, 4, paint[WOODEN]);
    rect(shut_x, y, half, 20, paint[STEEL]);
    for (int i = 2; i < 20; i += 3) rect(shut_x, y + i, half, 1, shade[STEEL]);
    rect(shut_x + (flip ? 0 : half - 1), y, 1, 20, shade[wall]);

    /* Striped awning. */
    int cloth = boards[(h >> 24) % 4];
    for (int i = 0; i < w; i += 4) {
        uint16_t s = i & 4 ? paint[WHITE] : paint[cloth];
        int n = i + 4 > w ? w - i : 4;
        rect(x + i, SHOP_Y - 25, n, 5, s);
        rect(x + i + 1, SHOP_Y - 20, n > 2 ? 2 : 1, 1, s);
    }
    roof_snow(x, SHOP_Y - 25, w);

    if ((h >> 27) % 3 == 0) { /* a tall sign hanging over the pavement */
        static const char *const tall[3] = { "HOTEL", "VIDEOKE", "EAT" };
        const char *s = tall[(h >> 29) % 3];
        int n = (int)strlen(s), ty = top + 1;
        rect(x + w - 8, ty, 7, n * 6 + 3, sign[RED + (board == RED)]);
        for (int i = 0; i < n; i++) {
            char one[2] = { s[i], 0 };
            text_center(x + w - 4, ty + 2 + i * 6, one, 1, sign[WHITE]);
        }
    }
}

static void draw_buildings(int cam) {
    for (int c = floor_div(cam, LOT) - 1; c * LOT < cam + VIEW_W + 1; c++)
        draw_building(c * LOT - cam, c);
}

/* Shoppers on the far pavement, walking both ways. */
static void draw_people(int cam) {
    for (int way = 0; way < 2; way++) {
        int walked = (int)(g.anim >> 2) * (way ? 1 : -1), scroll = cam - walked;
        for (int c = floor_div(scroll, 44) - 1; c * 44 < scroll + VIEW_W; c++) {
            uint32_t h = hash(c, 40 + way);
            if (h % 5 < 2) continue;
            int x = c * 44 - scroll + (h >> 4) % 30, y = SHOP_Y + 1 + way;
            int step = (walked + (int)(h >> 9 & 7)) >> 2 & 1;
            uint16_t legs = (h >> 12) & 1 ? paint[BLUE] : shade[WOODEN];
            rect(x - step, y - 7, 2, 7, legs);
            rect(x + 1 + step, y - 7, 2, 7, legs);
            rect(x - 1, y - 14, 5, 7, paint[(h >> 14) % 11]);
            rect(x, y - 18, 3, 4, paint[SKIN]);
            rect(x, y - 19, 3, 2, shade[DARK_PAINT]);
            if ((h >> 20) % 4 == 0 && wx.rain + wx.rays > .2f) { /* payong */
                uint16_t u = paint[RED + (h >> 23) % 4];
                rect(x - 4, y - 22, 11, 2, u);
                rect(x - 2, y - 24, 7, 2, u);
            }
        }
    }
}

/* ---- traffic ---------------------------------------------------------- */

/* Draws a part of a vehicle that is `len` long, mirrored if it drives left. */
static struct { int x, y, len, left; } car;

static void part(int x, int y, int w, int h, uint16_t c) {
    rect(car.x + (car.left ? car.len - x - w : x), car.y - y, w, h, c);
}

static void wheel(int x) {
    part(x, 5, 5, 5, pal[TYRE]);
    part(x - 1, 4, 7, 3, pal[TYRE]);
    part(x + 1, 3, 3, 2, paint[STEEL]);
}

static void lamps(int y) {
    part(car.len - 1, y, 2, 2, glass_lamp);
    part(0, y, 1, 2, sign[RED]);
    if (night > .3f) /* a beam, see-through */
        for (int i = 0; i < 16; i++)
            for (int j = -i / 4; j <= i / 4; j++)
                if (!((i + j) & 1)) part(car.len + 1 + i, y - 1 + j, 1, 1, glass_lamp);
}

static void draw_jeepney(uint32_t h) {
    int body = RED + (h >> 6) % 4, trim = RED + ((h >> 6) % 4 + 1 + (h >> 9) % 3) % 4;
    part(0, 23, 38, 2, paint[trim]);              /* roof and its rack */
    part(3, 25, 30, 1, paint[STEEL]);
    for (int i = 3; i < 33; i += 5) part(i, 25, 1, 2, paint[STEEL]);
    part(0, 21, 37, 7, paint[DARK_PAINT]);        /* open side */
    for (int i = 0; i < 5; i++)
        if (h >> (12 + i) & 1) {                  /* passengers */
            part(4 + i * 5, 19, 3, 3, paint[SKIN]);
            part(4 + i * 5, 20, 3, 1, shade[DARK_PAINT]);
            part(3 + i * 5, 16, 5, 2, paint[(h >> (17 + i)) % 11]);
        }
    for (int i = 0; i < 34; i += 8) part(i, 21, 1, 7, paint[STEEL]);
    part(30, 21, 6, 6, glass_dark);               /* driver's window */
    part(0, 14, 38, 10, paint[STEEL]);            /* chrome body */
    part(0, 12, 38, 4, paint[body]);
    part(0, 9, 38, 1, paint[trim]);
    part(38, 13, 8, 9, paint[STEEL]);             /* long bonnet */
    part(38, 11, 8, 3, paint[body]);
    part(41, 15, 1, 2, paint[STEEL]);             /* horse on the bonnet */
    part(42, 16, 3, 1, paint[STEEL]);
    part(0, 4, 47, 1, shade[STEEL]);              /* bumper */
    wheel(5);
    wheel(37);
    /* Words are not mirrored. */
    int x = car.x + (car.left ? car.len - 30 : 8);
    text(x, car.y - 12 + 0, (h >> 24) & 1 ? "CEBU" : "COLON", 1, paint[WHITE]);
    lamps(10);
}

static void draw_taxi(uint32_t h) {
    int body = h >> 6 & 1 ? WHITE : OCHRE;
    part(8, 15, 16, 7, paint[body]);
    part(9, 14, 6, 5, glass_dark);
    part(16, 14, 7, 5, glass_dark);
    part(13, 17, 6, 2, glass_lamp);
    part(0, 9, 32, 6, paint[body]);
    part(0, 5, 32, 2, shade[body]);
    wheel(4);
    wheel(23);
    lamps(8);
}

static void draw_motorbike(uint32_t h) {
    uint16_t shirt = paint[RED + (h >> 6) % 4];
    wheel(0);
    wheel(12);
    part(2, 8, 12, 3, paint[RED + (h >> 9) % 4]);
    part(13, 11, 2, 6, paint[STEEL]);
    part(5, 15, 4, 7, shirt);          /* rider */
    part(8, 13, 5, 2, paint[SKIN]);
    part(7, 9, 4, 2, paint[BLUE]);
    part(5, 19, 4, 4, paint[DARK_PAINT]); /* helmet */
    part(8, 18, 2, 2, glass_dark);
    lamps(10);
}

static void draw_traffic(int cam, int lane) {
    const int gap = 150;
    /* The far lane drives left, the near one right, each at its own pace. */
    int driven = lane ? (int)(g.anim + (g.anim >> 2)) : -(int)(g.anim - (g.anim >> 3));
    int scroll = cam - driven;
    for (int c = floor_div(scroll, gap) - 1; c * gap < scroll + VIEW_W + 20; c++) {
        uint32_t h = hash(c, 50 + lane);
        int kind = h % 8;
        if (kind == 7) continue;
        car.left = !lane;
        car.len = kind < 4 ? 46 : kind < 6 ? 32 : 17;
        car.x = c * gap - scroll + (h >> 3) % 80;
        car.y = lane ? GROUND + 1 : GROUND - 6;
        rect(car.x + 1, car.y, car.len - 2, 1, pal[SHADOW]);
        if (kind < 4) draw_jeepney(h);
        else if (kind < 6) draw_taxi(h);
        else draw_motorbike(h);
    }
}

/* ---- the street ------------------------------------------------------- */

#define KERB (GROUND + 3)

static void draw_ground(int cam) {
    rect(0, SHOP_Y, VIEW_W, 3, pal[PAVE]);
    rect(0, SHOP_Y + 2, VIEW_W, 1, pal[PAVE_SEAM]);
    rect(0, SHOP_Y + 3, VIEW_W, KERB - SHOP_Y - 3, pal[ASPHALT]);
    rect(0, KERB, VIEW_W, VIEW_H - KERB, pal[PAVE]);

    for (int x = -(cam & 31); x < VIEW_W; x += 32) rect(x, GROUND - 4, 14, 1, pal[ROAD_LINE]);
    for (int x = -(cam & 15); x < VIEW_W; x += 16) { /* painted kerb */
        rect(x, KERB, 8, 2, paint[OCHRE]);
        rect(x + 8, KERB, 8, 2, pal[TYRE]);
    }
    /* Paving slabs, each row laid half a slab along. */
    for (int r = 0; r < 3; r++) {
        int y = KERB + 2 + r * 7, off = (cam + r * 8) & 15;
        rect(0, y + 6, VIEW_W, 1, pal[PAVE_SEAM]);
        for (int x = -off; x < VIEW_W; x += 16) rect(x, y, 1, 7, pal[PAVE_SEAM]);
        for (int c = (cam + r * 8) >> 4; c * 16 - r * 8 < cam + VIEW_W; c++) {
            uint32_t h = hash(c, 31 + r);
            int x = c * 16 - r * 8 - cam;
            if (h % 6 == 0) { /* cracked */
                rect(x + 4, y + 2, 4, 1, pal[PAVE_SEAM]);
                rect(x + 8, y + 3, 3, 1, pal[PAVE_SEAM]);
            } else if (h % 11 == 0) rect(x + 1, y, 15, 6, pal[PAVE_WORN]);
        }
    }
    for (int c = (cam >> 7) - 1; c <= (cam + VIEW_W) >> 7; c++) { /* manholes */
        uint32_t h = hash(c, 34);
        int x = c * 128 - cam + (h >> 4) % 90;
        rect(x, GROUND - 1, 9, 1, pal[SHADOW]);
        rect(x - 1, GROUND, 11, 1, pal[SHADOW]);
    }
}

/* Leaning poles, a tangle of cables, and fiesta banderitas. */
static void draw_wires(int cam) {
    const int span = 128, top = 40;
    for (int c = floor_div(cam, span) - 1; c * span < cam + VIEW_W; c++) {
        uint32_t h = hash(c, 35);
        int x0 = c * span - cam + 20;
        for (int i = 0; i < 6; i++) {
            int sag = 5 + (h >> (i * 3)) % 8, y = top + 2 + i * 2;
            for (int x = x0 < 0 ? -x0 : 0; x < span && x0 + x < VIEW_W; x++)
                px(x0 + x, y + x * (span - x) * sag / (span * span / 4), pal[WIRE]);
        }
        if (h >> 20 & 1)
            for (int i = 0; i < 16; i++) {
                int x = 4 + i * 8, y = top + 11 + x * (span - x) * 7 / (span * span / 4);
                uint16_t f = paint[RED + (i + (h >> 24)) % 5];
                rect(x0 + x - 4, y, 8, 1, pal[WIRE]);
                rect(x0 + x - 2, y + 1, 5, 2, f);
                rect(x0 + x - 1, y + 3, 3, 1, f);
                px(x0 + x, y + 4, f);
            }
        rect(x0 - 1, top - 4, 3, SHOP_Y + 2 - top + 4, pal[POLE]);
        rect(x0 + 1, top - 4, 1, SHOP_Y + 2 - top + 4, pal[SHADOW]);
        rect(x0 - 6, top, 13, 2, pal[POLE]);
        rect(x0 - 5, top + 5, 11, 1, pal[POLE]);
        rect(x0 + 2, top + 8, 5, 8, paint[STEEL]); /* transformer */
        rect(x0 + 6, top + 8, 1, 8, shade[STEEL]);
        for (int i = 0; i < 3; i++) /* coils of spare cable */
            rect(x0 - 4 + i, top + 12 + i * 3, 6, 2, pal[WIRE]);
        rect(x0 - 12, top + 20, 12, 1, pal[POLE]); /* street lamp */
        rect(x0 - 14, top + 21, 5, 2, glass_lamp);
    }
}

/* Stalls along the kerb. */
static void draw_stalls(int cam) {
    for (int c = floor_div(cam, 150) - 1; c * 150 < cam + VIEW_W + 20; c++) {
        uint32_t h = hash(c, 36);
        int world = c * 150 + 40 + (h >> 4) % 70, x = world - cam, y = KERB + 1;
        int near = world - floor_div(world + 20, SIGN_PX) * SIGN_PX;
        if (h % 4 == 0 || near < 100) continue; /* clear of signs and obelisk */
        int kind = (h >> 12) % 3, cloth = RED + (h >> 16) % 4;
        static const char *const names[3] = { "PUSO", "MANGO", "ISDA" };

        rect(x + 13, y - 31, 1, 22, paint[STEEL]); /* umbrella */
        for (int i = 0; i < 5; i++) {
            int half = 5 + i * 3;
            rect(x + 13 - half, y - 33 + i, half * 2 + 1, 1, paint[cloth]);
            rect(x + 13 - half / 3, y - 33 + i, half * 2 / 3 + 1, 1, paint[WHITE]);
        }
        roof_snow(x + 5, y - 33, 17);
        rect(x + 18, y - 23, 3, 4, paint[SKIN]); /* the vendor */
        rect(x + 17, y - 24, 5, 2, paint[OCHRE]);
        rect(x + 17, y - 19, 5, 8, paint[RED + (h >> 19) % 5]);

        rect(x, y - 11, 27, 9, paint[WOODEN]);
        rect(x, y - 11, 27, 1, shade[WOODEN]);
        rect(x + 2, y - 2, 2, 3, shade[WOODEN]);
        rect(x + 23, y - 2, 2, 3, shade[WOODEN]);
        rect(x + 2, y - 9, 23, 7, paint[WHITE]);
        text_center(x + 13, y - 8, names[kind], 1, paint[RED]);
        for (int i = 0; i < 5; i++) {
            if (kind == 0) { /* hanging rice in woven palm leaves */
                int px0 = x + 3 + i * 3, py = y - 24 + i % 2 * 2;
                rect(px0, y - 28, 1, py - y + 28, shade[LEAFY]);
                rect(px0 - 1, py + 1, 3, 2, paint[LEAFY]);
                px(px0, py, paint[LEAFY]); px(px0, py + 3, paint[OCHRE]);
            } else if (kind == 1) {
                rect(x + 1 + i * 3, y - 13, 3, 2, paint[i % 3 ? OCHRE : ORANGE]);
                rect(x + 2 + i * 3, y - 15, 3, 2, paint[OCHRE]);
            } else {
                rect(x + 1 + i * 3, y - 13 + i % 2, 3, 1, paint[STEEL]);
                px(x + 1 + i * 3, y - 12, paint[PALE_BLUE]);
            }
        }
    }
}

/* The Colon Obelisk, marking the oldest street in the country. It comes round
 * again every 400 m, as the street never ends. */
static void draw_obelisk(int cam) {
    const int every = 8 * SIGN_PX;
    int s = floor_div(cam + VIEW_W, every);
    int x = s * every + 66 - cam, y = KERB + 1;
    if (x > VIEW_W + 24) x -= every;
    if (x < -24) return;
    for (int i = 0; i < 52; i++) { /* tapering shaft */
        int half = 3 + i / 13;
        rect(x - half, y - 66 + i, half * 2 + 1, 1, paint[CREAM]);
        rect(x + half - 1, y - 66 + i, 2, 1, shade[CREAM]);
    }
    for (int i = 0; i < 4; i++) rect(x - i, y - 70 + i, i * 2 + 1, 1, paint[CREAM]);
    rect(x - 3, y - 50, 6, 9, paint[WOODEN]); /* bronze plaque */
    for (int i = 0; i < 3; i++) rect(x - 2, y - 48 + i * 2, 4, 1, paint[OCHRE]);
    rect(x - 19, y - 14, 39, 10, paint[CONCRETE]);
    rect(x - 19, y - 14, 39, 1, paint[WHITE]);
    rect(x - 22, y - 4, 45, 5, shade[CONCRETE]);
    rect(x - 22, y - 4, 45, 1, paint[CONCRETE]);
    text_center(x, y - 11, "COLON ST", 1, pal[TYRE]);
    roof_snow(x - 19, y - 14, 39);
}

static void draw_signs(int cam) {
    int first = floor_div(cam - 20, SIGN_PX);
    for (int s = first; s * SIGN_PX < cam + VIEW_W + 20; s++) {
        int x = s * SIGN_PX - cam;
        char label[16];
        if (s) snprintf(label, sizeof label, "%dM", s * (SIGN_PX / PX_PER_M));
        else strcpy(label, "GO");
        int w = text_width(label) + 6;
        rect(x - 1, KERB - 25, 2, 26, paint[STEEL]);
        rect(x - w / 2 - 1, KERB - 35, w + 2, 11, sign[WHITE]);
        rect(x - w / 2, KERB - 34, w, 9, sign[GREEN]);
        text_center(x, KERB - 32, label, 1, sign[WHITE]);
    }
}

/* ---- weather ---------------------------------------------------------- */

static void draw_overcast(int scroll) {
    if (wx.dark < .05f) return;
    for (int x = 0; x < VIEW_W; x++) {
        int w = x + scroll + (int)(g.anim >> 3);
        int h = (int)((8 + noise(w, 5, 61) * 16 + noise(w, 3, 62) * 5) * fminf(1, wx.dark * 1.4f));
        column(x, 0, h, storm_col);
        column(x, h, h + 2, storm_lit);
    }
}

static void draw_bolt(void) {
    if (!g.flash) return;
    uint16_t c = pack(255, 255, 225);
    int x = 20 + g.bolt_seed % 200, y = 18;
    for (int i = 0; y < 92; i++) {
        int nx = x + (int)(hash(i, g.bolt_seed) % 15) - 7, ny = y + 8;
        line(x, y, nx, ny, c);
        if (i == 3) line(nx, ny, nx + 9, ny + 11, c); /* fork */
        x = nx; y = ny;
    }
}

static void draw_tornado(void) {
    if (wx.funnel < .02f) return;
    const int top = 12, base = GROUND - 5;
    int bottom = top + (int)((base - top) * wx.funnel); /* reaches down */
    float cx = 176 + wave(g.anim * .006f) * 44;
    for (int y = top; y < bottom; y++) {
        float t = (float)(y - top) / (base - top), w = 1 - t;
        int half = 3 + (int)(w * w * 36);
        int c = (int)(cx + wave(g.anim * .05f + t * 4) * 7 * t - t * 14);
        int slope = 20 * 256 / half;
        for (int x = -half; x <= half; x++) {
            /* Slanted bands sliding sideways make it look like it spins. */
            int band = ((x * slope >> 8) + y * 3 - (int)g.anim * 2) & 31;
            px(c + x, y, x == -half || x == half || band < 9 ? storm_lit : storm_col);
        }
    }
    if (wx.funnel > .9f) {
        int c = (int)(cx + sinf(g.anim * .05f + 4) * 7 - 14);
        for (int i = 0; i < 6; i++) {
            int s = (int)(wave(g.anim * .11f + i * 1.3f) * 12);
            disc(c + s, base - 1 - i % 3, 2 + i % 2, i & 1 ? pal[SHADOW] : storm_lit);
        }
        for (int i = 0; i < 16; i++) { /* debris circling the foot */
            float a = g.anim * (.08f + i % 4 * .015f) + i * 2.1f;
            int r = 10 + i % 5 * 4;
            px(c + (int)(wave(a + PI / 2) * r), base - 4 - i * 2 + (int)(wave(a) * 3), pal[WIRE]);
        }
    }
}

static void draw_fog(int cam) {
    if (wx.fog < .05f) return;
    for (int b = 0; b < 2; b++) { /* banks drifting at different speeds */
        int y = 74 + b * 22, scroll = (cam >> (2 - b)) + (int)(g.anim >> (3 - b));
        for (int x = 0; x < VIEW_W; x++) {
            int h = (int)((noise(x + scroll, 5, 70 + b) * 20 - 6) * wx.fog);
            if (h <= 0) continue;
            if (!(x & 2)) h -= 3; /* frayed edge */
            int j = -h + ((x + y - h + 1) & 1); /* see-through: every other pixel */
            uint16_t *p = fb + (y + j) * STRIDE + x;
            for (; j < h; j += 2, p += 2 * STRIDE) *p = fog_col;
        }
    }
}

/* Snow, rain and blown dust, in front of everything. */
static void draw_falling(int cam) {
    int drift = (int)g.drift, flakes = (int)(wx.flakes * 120);
    float lit[3] = { 255, 255, 255 }, wet[3] = { 190, 210, 235 };
    blend(lit, sky_low, .1f + .25f * night);
    blend(wet, sky_low, .35f);
    uint16_t snow = pack3(lit), rain = pack3(wet);

    for (int i = 0; i < flakes; i++) {
        uint32_t h = hash(i, 80);
        int layer = 1 + i % 3; /* nearer flakes are faster */
        int sway = (int)(wave(g.anim * .03f + i) * 3);
        int x = ((int)(h & 255) + sway - (drift + cam) * layer / 2) & 255;
        int y = ((h >> 8 & 1023) + (unsigned)(g.fall * (1 + layer) / 2)) % (VIEW_H + 4);
        px(x, y, snow);
        if (layer == 3) { px(x + 1, y, snow); px(x, y + 1, snow); px(x + 1, y + 1, snow); }
        if (wx.wind > .6f) px(x + 1 + layer, y - 1, snow); /* streak */
    }
    int drops = (int)(wx.rain * (.4f + .6f * wx.rain) * 160); /* light 22, medium 64, heavy 160 */
    for (int i = 0; i < drops; i++) {
        uint32_t h = hash(i, 81);
        int y = ((h >> 8 & 1023) + g.anim * (6 + i % 3)) % (VIEW_H + 10) - 5;
        int x = ((int)(h & 255) - drift - cam - y / 3) & 255;
        for (int j = 0; j < 5; j++) px(x - j / 3, y + j, rain);
        if (i % 4 == 0) { /* splash on the road */
            uint32_t s = hash(i, g.anim >> 2);
            int sx = s % VIEW_W, sy = GROUND + 2 + (s >> 9) % 9;
            px(sx - 1, sy - 1, rain); px(sx + 1, sy - 1, rain); px(sx, sy, rain);
        }
    }
    int gusts = (int)(wx.funnel * 8);
    for (int i = 0; i < gusts; i++) {
        uint32_t h = hash(i, 82);
        int x = ((int)(h & 511) - drift * (2 + i % 2) - cam) & 511;
        rect(x - 20, 40 + (h >> 10) % 84, 6 + i % 9, 1, storm_lit);
    }
}

/* ---- walking ---------------------------------------------------------- */

/* Two-bone limb: finds the middle joint and draws both halves. */
static void limb(float x0, float y0, float x1, float y1, float len, int bend,
                 uint16_t c, uint16_t c2) {
    float dx = x1 - x0, dy = y1 - y0;
    float d = sqrtf(dx * dx + dy * dy);
    if (d < 0.01f) d = 0.01f;
    if (d > 2 * len) { /* out of reach */
        x1 = x0 + dx * 2 * len / d;
        y1 = y0 + dy * 2 * len / d;
        dx = x1 - x0; dy = y1 - y0; d = 2 * len;
    }
    float k = sqrtf(fmaxf(0, len * len - d * d / 4)) * bend;
    float mx = (x0 + x1) / 2 + dy / d * k, my = (y0 + y1) / 2 - dx / d * k;
    line(x0, y0, mx, my, c);
    line(mx, my, x1, y1, c2);
}

/* Legs only reach so far; beyond that he takes faster steps instead. */
static float stride_for(float speed) { return fminf(4.5f + speed * 3.0f, 9.5f); }

/* ---- characters ------------------------------------------------------- */

enum { STICKMAN, SURVIVOR, BOSS, CYBORG, ROCKER, SKATER, NCHARS };
enum { C_SKIN, C_HAIR, C_TOP, C_TRIM, C_SLEEVE, C_ARM, C_HAND, C_LEGS, C_SHOES, NCLOTHES };

static const struct { const char *name; uint32_t c[NCLOTHES]; } cast[NCHARS] = {
    /*               skin      hair      top       trim      sleeve    forearm   hand      legs      shoes */
    { "STICKMAN", { 0 } },
    { "SURVIVOR", { 0xF59374, 0x915C4A, 0x7A8760, 0x774837, 0x87946D, 0xF59374, 0xF59374, 0xDA9461, 0x774837 } },
    { "BOSS",     { 0xF59374, 0x2E1A1A, 0xFAFAFA, 0x00A078, 0xFAFAFA, 0xFAFAFA, 0xF59374, 0xF0F0F0, 0x3A3A42 } },
    { "CYBORG",   { 0xF59374, 0xE2472B, 0x34343C, 0xB7CDDB, 0x34343C, 0xF59374, 0xF59374, 0x1F6090, 0xF4F4F4 } },
    { "ROCKER",   { 0xF59374, 0x2E1A1A, 0x34343C, 0x3BBB98, 0xEA3032, 0xEA3032, 0xF59374, 0x3C3C46, 0xEA3032 } },
    { "SKATER",   { 0xF59374, 0x6A2418, 0xF2634A, 0xFFFFFF, 0xFAFAFA, 0xF59374, 0x34343C, 0x1F6090, 0x3BBB98 } },
};

typedef struct {
    float speed, phase, height, rise;
    int facing, breathe;
    int bright; /* in a menu: daylight, and a white stickman */
} Pose;

/* A colour under the light of the hour, but never too dark to follow. */
static uint16_t cloth(uint32_t rgb, float k, int bright) {
    float c[3];
    mix(rgb, rgb, 0, c);
    for (int i = 0; i < 3; i++) c[i] *= k * (bright ? 1 : .45f + .55f * hour_light[i]);
    return pack3(c);
}

/* Parts of a head, measured forwards from its centre. */
static struct { int x, y, f; } head;

static void face(int u, int v, int w, int h, uint16_t c) {
    rect(head.f > 0 ? head.x + u : head.x - u - w + 1, head.y + v, w, h, c);
}

static void draw_head(int who, const uint16_t *c, int bright) {
    const uint16_t dark = cloth(0x231010, 1, 1), metal = cloth(0x87A3BA, 1, bright);
    /* Half of the cyborg is a machine: the side seen when walking left. */
    const int machine = who == CYBORG && head.f < 0;
    const uint16_t hair = machine ? metal : c[C_HAIR];

    if (who == ROCKER || (who == CYBORG && !machine)) face(-6, -2, 4, 9, hair);
    disc(head.x, head.y, 4, machine ? metal : c[C_SKIN]);
    face(5, 1, 1, 1, machine ? metal : c[C_SKIN]); /* nose */
    face(-3, -5, 7, 1, hair);
    face(-4, -4, 9, 2, hair);
    face(-5, -3, 4, 5, hair);
    face(3, -2, 2, 1, hair); /* fringe */
    if (!machine) face(-1, 0, 1, 2, cloth(0xD97A5C, 1, bright)); /* ear */
    face(3, 0, 1, 2, dark); /* eye */
    switch (who) {
    case SURVIVOR: /* full beard */
        face(-1, 2, 5, 2, hair);
        face(0, 4, 4, 1, hair);
        break;
    case BOSS: face(2, 2, 4, 1, hair); break; /* moustache */
    case ROCKER: face(1, -4, 3, 2, c[C_TRIM]); break; /* dyed lock */
    case SKATER: face(3, 4, 1, 1, hair); break;
    case CYBORG:
        if (machine) {
            face(2, -1, 3, 4, cloth(0x56799A, 1, bright));
            face(3, 0, 1, 2, cloth(0xFFFFFF, 1, 1)); /* lit eye */
            face(-3, 0, 3, 1, cloth(0x56799A, 1, bright)); /* bolt */
            face(1, -5, 4, 3, c[C_HAIR]);
        } else {
            face(4, -3, 1, 6, metal);
            face(3, 2, 1, 1, cloth(0xF04858, 1, bright));
        }
    }
}

static void draw_torso(int who, float x, float hip_y, float neck_x, float neck_y,
                       int f, const uint16_t *c, int bright) {
    int top = (int)floorf(neck_y), rows = (int)floorf(hip_y + 1.5f) - top;
    const uint16_t back = cloth(cast[who].c[C_TOP], .76f, bright);
    const int machine = who == CYBORG && f < 0;
    for (int i = 0; i < rows; i++) {
        int cx = (int)floorf(neck_x + (x - neck_x) * i / rows + .5f) - 2, y = top + i;
        rect(cx, y, 6, 1, machine ? c[C_TRIM] : c[C_TOP]);
        px(f > 0 ? cx : cx + 5, y, machine ? cloth(0x87A3BA, 1, bright) : back);
        int front = f > 0 ? cx + 5 : cx, mid = f > 0 ? cx + 3 : cx + 2;
        switch (who) {
        case SURVIVOR: /* strap across the chest, and a belt */
            px(f > 0 ? cx + 5 - i * 5 / rows : cx + i * 5 / rows, y, c[C_TRIM]);
            px(f > 0 ? cx + 4 - i * 5 / rows : cx + 1 + i * 5 / rows, y, c[C_TRIM]);
            if (i == rows - 1) rect(cx, y, 6, 1, c[C_TRIM]);
            break;
        case BOSS: /* green lapels, black belt */
            if (i < 5) px(front, y, c[C_TRIM]);
            if (i < 3) px(mid + f, y, c[C_TRIM]);
            if (i == rows - 1) rect(cx, y, 6, 1, c[C_SHOES]);
            break;
        case CYBORG: px(front, y, machine ? c[C_TOP] : c[C_TRIM]); break;
        case ROCKER: /* a little heart */
            if (i == 3) { px(mid - 1, y, c[C_TRIM]); px(mid + 1, y, c[C_TRIM]); }
            if (i == 4) rect(mid - 1, y, 3, 1, c[C_TRIM]);
            if (i == 5) px(mid, y, c[C_TRIM]);
            if (i == rows - 1) rect(cx, y, 6, 1, cloth(0x999999, 1, bright));
            break;
        case SKATER: /* a little skull */
            if (i == 3 || i == 4) rect(mid - 1, y, 3, 1, c[C_TRIM]);
            if (i == 5) px(mid, y, c[C_TRIM]);
            break;
        }
    }
}

static void draw_walker(int who, int x, int floor_y, const Pose *p) {
    float v = fabsf(p->speed);
    float move = v > WALK_SPEED ? 1 : v / WALK_SPEED;              /* 0..1 */
    float run = clamp01((v - WALK_SPEED) / (RUN_SPEED - WALK_SPEED));
    int air = p->height > 0;
    float stride = stride_for(v) * move, lift = (3 + 3 * run) * move;
    int f = p->facing;
    uint16_t ink = p->bright ? pack(232, 236, 255) : pal[INK];
    uint16_t c[NCLOTHES], far[NCLOTHES];
    for (int i = 0; who && i < NCLOTHES; i++) {
        c[i] = cloth(cast[who].c[i], 1, p->bright);
        far[i] = cloth(cast[who].c[i], .72f, p->bright);
    }
    if (who == CYBORG) { /* one metal arm */
        uint16_t *m = f > 0 ? far : c;
        m[C_SLEEVE] = m[C_ARM] = m[C_HAND] = cloth(0x87A3BA, f > 0 ? .8f : 1, p->bright);
    }

    if (!p->bright) {
        int dark = 7 - (int)(p->height / 14); /* shadow shrinks as he rises */
        rect(x - dark, floor_y + 1, dark * 2 + 1, 1, pal[SHADOW]);
        rect(x - dark + 2, floor_y + 2, dark * 2 - 3, 1, pal[SHADOW]);
    }
    floor_y -= (int)(p->height + 0.5f);

    float bob = fabsf(sinf(p->phase * 2 * PI)) * (1 + run) * move;
    if (move < 0.05f) bob = p->breathe ? 0.6f : 0;
    if (air) bob = 0;
    float hip_y = floor_y - 12 + run - bob;
    float neck_x = x + f * (run * 3 + move), neck_y = hip_y - 10;

    float foot_x[2], foot_y[2], hand_x[2], hand_y[2];
    for (int i = 0; i < 2; i++) {
        /* Planted feet slide back at exactly ground speed, then swing over. */
        float t = p->phase + i * 0.5f, off, up = 0;
        t -= floorf(t);
        if (t < 0.5f) off = stride * (1 - 4 * t);
        else {
            float s = (t - 0.5f) * 2;
            off = stride * (2 * s - 1);
            up = sinf(s * PI) * lift;
        }
        if (air) { /* legs split, knees up on the way up */
            off = i ? -5 : 6;
            up = (i ? 1 : 4) + (p->rise > 0 ? 2 : 0);
        } else if (move < 1) off += (i ? -2 : 2) * (1 - move); /* stand feet apart */
        foot_x[i] = x + f * off;
        foot_y[i] = floor_y - up;

        /* Each arm swings against its leg, or is thrown up and out. */
        float swing = -off * 1.05f;
        hand_x[i] = air ? neck_x + (i ? -7 : 7) : neck_x + f * (swing + run * 2);
        hand_y[i] = air ? neck_y - (p->rise > 0 ? 3 : 0)
                        : neck_y + 11 - run * 4 - fabsf(swing) * 0.2f;
    }

    int hx = (int)floorf(neck_x + 0.5f) + (f > 0 ? 1 : 0);
    int hy = (int)floorf(neck_y + 0.5f) - 4;

    if (who == STICKMAN) {
        for (int i = 0; i < 2; i++) {
            limb(x, hip_y, foot_x[i], foot_y[i], 7, f, ink, ink);
            px((int)floorf(foot_x[i] + 0.5f) + (f > 0 ? 2 : -1),
               (int)floorf(foot_y[i] + 0.5f), ink); /* toe */
            limb(neck_x, neck_y + 2, hand_x[i], hand_y[i], 5,
                 air ? (i ? 1 : -1) : -f, ink, ink);
        }
        line(x, hip_y, neck_x, neck_y, ink);
        disc(hx, hy, 4, ink);
        px(hx + f * 2, hy - 1, p->bright ? pack(20, 22, 40)
           : night > 0.35f ? pal[SKY_TOP] : pal[SNOW]); /* eye */
        return;
    }

    /* Everyone else is dressed: far limbs first, near arm last. */
    for (int i = 1; i >= 0; i--) {
        const uint16_t *k = i ? far : c;
        if (i) {
            limb(neck_x, neck_y + 2, hand_x[i], hand_y[i], 5, air ? 1 : -f, k[C_SLEEVE], k[C_ARM]);
            rect((int)floorf(hand_x[i] + .5f), (int)floorf(hand_y[i] + .5f), 2, 2, k[C_HAND]);
        }
        limb(x - 1, hip_y, foot_x[i] - 1, foot_y[i] - 1, 7, f, k[C_LEGS], k[C_LEGS]);
        limb(x, hip_y, foot_x[i], foot_y[i] - 1, 7, f, k[C_LEGS], k[C_LEGS]);
        int sx = (int)floorf(foot_x[i] + .5f) - 1, sy = (int)floorf(foot_y[i] + .5f);
        rect(f > 0 ? sx : sx - 1, sy - 1, 4, 2, k[C_SHOES]);
        px(f > 0 ? sx + 4 : sx - 2, sy, who >= ROCKER ? cloth(0xF4F4F4, 1, p->bright) : k[C_SHOES]);
    }
    draw_torso(who, x, hip_y, neck_x, neck_y, f, c, p->bright);
    head.x = hx; head.y = hy; head.f = f;
    draw_head(who, c, p->bright);
    limb(neck_x, neck_y + 2, hand_x[0], hand_y[0], 5, air ? -1 : -f,
         who == BOSS || who == CYBORG || who == ROCKER ? cloth(cast[who].c[C_SLEEVE], .88f, p->bright)
         : c[C_SLEEVE], c[C_ARM]);
    if (who == CYBORG && f < 0)
        limb(neck_x, neck_y + 2, hand_x[0], hand_y[0], 5, air ? -1 : -f, c[C_SLEEVE], c[C_ARM]);
    rect((int)floorf(hand_x[0] + .5f), (int)floorf(hand_y[0] + .5f), 2, 2, c[C_HAND]);
}

static void draw_player(int x) {
    const Pose p = { g.speed, g.phase, g.height, g.rise, g.facing, (g.frame / 40) & 1, 0 };
    draw_walker(ui.who, x, GROUND + 12, &p);
}

/* ---- mod menu --------------------------------------------------------- */

enum { M_SPEED, M_JUMP, M_CYCLE, M_TIME, M_WEATHER, M_FPS, M_RESET, M_CLOSE, NROWS };

static const struct { const char *name; float time; } times[4] = {
    { "DAY", .10f }, { "AFTERNOON", .36f }, { "NIGHT", .54f }, { "MIDNIGHT", .68f } };

static int time_index(void) { /* the last of times[] that has come round */
    int i = 3;
    if (g.time >= .88f) return 0; /* sunrise */
    while (i > 0 && g.time < times[i].time - .06f) i--;
    return i;
}

static void mod_reset(void) {
    mod.speed = mod.jump = 1;
    mod.freeze = 0;
    mod.weather = CLEAR;
}

static int wrap(int v, int n) { return (v + n) % n; }

static void mod_change(int step) {
    switch (mod.row) {
    case M_SPEED: mod.speed = wrap(mod.speed - 1 + step, 5) + 1; break;
    case M_JUMP: mod.jump = wrap(mod.jump - 1 + step, 5) + 1; break;
    case M_CYCLE: mod.freeze = !mod.freeze; break;
    case M_TIME: g.time = times[wrap(time_index() + step, 4)].time; break;
    case M_WEATHER: mod.weather = wrap(mod.weather + step, NWEATHER); break;
    case M_FPS: 
        mod.show_fps = wrap(mod.show_fps + step, FPS_MODES);
        perf.stutters = 0; /* count afresh */
        break;
    default: return;
    }
    audio.blips++;
}

/* Moves *row on up/down and returns -1 or 1 on left/right. Both repeat while
 * held, after a short delay. */
static int navigate(const Input *in, int *row, int rows) {
    int held = in->vert ? in->vert : in->dir * 2;
    int fire = held && (held != ui.held || (++ui.repeat > 20 && ui.repeat % 7 == 0));
    if (held != ui.held) ui.repeat = 0;
    ui.held = held;
    if (!fire) return 0;
    if (!in->vert) return in->dir;
    if (rows > 1) audio.blips++;
    *row = wrap(*row + in->vert, rows);
    return 0;
}

static void menu_update(const Input *in) {
    int step = navigate(in, &mod.row, NROWS);
    if (step) mod_change(step);

    if (in->cross) {
        if (mod.row == M_CLOSE) mod.open = 0;
        else if (mod.row == M_RESET) { mod_reset(); audio.blips++; }
        else mod_change(1);
    }
    if (in->circle || in->start) mod.open = 0;
}

static const char *const fps_names[FPS_MODES] = { "OFF", "NUMBER", "GRAPH" };

#define BACK pack(20, 22, 40)
#define EDGE pack(232, 236, 255)
#define DIM pack(150, 158, 190)
#define GOLD pack(255, 214, 90)

static void panel(int x, int y, int w, int h, const char *name) {
    rect(x, y, w, h, EDGE);
    rect(x + 1, y + 1, w - 2, h - 2, BACK);
    rect(x + 1, y + 1, w - 2, 11, EDGE);
    text_center(x + w / 2, y + 4, name, 1, BACK);
}

#ifdef WEB
/* Parts of the screen that can be clicked, noted down as they are drawn. */
enum { PRESS_CROSS = 1, PRESS_CIRCLE = 2, PRESS_MIC = 16, PRESS_KICK = 32, /* and 64, 128, 256: one for each seat */
       PRESS_PAL = 512 /* and 1024, 2048, 4096 */ };

static struct { int x, y, w, h, *var, val, hover, press, dir; } zones[48];
static int nzones;

/* A click sets *var to val, if there is one, and then acts like a button or an
 * arrow. With hover set, pointing at it is enough to set *var. */
static void zone(int x, int y, int w, int h, int *var, int val, int hover, int press, int dir) {
    if (nzones == (int)(sizeof zones / sizeof *zones)) return;
    zones[nzones].x = x; zones[nzones].y = y; zones[nzones].w = w; zones[nzones].h = h;
    zones[nzones].var = var; zones[nzones].val = val; zones[nzones].hover = hover;
    zones[nzones].press = press; zones[nzones++].dir = dir;
}

static void row_zone(int x, int y, int w, int h, int *var, int val) {
    zone(x, y, w, h, var, val, 1, PRESS_CROSS, 0);
}

static int web_touch; /* playing with fingers: no talk of keys */

static const char *label_for(const char *s) { /* "ENTER: SELECT", or just "SELECT" */
    const char *colon = web_touch && s ? strchr(s, ':') : NULL;
    return colon ? colon + 2 : s;
}

static void button(int x, int y, int w, const char *label, int press) {
    rect(x, y, w, 11, EDGE);
    rect(x + 1, y + 1, w - 2, 9, pack(58, 64, 110));
    text_center(x + w / 2, y + 3, label, 1, EDGE);
    zone(x, y, w, 11, 0, 0, 0, press, 0);
}

static void arrow(int x, int y, int dir) {
    rect(x, y, 13, 13, GOLD);
    rect(x + 1, y + 1, 11, 11, pack(58, 64, 110));
    text(x + 5, y + 4, dir < 0 ? "<" : ">", 1, GOLD);
    zone(x, y, 13, 13, 0, 0, 0, 0, dir);
}
#endif

/* The bottom line of a page: a reminder on the PSP, real buttons in a browser. */
static void footer(int cx, int y, const char *psp, const char *cross, const char *circle) {
#ifdef WEB
    (void)psp;
    cross = label_for(cross);
    circle = label_for(circle);
    int a = cross ? text_width(cross) + 12 : 0, b = circle ? text_width(circle) + 12 : 0;
    int x = cx - (a + b + (a && b ? 8 : 0)) / 2;
    if (a) button(x, y - 4, a, cross, PRESS_CROSS);
    if (b) button(x + (a ? a + 8 : 0), y - 4, b, circle, PRESS_CIRCLE);
#else
    (void)cross; (void)circle;
    text_center(cx, y, psp, 1, DIM);
#endif
}

/* A name on the left and, if it has one, its value between arrows. */
static void menu_row(int x, int y, int w, const char *name, const char *val, int on) {
    if (on) rect(x + 2, y - 2, w - 4, 9, pack(58, 64, 110));
    text(x + 5, y, name, 1, on ? GOLD : DIM);
    if (!*val) return;
    text_center(x + w - 34, y, val, 1, on ? EDGE : DIM);
    if (on) {
        text(x + w - 64, y, "<", 1, GOLD);
        text(x + w - 7, y, ">", 1, GOLD);
    }
}

#ifdef WEB
#define K_SELECT label_for("ENTER: SELECT")
#define K_CHANGE (web_touch ? "TAP TO CHANGE" : "A-D OR CLICK: CHANGE")
#else
#define K_SELECT "X: SELECT"
#define K_CHANGE "LEFT-RIGHT: CHANGE"
#endif

static void draw_menu(void) {
    static const char *const names[NROWS] = {
        "SPEED", "JUMP", "DAY CYCLE", "TIME", "WEATHER", "SHOW FPS",
        "RESET ALL", "CLOSE" };
    static const char *const sky[NWEATHER] = {
        "CLEAR", "SUNNY", "FOGGY", "SNOW", "SNOWSTORM",
        "LIGHT RAIN", "MEDIUM RAIN", "HEAVY RAIN", "STORM", "TORNADO" };
    const int x = 4, y = 20, w = 114, h = 101;

    panel(x, y, w, h, "MOD MENU");
    for (int i = 0; i < NROWS; i++) {
        char val[16] = "";
        int ry = y + 16 + i * 9 + (i >= M_RESET ? 2 : 0), on = i == mod.row;
        switch (i) {
        case M_SPEED: snprintf(val, sizeof val, "%dX", mod.speed); break;
        case M_JUMP: snprintf(val, sizeof val, "%dX", mod.jump); break;
        case M_CYCLE: strcpy(val, mod.freeze ? "FROZEN" : "MOVING"); break;
        case M_TIME: strcpy(val, times[time_index()].name); break;
        case M_WEATHER: strcpy(val, sky[mod.weather]); break;
        case M_FPS: strcpy(val, fps_names[mod.show_fps]); break;
        }
        menu_row(x, ry, w, names[i], val, on);
#ifdef WEB
        row_zone(x, ry - 2, w, 9, &mod.row, i);
        if (*val) {
            zone(x + w - 68, ry - 2, 14, 9, &mod.row, i, 1, 0, -1);
            zone(x + w - 54, ry - 2, 54, 9, &mod.row, i, 1, 0, 1);
        }
#endif
    }
    text_center(x + w / 2, y + h - 7, mod.row >= M_RESET ? K_SELECT : K_CHANGE, 1, DIM);
}

/* ---- main menu -------------------------------------------------------- */

enum { O_CHEATS, O_RATE, O_SHOW, O_CONTROLS, O_BACK, NOPTIONS };
#ifdef WEB
#define O_FIRST O_RATE /* mods are for playing alone, on the PSP */
#else
#define O_FIRST O_CHEATS
#endif

static const struct { const char *name, *changes[7]; } versions[] = {
#ifdef WEB
    { "VERSION 3.5.0", {
        "MY FRIENDS SHOWS WHO IS IN A LOBBY,",
        "PLAYING, OR IN A FULL GAME" } },
    { "VERSION 3.4.1", {
        "MICROPHONE ICON WHILE PLAYING",
        "PING EVERY 2 SECONDS" } },
    { "VERSION 3.4.0", {
        "PING IS BETWEEN YOU AND THE SERVER",
        "LATENCY IS BETWEEN YOU AND THE HOST" } },
    { "VERSION 3.3.1", { "A REAL PING WHEN YOU ARE ALONE TOO" } },
    { "VERSION 3.3.0", {
        "CLICK YOUR PING FOR FPS, PING AND",
        "LATENCY WITH GRAPHS" } },
    { "VERSION 3.2.0", { "YOUR PING IN THE TOP RIGHT CORNER" } },
    { "VERSION 3.1.2", {
        "SIMPLER MAIN MENU: CHOOSE YOUR",
        "CHARACTER IN MULTIPLAYER" } },
    { "VERSION 3.1.1", { "NO MORE FOOTSTEP SOUNDS" } },
    { "VERSION 3.1.0", { "NEW CALM LO-FI MUSIC" } },
    { "VERSION 3.0.0", {
        "OPEN FREEROAM: MEET UP TO 50 PEOPLE",
        "ADD FRIENDS IN THE LOBBY, SEE WHO IS",
        "ONLINE AND JOIN THEM",
        "EVERY GAME IS IN MULTIPLAYER NOW",
        "GAMES GO ON WHEN THE HOST LEAVES" } },
    { "VERSION 2.9.0", {
        "BUTTON TO UPDATE TO A NEWER VERSION",
        "THE HOST CAN REMOVE A PLAYER" } },
    { "VERSION 2.8.0", { 
        "SEE WHO LEFT A GAME WITH FRIENDS",
        "REMINDER TO TURN ON THE MICROPHONE" } },
    { "VERSION 2.7.0", {
        "TURN THE MICROPHONE ON AND OFF, IN",
        "THE LOBBY AND WHILE PLAYING",
        "CHOOSE A CHARACTER BEFORE HOSTING",
        "OR JOINING A GAME" } },
    { "VERSION 2.6.1", { "THE HOST HAS A PING IN THE LOBBY TOO" } },
    { "VERSION 2.6.0", {
        "PLAYER NAMES AND VOICE CHAT",
        "PING AND SIGNAL BARS IN THE LOBBY",
        "NO MODS IN MULTIPLAYER" } },
    { "VERSION 2.5.0", {
        "PHONE CONTROLS FOR TWO THUMBS",
        "BIGGER GAME WITH THE PHONE SIDEWAYS",
        "RUN WITH ONE BUTTON" } },
    { "VERSION 2.4.0", {
        "W-A-S-D, ENTER AND ESC CONTROLS",
        "CLICK ANY MENU WITH THE MOUSE",
        "PAUSE MENU: RESUME, SAVE, MAIN MENU",
        "WALKS START STANDING STILL" } },
    { "VERSION 2.3.0", {
        "MULTIPLAYER: 2 TO 4 PLAYERS IN A",
        "PRIVATE GAME WITH A 3 DIGIT CODE" } },
#endif
    { "VERSION 2.2.0", {
        "SAVED WALK IN THE SAVED DATA UTILITY",
        "WITH ITS DISTANCE AND CHARACTER" } },
    { "VERSION 2.1.2", { "COLON STREET ON THE PSP MENU PICTURE" } },
    { "VERSION 2.1.1", { "WALKING IS FORWARD ONLY" } },
    { "VERSION 2.1.0", {
        "SAVE YOUR WALK FROM THE PAUSE SCREEN",
        "CONTINUE IT FROM THE MAIN MENU",
        "CHARACTER AND OPTIONS ARE REMEMBERED",
        "SO IS MUSIC ON OR OFF",
        "LIGHT, MEDIUM AND HEAVY RAIN" } },
    { "VERSION 2.0.0", {
        "NEW MAP: COLON STREET, CEBU CITY",
        "SHOPS, POWER LINES AND BANDERITAS",
        "JEEPNEYS, TAXIS AND MOTORBIKES",
        "FOOD STALLS AND THE COLON OBELISK",
        "5 NEW CHARACTERS IN THE MAIN MENU",
        "SIGNS AND WINDOWS LIGHT UP AT NIGHT" } },
    { "VERSION 1.3.2", {
        "NEW REBORN GAMING ICON",
        "GAME TITLE ON THE PSP MENU PICTURE" } },
    { "VERSION 1.3.1", {
        "MAIN MENU WITH PLAY, OPTIONS AND ABOUT",
        "OPTIONS: CHEATS, 30 OR 60 FPS, CONTROLS",
        "PAUSE SCREEN CAN GO TO THE MAIN MENU",
        "FASTER DRAWING FOR A STEADY 60 FPS",
        "LIGHTER SNOW, RAIN, FOG AND TORNADO" } },
    { "VERSION 1.3.0", {
        "LIVE FRAME TIME GRAPH",
        "STUTTERS ARE MARKED IN RED AND COUNTED" } },
    { "VERSION 1.2.0", { "FPS COUNTER IN THE MOD MENU" } },
    { "VERSION 1.1.0", {
        "JUMP BUTTON",
        "MOD MENU: SPEED, JUMP, TIME, WEATHER",
        "SNOW, STORM, FOG, TORNADO AND MORE",
        "JUMP, WIND, RAIN AND THUNDER SOUNDS",
        "DARKER MIDNIGHT" } },
    { "VERSION 1.0.0", {
        "FIRST PUBLIC RELEASE",
        "ENDLESS ROAD WITH WALK, RUN, AUTO-WALK",
        "DAY AND NIGHT CYCLE",
        "MUSIC, FOOTSTEPS, BIRDS AND CRICKETS" } },
};
#define NVERSIONS ((int)(sizeof versions / sizeof *versions))

static void new_walk(void) {
    memset(&g, 0, sizeof g);
    g.facing = 1;
    g.autowalk = 1;
    g.time = START_TIME;
    g.next_bolt = 120;
}

static uint32_t save_sum(const Save *s) {
    const uint8_t *p = (const uint8_t *)s;
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < offsetof(Save, sum); i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static int save_ok(const Save *s) {
    return s->magic == SAVE_MAGIC && s->sum == save_sum(s)
        && between(s->set.who, 0, NCHARS - 1) && between(s->set.cheats, 0, 1)
        && (s->set.fps == 30 || s->set.fps == 60)
        && between(s->set.show_fps, 0, FPS_MODES - 1) && between(s->set.music, 0, 1)
        && between(s->has_walk, 0, 1)
        && (!s->has_walk || (between(s->speed, 1, 5) && between(s->jump, 1, 5)
            && between(s->freeze, 0, 1) && between(s->weather, 0, NWEATHER - 1)
            && (s->facing == 1 || s->facing == -1) && between(s->autowalk, 0, 1)
            && s->time >= 0 && s->time < 1));
}

static void store_settings(Save *s) {
    s->set.who = ui.who;
    s->set.cheats = ui.cheats;
    s->set.fps = ui.fps;
    s->set.show_fps = mod.show_fps;
    s->set.music = audio.music != 0;
}

static void continue_walk(void) {
    new_walk();
    g.pos = saved.pos;
    g.time = saved.time;
    g.autowalk = saved.autowalk;
    if (!ui.cheats) return;
    mod.speed = saved.speed;
    mod.jump = saved.jump;
    mod.freeze = saved.freeze;
    mod.weather = saved.weather;
}

static void go_to(int screen, int row) {
    ui.screen = screen;
    ui.row = row;
    audio.blips++;
}

static void option_change(int step) {
    switch (ui.row) {
    case O_CHEATS:
        ui.cheats = !ui.cheats;
        if (!ui.cheats) mod_reset(); /* drop any that are active */
        break;
    case O_RATE:
        ui.fps = 90 - ui.fps;
        /* Old frames would be judged by the new rate. */
        memset(&perf, 0, sizeof perf);
        break;
    case O_SHOW:
        mod.show_fps = wrap(mod.show_fps + step, FPS_MODES);
        perf.stutters = 0;
        break;
    default: return;
    }
    audio.blips++;
}

/* Main menu rows. Continue is only there once a walk has been saved. */
enum { R_CONTINUE, R_NEW,
#ifdef WEB
       R_FRIENDS, /* which asks for a character itself */
#else
       R_CHARACTER,
#endif
       R_OPTIONS, R_ABOUT, NMAIN };

#ifdef WEB
static int first_row(void) { return R_FRIENDS; } /* every walk is a game with friends, or can be */
#else
static int first_row(void) { return saved.has_walk ? R_CONTINUE : R_NEW; }
#endif

#ifdef WEB
static void net_leave(int screen, int row) {
    if (net.state) net.request = WEB_LEAVE;
    if (net_on()) {
        mod_reset();
        new_walk();
    }
    net.state = NET_OFF;
    mod.open = 0;
    go_to(screen, row);
}

static void net_start(void) {
    mod_reset();
    new_walk();
    g.autowalk = 0;
    g.pos = net.me * 20 * 256; /* side by side */
    net.last_pos = net.me * 20;
    net.state = NET_PLAYING;
    for (int i = 0; i < HISTORY; i++) net.log[i] = -1;
    go_to(PLAYING, 0);
}

static void net_join(void) {
    net.code = net.digit[0] * 100 + net.digit[1] * 10 + net.digit[2];
    net.state = NET_CONNECTING;
    net.hosting = 0;
    net.open = 0;
    net.request = WEB_JOIN;
    go_to(LOBBY, 0);
}

enum { F_HOST, F_JOIN, F_OPEN, F_LIST, F_BACK, NFRIENDS };

static void net_join_open(void) {
    net.state = NET_CONNECTING;
    net.hosting = 0;
    net.open = 1;
    net.request = WEB_OPEN;
    go_to(LOBBY, 0);
}

/* Where leaving a game leads: to the row that started it. */
static int left_row(void) { return net.open ? F_OPEN : net.hosting ? F_HOST : F_JOIN; }

static void net_ui(const Input *in) {
    int step;
    switch (ui.screen) {
    case FRIENDS:
        navigate(in, &ui.row, NFRIENDS);
        if (in->circle || (in->cross && ui.row == F_BACK)) go_to(PICK, 0);
        else if (in->cross && ui.row == F_HOST) {
            net.state = NET_CONNECTING;
            net.hosting = 1;
            net.open = 0;
            net.request = WEB_HOST;
            go_to(LOBBY, 0);
        } else if (in->cross && ui.row == F_OPEN) net_join_open();
        else if (in->cross && ui.row == F_LIST) go_to(PALS, 0);
        else if (in->cross) {
            memset(net.digit, 0, sizeof net.digit);
            net.at = 0;
            go_to(JOIN, 0);
        }
        break;
    case JOIN: {
        int row = 9 - net.digit[net.at]; /* up makes the digit go up */
        step = navigate(in, &row, 10);
        net.digit[net.at] = 9 - row;
        if (step) net.at = wrap(net.at + step, 3);
        if (in->circle) go_to(FRIENDS, 1);
        else if (in->cross || in->start) net_join();
        break;
    }
    case PICK: /* before hosting or joining, so that no lobby has to wait */
        step = navigate(in, &ui.row, 1);
        if (step) {
            ui.who = wrap(ui.who + step, NCHARS);
            audio.blips++;
        }
        if (in->circle) go_to(NAMES, 0);
        else if (in->cross || in->start) go_to(FRIENDS, 0);
        break;
    case LOBBY:
        step = navigate(in, &ui.row, 1);
        if (step) {
            ui.who = wrap(ui.who + step, NCHARS);
            audio.blips++;
        }
        if (in->circle) net_leave(FRIENDS, left_row());
        else if ((in->cross || in->start) && net.hosting && net.state == NET_LOBBY) net_start();
        break;
    case NOTICE:
        if (in->circle || in->cross || in->start) go_to(net.back, net.back_row);
        break;
    case COOLDOWN: /* removed by the host: page.html keeps net.wait up to date */
        if (in->circle) go_to(FRIENDS, F_JOIN);
        else if ((in->cross || in->start) && net.wait <= 0) net_join();
        break;
    }
}

#define NEWS ((int)(sizeof net.news / sizeof *net.news))

/* Shows a message about someone for five seconds: their name and some words. */
static void tell(int i, const char *words) {
    char name[NAME_MAX + 1];
    memcpy(name, net.f[i].name, sizeof name);
    if (net.news[NEWS - 1].left) /* full: the oldest makes room */
        memmove(net.news, net.news + 1, sizeof net.news - sizeof *net.news);
    int n = 0;
    while (n < NEWS - 1 && net.news[n].left) n++;
    snprintf(net.news[n].text, sizeof net.news[n].text, "%s %s", name, words);
    net.news[n].slot = i;
    net.news[n].left = 5 * 60;
    audio.blips++;
}

static void tell_left(int i) {
    tell(i, net.f[i].kicked ? "WAS REMOVED" : "LEFT THE GAME");
    net.f[i].kicked = 0;
}

static void news_update(void) {
    if (net.sure) net.sure--;
    for (int i = 0; i < NEWS; i++)
        if (net.news[i].left) net.news[i].left--;
    while (!net.news[0].left && (net.news[1].left || net.news[2].left)) {
        memmove(net.news, net.news + 1, sizeof net.news - sizeof *net.news);
        net.news[NEWS - 1].left = 0;
    }
}

static void draw_news(void) {
    int y = mod.show_fps == FPS_GRAPH && !net.details ? 76 + HUD_DOWN : 5; /* clear of the graph */
    for (int i = 0; i < NEWS && net.news[i].left; i++, y += 12) {
        int w = text_width(net.news[i].text) + 10, x = (VIEW_W - w) / 2;
        rect(x, y, w, 11, slot_color(net.news[i].slot));
        rect(x + 1, y + 1, w - 2, 9, BACK);
        text(x + 5, y + 3, net.news[i].text, 1, slot_color(net.news[i].slot));
    }
}

/* Our own, or -1 while it is not known yet. */
static int my_ping(void) { return net.f[net.me].ping; }

/* Keeps friends moving smoothly between messages. */
static void net_update(void) {
    news_update();
    if (net_on() && ++net.log_wait >= 30) {
        net.log_wait = 0;
        net.log[net.log_next] = my_ping();
        net.log_next = (net.log_next + 1) % HISTORY;
    }
    for (int i = 0; i < CROWD; i++) {
        Friend *f = &net.f[i];
        if (!f->used || i == net.me) continue;
        f->pos += f->moving;
        if (f->height > 0) {
            f->height += f->rise - GRAVITY / 2;
            f->rise -= GRAVITY;
            if (f->height <= 0) f->height = f->rise = 0;
        } else {
            f->phase += fminf(fabsf(f->speed) / (4 * stride_for(fabsf(f->speed))), .09f);
            if (f->phase >= 1) f->phase -= 1;
        }
    }
}

/* Each name has a height of its own, so they stay readable side by side. */
static int tag_y(int i) { return lane(i) - 41 - (3 - (i & 3)) * 5; }

static void draw_far(int i, double away, int y) { /* off the screen: which way, how far */
    char tag[32];
    int m = (int)(fabs(away - VIEW_W / 2) / PX_PER_M);
    snprintf(tag, sizeof tag, away < 0 ? "< %s %dM" : "%s %dM >", net.f[i].name, m);
    int half = text_width(tag) / 2 + 5;
    outlined(away < 0 ? half : VIEW_W - half, y, tag, 1, slot_color(i));
}

/* In a crowd only the closest people have their names shown, or none could be read. */
static int near_enough(int i) {
    const double mine = g.pos / 256.0, away = fabs(net.f[i].pos - mine);
    int closer = 0;
    for (int k = 0; net.open && k < CROWD; k++)
        if (k != net.me && k != i && net.f[k].used && fabs(net.f[k].pos - mine) < away) closer++;
    return closer < 4;
}

static void draw_friends(int cam) {
    int rows[2] = { 0, 0 }, nearest[2] = { -1, -1 }, here = 1;
    for (int n = 0; n < 4 * CROWD; n++) { /* lane by lane, the far ones first */
        const int i = n % CROWD;
        const Friend *f = &net.f[i];
        if ((i & 3) != n / CROWD) continue;
        if (i == net.me) {
            const Pose p = { g.speed, g.phase, g.height, g.rise, 1, (g.frame / 40) & 1, 0 };
            draw_walker(ui.who, VIEW_W / 2, lane(i), &p);
            outlined(VIEW_W / 2, tag_y(i) - (int)g.height, "YOU", 1, slot_color(i));
            continue;
        }
        if (!f->used) continue;
        here++;
        double away = f->pos - cam;
        if (away > -14 && away < VIEW_W + 14) {
            const Pose p = { f->speed, f->phase, f->height, f->rise, f->facing, (g.frame / 40) & 1, 0 };
            draw_walker(f->who, (int)floor(away), lane(i), &p);
            if (near_enough(i)) outlined((int)floor(away), tag_y(i) - (int)f->height, f->name, 1, slot_color(i));
            continue;
        }
        int side = away > 0;
        if (!net.open) draw_far(i, away, 72 + 10 * rows[side]++);
        else if (nearest[side] < 0 || fabs(away) < fabs(net.f[nearest[side]].pos - cam)) nearest[side] = i;
    }
    if (!net.open) return;
    for (int side = 0; side < 2; side++) /* in a crowd, only the closest each way */
        if (nearest[side] >= 0) draw_far(nearest[side], net.f[nearest[side]].pos - cam, 72);
    char count[24];
    snprintf(count, sizeof count, here > 1 ? "%d PEOPLE HERE" : "JUST YOU FOR NOW", here);
    text(6, 20, count, 1, pal[HUD]);
}

/* Signal bars and milliseconds: green is good, red is slow. */
static void draw_ping(int x, int y, int ms) {
    int bars = ms < 0 ? 0 : ms <= 80 ? 4 : ms <= 150 ? 3 : ms <= 300 ? 2 : 1;
    const uint16_t c = bars == 4 ? pack(90, 220, 110) : bars == 3 ? pack(255, 214, 90)
                     : bars == 2 ? pack(255, 150, 60) : pack(255, 80, 80);
    for (int i = 0; i < 4; i++)
        rect(x + i * 3, y + 6 - i * 2, 2, 2 + i * 2, i < bars ? c : pack(84, 90, 124));
    char buf[16];
    if (ms < 0) strcpy(buf, "...");
    else snprintf(buf, sizeof buf, "%d MS", ms > 999 ? 999 : ms);
    text(x + 14, y + 2, buf, 1, ms < 0 ? DIM : c);
}

static uint16_t ping_color(int ms) {
    return ms <= 80 ? pack(90, 220, 110) : ms <= 150 ? pack(255, 214, 90)
         : ms <= 300 ? pack(255, 150, 60) : pack(255, 80, 80);
}

/* FPS and ping with their graphs; a click on the ping opens it. */
static void draw_details(void) {
    const int x = 152, y = 18, w = HISTORY + 4, tall = 18, h = 74, ms = my_ping();
    const uint16_t good = pack(90, 220, 110), warn = pack(255, 214, 90), bad = pack(255, 80, 80);
    const uint16_t grid = pack(44, 48, 78);
    char buf[24];
    rect(x, y, w, h, EDGE);
    rect(x + 1, y + 1, w - 2, h - 2, BACK);

    const int f1 = y + 11, f2 = y + 41; /* tops of the two graphs */
    snprintf(buf, sizeof buf, "%d", perf.fps);
    text(x + 3, y + 4, "FPS", 1, EDGE);
    text(x + w - 3 - text_width(buf), y + 4, buf, 1, perf.fps >= ui.fps - 1 ? good
         : perf.fps >= ui.fps * 5 / 6 ? warn : bad);
    rect(x + 2, f1, HISTORY, tall, grid);
    for (int i = 0; i < HISTORY; i++) { /* one column a frame: full height is the chosen rate */
        const unsigned took = perf.shown[(perf.next + i) % HISTORY];
        if (!took) continue;
        int n = (int)((uint64_t)frame_goal() * tall / took);
        if (n > tall) n = tall;
        rect(x + 2 + i, f1 + tall - n, 1, n, n >= tall - 2 ? good : n >= tall / 2 ? warn : bad);
    }

    text(x + 3, f2 - 7, "PING", 1, EDGE);
    if (ms < 0) strcpy(buf, "...");
    else snprintf(buf, sizeof buf, "%d MS", ms > 999 ? 999 : ms);
    text(x + w - 3 - text_width(buf), f2 - 7, buf, 1, ms < 0 ? DIM : ping_color(ms));
    rect(x + 2, f2, HISTORY, tall, grid);
    int top = 100; /* the scale grows with the worst one shown */
    for (int i = 0; i < HISTORY; i++) if (net.log[i] > top) top = net.log[i];
    for (int i = 0; i < HISTORY; i++) { /* half a second a column, newest on the right */
        const int p = net.log[(net.log_next + i) % HISTORY];
        if (p < 0) continue;
        const int n = 1 + p * (tall - 1) / top;
        rect(x + 2 + i, f2 + tall - n, 1, n, ping_color(p));
    }

    text_center(x + w / 2, f2 + tall + 5, web_touch ? "TAP TO CLOSE" : "CLICK TO CLOSE", 1, DIM);
    zone(x, y, w, h, &net.details, 0, 0, 0, 0);
}

/* The corner of the screen. */
static void draw_my_ping(void) {
    const int ms = my_ping();
    char buf[16];
    if (ms < 0) strcpy(buf, "...");
    else snprintf(buf, sizeof buf, "%d MS", ms > 999 ? 999 : ms);
    const int w = 14 + text_width(buf) + 6, x = VIEW_W - 4 - w;
    rect(x, 3, w, 13, BACK);
    draw_ping(x + 3, 5, ms);
    zone(x, 2, w, 15, &net.details, !net.details, 0, 0, 0);
    if (net.details) draw_details();
}

static void draw_mic(int x, int y, int on) {
    const uint16_t c = on ? pack(90, 220, 110) : pack(170, 176, 200);
    rect(x + 2, y, 3, 5, c);
    px(x, y + 3, c); px(x + 6, y + 3, c);
    px(x, y + 4, c); px(x + 6, y + 4, c);
    rect(x + 1, y + 5, 5, 1, c);
    rect(x + 3, y + 6, 1, 2, c);
}

/* While playing: just the microphone, green when it is on, crossed out when off. */
static void draw_mic_button(int x, int y) {
    const int on = net.f[net.me].mic;
    rect(x, y, 17, 15, on ? pack(90, 220, 110) : EDGE);
    rect(x + 1, y + 1, 15, 13, BACK);
    draw_mic(x + 5, y + 3, on);
    if (!on) for (int i = 0; i < 9; i++) { /* a red stroke across it */
        px(x + 4 + i, y + 3 + i, pack(255, 80, 80));
        px(x + 5 + i, y + 3 + i, pack(255, 80, 80));
    }
    zone(x, y, 17, 15, 0, 0, 0, PRESS_MIC, 0);
}

/* The add-a-friend button, or how far that has got. */
static void draw_pal(int i, int x, int y) {
    const int state = net.f[i].pal;
    if (state == PAL_FRIEND) text(x, y + 3, "FRIEND", 1, pack(90, 220, 110));
    else if (state == PAL_SENT) text(x + 4, y + 3, "SENT", 1, DIM);
    else {
        button(x, y, 25, state == PAL_ASKS ? "YES" : "ADD", PRESS_PAL << i);
        if (state == PAL_ASKS && g.anim / 20 & 1) {
            rect(x + 1, y + 1, 23, 9, pack(90, 220, 110));
            text_center(x + 12, y + 3, "YES", 1, BACK);
        }
    }
}

/* Red while there is long to wait, then orange, yellow, and green at the end. */
static uint16_t wait_color(float left) {
    static const float at[4] = { 0, .2f, .5f, 1 };
    static const uint32_t rgb[4] = { 0x5ADC6E, 0xFFD65A, 0xFF963C, 0xFF5050 };
    int i = left > at[2] ? 2 : left > at[1] ? 1 : 0;
    float c[3];
    mix(rgb[i], rgb[i + 1], clamp01((left - at[i]) / (at[i + 1] - at[i])), c);
    return pack3(c);
}

static void draw_wait(int x, int y, int w, int h, int mid) {
    const float left = clamp01((float)net.wait / WAIT_MS);
    const uint16_t c = wait_color(left);
    const int secs = net.wait > 0 ? (net.wait + 999) / 1000 : 0, full = w - 28;
    char buf[32];
    panel(x, y, w, h, "REMOVED BY THE HOST");
    text_center(mid, y + 20, secs ? "YOU CAN JOIN THIS GAME AGAIN IN" : "YOU CAN JOIN THIS GAME AGAIN", 1, EDGE);
    snprintf(buf, sizeof buf, "%d:%02d", secs / 60, secs % 60);
    text_center(mid, y + 33, buf, 6, c);
    rect(x + 12, y + 72, w - 24, 16, EDGE);
    rect(x + 13, y + 73, w - 26, 14, BACK);
    rect(x + 14, y + 74, full, 12, pack(38, 42, 74));
    const int bar = (int)(full * left + .5f);
    rect(x + 14, y + 74, bar, 12, c);
    for (int i = 1; i < 12; i++) rect(x + 14 + i * full / 12, y + 74, 1, 12, BACK); /* 15 s each */
    footer(mid, y + h - 9, "", secs ? NULL : "ENTER: JOIN AGAIN", "ESC: BACK");
}

static const char *mic_label(void) {
    return label_for(net.f[net.me].mic ? "V: TURN MIC OFF" : "V: TURN MIC ON");
}

static void draw_net_ui(int x, int y, int w, int h, int mid) {
    char buf[48];
    if (ui.screen == FRIENDS) {
        static const char *const names[NFRIENDS] = { "HOST A GAME", "JOIN A GAME",
            "OPEN FREEROAM", "MY FRIENDS", "BACK" };
        static const char *const help[NFRIENDS] = { "PLAY ALONE OR SEND A CODE TO YOUR FRIENDS",
            "TYPE THE CODE YOUR FRIEND SENT YOU", "MEET EVERYONE, NO CODE NEEDED",
            "SEE WHO IS ONLINE AND JOIN THEM", "RETURN TO YOUR CHARACTER" };
        panel(x, y, w, h, "MULTIPLAYER");
        for (int i = 0; i < NFRIENDS; i++) {
            text_center(mid, y + 17 + i * 14, names[i], 2, i == ui.row ? GOLD : DIM);
            row_zone(x + 10, y + 15 + i * 14, w - 20, 14, &ui.row, i);
        }
        text_center(mid, y + 91, help[ui.row], 1, EDGE);
        footer(mid, y + h - 9, "", "ENTER: SELECT", "ESC: BACK");
    } else if (ui.screen == JOIN) {
        panel(x, y, w, h, "JOIN A GAME");
        text_center(mid, y + 22, "TYPE THE 3 DIGIT CODE", 1, EDGE);
        for (int i = 0; i < 3; i++) {
            int cx = mid + (i - 1) * 34;
            rect(cx - 14, y + 35, 29, 40, i == net.at ? GOLD : DIM);
            rect(cx - 13, y + 36, 27, 38, pack(58, 64, 110));
            snprintf(buf, sizeof buf, "%d", net.digit[i]);
            text(cx - 7, y + 43, buf, 5, i == net.at ? GOLD : EDGE);
            zone(cx - 16, y + 33, 33, 44, &net.at, i, 0, 0, 0);
        }
        text_center(mid, y + 86, web_touch ? "TAP THE NUMBER BUTTONS" : "OR PICK THE NUMBERS WITH W-A-S-D", 1, DIM);
        footer(mid, y + h - 9, "", "ENTER: JOIN", "ESC: BACK");
    } else if (ui.screen == LOBBY) {
        panel(x - 12, y, w + 24, h, net.open ? "OPEN FREEROAM" : net.hosting ? "YOUR PRIVATE GAME"
              : "PRIVATE GAME");
        if (net.state == NET_CONNECTING) {
            snprintf(buf, sizeof buf, net.open ? "FINDING EVERYONE..." : net.hosting ? "SETTING UP..." : "LOOKING FOR GAME %03d...", net.code);
            text_center(mid, y + 52, buf, 1, GOLD);
            footer(mid, y + h - 9, "", NULL, "ESC: CANCEL");
            return;
        }
        x -= 8;
        text(x, y + 19, "CODE", 1, EDGE);
        snprintf(buf, sizeof buf, "%03d", net.code);
        text(x + 20, y + 14, buf, 3, GOLD);
        const char *tell = net.hosting ? "SEND THIS CODE TO YOUR FRIENDS" : "WAITING FOR THE HOST TO START";
        int last = NEWS - 1;
        while (last > 0 && !net.news[last].left) last--;
        if (net.news[last].left) tell = net.news[last].text;
        text(x + w + 16 - text_width(tell), y + 19, tell, 1, net.news[last].left
             ? slot_color(net.news[last].slot) : EDGE);
        for (int i = 0; i < PLAYERS; i++) {
            const Friend *f = &net.f[i];
            int cx = x + (i & 1) * 105, cy = y + 31 + (i >> 1) * 36, me = i == net.me;
            int who = me ? ui.who : f->who;
            rect(cx, cy, 103, 35, me ? slot_color(i) : DIM);
            rect(cx + 1, cy + 1, 101, 33, pack(38, 42, 74));
            if (!me && !f->used) {
                text_center(cx + 51, cy + 15, "EMPTY", 1, DIM);
                continue;
            }
            Pose p = { WALK_SPEED, (g.anim % 48) / 48.0f, 0, 0, 1, 0, 1 };
            draw_walker(who, cx + 13, cy + 32, &p);
            text(cx + 28, cy + 4, f->name, 1, slot_color(i));
            if (i == net.host) text(cx + 28, cy + 13, "HOST", 1, GOLD);
            else text(cx + 28, cy + 13, cast[who].name, 1, EDGE);
            if (!me) draw_pal(i, cx + 65, cy + 10);
            if (f->mic) draw_mic(cx + 92, cy + 11, 1);
            draw_ping(cx + 28, cy + 22, f->ping);
            if (net.hosting && !me) { /* the host may remove a friend, with a second click */
                int sure = net.sure && net.kick == i;
                button(cx + 72, cy + 21, 28, sure ? "SURE" : "KICK", PRESS_KICK << i);
                if (sure) {
                    rect(cx + 73, cy + 22, 26, 9, pack(216, 64, 60));
                    text_center(cx + 86, cy + 24, "SURE", 1, EDGE);
                }
            }
            if (me) { /* change your own character */
                arrow(cx + 72, cy + 20, -1);
                arrow(cx + 87, cy + 20, 1);
            }
        }
        const char *go = net.hosting ? label_for("ENTER: START") : NULL;
        const char *quit = label_for("ESC: LEAVE"), *mic = mic_label();
        int a = go ? text_width(go) + 12 : 0, m = text_width(mic) + 12, q = text_width(quit) + 12;
        int bx = mid - (a + (a ? 6 : 0) + m + 6 + q) / 2;
        if (go) { button(bx, y + h - 13, a, go, PRESS_CROSS); bx += a + 6; }
        button(bx, y + h - 13, m, mic, PRESS_MIC);
        if (!net.f[net.me].mic) { /* playing with friends is better with voices */
            const uint16_t glow = g.anim / 30 & 1 ? GOLD : pack(255, 150, 60);
            rect(bx, y + h - 13, m, 11, EDGE);
            rect(bx + 1, y + h - 12, m - 2, 9, glow);
            text_center(bx + m / 2, y + h - 10, mic, 1, BACK);
            rect(x - 3, y + 1, w + 22, 11, glow);
            text_center(mid, y + 4, "TURN ON YOUR MIC AND TALK WITH YOUR FRIENDS", 1, BACK);
            zone(x - 3, y, w + 22, 12, 0, 0, 0, PRESS_MIC, 0);
        }
        button(bx + m + 6, y + h - 13, q, quit, PRESS_CIRCLE);
    } else if (ui.screen == COOLDOWN) {
        draw_wait(x, y, w, h, mid);
    } else if (ui.screen == NOTICE) {
        panel(x, y + 30, w, 50, "PLAY WITH FRIENDS");
        if (net.notice == HOST_LEFT && net.f[0].name[0])
            snprintf(buf, sizeof buf, "%s LEFT, SO THE GAME ENDED", net.f[0].name);
        else snprintf(buf, sizeof buf, "%s", notices[net.notice]);
        text_center(mid, y + 50, buf, 1, GOLD);
        footer(mid, y + 69, "", "ENTER: OK", NULL);
    }
}
#endif

static void ui_update(const Input *in) {
    int step;
    switch (ui.screen) {
    case MAIN_MENU:
        step = ui.row - first_row();
        navigate(in, &step, NMAIN - first_row());
        ui.row = step + first_row();
        if (!in->cross && !in->start) break;
        switch (ui.row) {
        case R_CONTINUE: continue_walk(); go_to(PLAYING, 0); break;
        case R_NEW:
            new_walk();
#ifdef WEB
            g.autowalk = 0; /* wait for a key, as on any computer game */
#endif
            go_to(PLAYING, 0);
            break;
#ifdef WEB
        case R_FRIENDS: net.taken = 0; go_to(NAMES, 0); break;
#else
        case R_CHARACTER: go_to(CHARACTERS, 0); break;
#endif
        case R_OPTIONS: go_to(OPTIONS, O_FIRST); break;
        case R_ABOUT: go_to(ABOUT, 0); break;
        }
        break;
    case CHARACTERS:
        step = navigate(in, &ui.row, 1);
        if (step) {
            ui.who = wrap(ui.who + step, NCHARS);
            audio.blips++;
        }
#ifndef WEB
        if (in->circle || in->cross) go_to(MAIN_MENU, R_CHARACTER);
#endif
        break;
    case OPTIONS:
        ui.row -= O_FIRST;
        step = navigate(in, &ui.row, NOPTIONS - O_FIRST);
        ui.row += O_FIRST;
        if (step) option_change(step);
        if (in->circle || (in->cross && ui.row == O_BACK)) go_to(MAIN_MENU, R_OPTIONS);
        else if (in->cross && ui.row == O_CONTROLS) go_to(CONTROLS, 0);
        else if (in->cross) option_change(1);
        break;
    case CONTROLS:
        if (in->circle || in->cross) go_to(OPTIONS, O_CONTROLS);
        break;
    case ABOUT:
        step = navigate(in, &ui.row, 1);
        if (step) {
            ui.version = wrap(ui.version + step, NVERSIONS);
            audio.blips++;
        }
        if (in->circle || in->cross) go_to(MAIN_MENU, R_ABOUT);
        break;
#ifdef WEB
    default: net_ui(in);
#endif
    }
}

static void draw_ui(void) {
    const int x = 24, y = 10, w = 192, h = 116, mid = VIEW_W / 2;
    if (ui.screen == MAIN_MENU) {
        static const char *const items[NMAIN] = {
            "CONTINUE", "NEW WALK",
#ifdef WEB
            "MULTIPLAYER",
#else
            "CHARACTER",
#endif
            "OPTIONS", "ABOUT" };
        const int first = first_row(), rows = NMAIN - first;
        const int gap = rows < 5 ? 12 : 11, top = rows < 5 ? 40 : rows < 6 ? 36 : 29;
        title(mid, rows < 5 ? 14 : rows < 6 ? 11 : 5, "STICKWALK", 4);
        for (int i = first; i < NMAIN; i++)
            outlined(mid, top + (i - first) * gap,
                     first && i == R_NEW ? "PLAY" : items[i], 2, i == ui.row ? GOLD : EDGE);
        const char *on = first && ui.row == R_NEW ? "PLAY" : items[ui.row];
#ifdef WEB
        for (int i = first; i < NMAIN; i++)
            row_zone(mid - 60, top + (i - first) * gap - 1, 120, gap, &ui.row, i);
#endif
        int half = text_width(on) + 8, ry = top + (ui.row - first) * gap;
        outlined(mid - half, ry, ">", 2, GOLD);
        outlined(mid + half, ry, "<", 2, GOLD);
#ifdef WEB
        char hint[48] = "W-S OR MOUSE: CHOOSE   ENTER: SELECT";
#else
        char hint[48] = "UP-DOWN: CHOOSE   X: SELECT";
#endif
        if (ui.row == R_CONTINUE)
            snprintf(hint, sizeof hint, "SAVED AT %dM   %s", (int)((saved.pos >> 8) / PX_PER_M), K_SELECT);
#ifdef WEB
        if (web_touch && ui.row != R_CONTINUE) strcpy(hint, "TAP TO CHOOSE");
#endif
        outlined(mid, 127, hint, 1, EDGE);
        text(VIEW_W - 5 - text_width("V" GAME_VERSION), 6, "V" GAME_VERSION, 1, pal[HUD]);
    } else if (ui.screen == CHARACTERS || ui.screen == PICK) {
        panel(x - 12, y, w + 24, h, "CHOOSE YOUR CHARACTER");
        for (int i = 0; i < NCHARS; i++) {
            int cx = x + 6 + i * 36, on = i == ui.who;
            if (on) {
                rect(cx - 16, y + 24, 33, 46, GOLD);
                rect(cx - 15, y + 25, 31, 44, pack(58, 64, 110));
            }
            Pose p = { on ? WALK_SPEED : 0, on ? (g.anim % 48) / 48.0f : 0, 0, 0, 1, 0, 1 };
            draw_walker(i, cx, y + 64, &p);
#ifdef WEB
            zone(cx - 17, y + 20, 35, 52, &ui.who, i, 0, 0, 0);
#endif
        }
        text_center(mid, y + 80, cast[ui.who].name, 2, GOLD);
        footer(mid, y + h - 9, "LEFT-RIGHT: CHOOSE   X: SELECT", "ENTER: SELECT", "ESC: BACK");
    } else if (ui.screen == OPTIONS) {
        static const char *const names[NOPTIONS] = {
            "CHEATS", "FRAME RATE", "SHOW FPS", "CONTROLS GUIDE", "BACK" };
        static const char *const help[NOPTIONS] = {
#ifdef WEB
            "",
            "60 IS SMOOTHER, 30 IS LESS WORK",
#else
            "ALLOW THE MOD MENU, L+UP WHILE PLAYING",
            "60 IS SMOOTHER, 30 IS LESS WORK FOR THE PSP",
#endif
            "FRAME RATE AS A NUMBER OR LIVE GRAPH",
            "SEE WHAT EVERY BUTTON DOES", "RETURN TO THE MAIN MENU" };
        const char *val[NOPTIONS] = { ui.cheats ? "ALLOWED" : "OFF",
            ui.fps == 60 ? "60 FPS" : "30 FPS", fps_names[mod.show_fps], "", "" };
        panel(x, y, w, h, "OPTIONS");
        for (int i = O_FIRST; i < NOPTIONS; i++) {
            const int oy = y + 20 + (i - O_FIRST) * 12;
            menu_row(x, oy, w, names[i], val[i], i == ui.row);
#ifdef WEB
            row_zone(x, oy - 3, w, 12, &ui.row, i);
            if (*val[i]) zone(x + w - 70, oy - 3, 16, 12, &ui.row, i, 1, 0, -1);
#endif
        }
        text_center(mid, y + 88, help[ui.row], 1, EDGE);
        footer(mid, y + h - 9, ui.row >= O_CONTROLS ? "X: SELECT   O: BACK"
               : "LEFT-RIGHT: CHANGE   O: BACK", ui.row >= O_CONTROLS ? "ENTER: SELECT"
               : "ENTER: CHANGE", "ESC: BACK");
    } else if (ui.screen == CONTROLS) {
        static const char *const keys[][2] = {
#ifdef WEB
            { "D OR RIGHT", "WALK" }, { "SHIFT", "RUN, HOLD" },
            { "SPACE, W OR UP", "JUMP" }, { "F", "AUTO-WALK ON, OFF" },
            { "V", "MICROPHONE ON, OFF" }, { "M", "MUSIC ON, OFF" },
            { "ESC OR P", "PAUSE, LEAVE" }, { "W-A-S-D", "MOVE IN MENUS" },
            { "ENTER", "SELECT" }, { "ESC", "BACK" } };
#else
            { "RIGHT", "WALK" }, { "R OR SQUARE", "RUN, HOLD" },
            { "X", "JUMP" }, { "O", "AUTO-WALK ON, OFF" },
            { "L+UP", "MOD MENU, IF ALLOWED" }, { "TRIANGLE", "MUSIC ON, OFF" },
            { "START", "PAUSE" }, { "START, THEN SQUARE", "SAVE THE WALK" },
            { "START, THEN O", "MAIN MENU" }, { "HOME", "QUIT THE GAME" } };
#endif
        panel(x, y, w, h, "CONTROLS");
#ifdef WEB
        static const char *const taps[][2] = {
            { "WALK", "HOLD TO WALK" }, { "RUN", "HOLD TO RUN" }, { "JUMP", "TAP TO JUMP" },
            { "AUTO", "WALK WITHOUT HOLDING" }, { "MIC", "TALK WITH FRIENDS" },
            { "PAUSE", "LEAVE THE GAME" }, { "ANY MENU", "TAP WHAT YOU WANT" } };
        for (int i = 0; web_touch && i < 7; i++) {
            text(x + 12, y + 20 + i * 11, taps[i][0], 1, GOLD);
            text(x + 72, y + 20 + i * 11, taps[i][1], 1, EDGE);
        }
        for (int i = 0; !web_touch && i < 10; i++) {
#else
        for (int i = 0; i < 10; i++) {
#endif
            text(x + 12, y + 16 + i * 9, keys[i][0], 1, GOLD);
            text(x + 92, y + 16 + i * 9, keys[i][1], 1, EDGE);
        }
        footer(mid, y + h - 9, "O: BACK", NULL, "ESC: BACK");
    } else if (ui.screen == ABOUT) {
        panel(x, y, w, h, "ABOUT STICKWALK");
        text_center(mid, y + 17, "MADE BY IANLAMELA", 1, GOLD);
        text_center(mid, y + 25, "GITHUB.COM/IANLAMELA/CEBUPSP", 1, EDGE);
        rect(x + 8, y + 34, w - 16, 1, DIM);
        text_center(mid, y + 40, versions[ui.version].name, 1, GOLD);
#ifdef WEB
        arrow(mid - 50, y + 36, -1);
        arrow(mid + 38, y + 36, 1);
#else
        text(mid - 40, y + 40, "<", 1, GOLD);
        text(mid + 38, y + 40, ">", 1, GOLD);
#endif
        for (int i = 0; i < 7 && versions[ui.version].changes[i]; i++) {
            text(x + 9, y + 51 + i * 9, "-", 1, DIM);
            text(x + 16, y + 51 + i * 9, versions[ui.version].changes[i], 1, EDGE);
        }
        footer(mid, y + h - 9, "LEFT-RIGHT: OTHER VERSIONS   O: BACK", NULL, "ESC: BACK");
    }
#ifdef WEB
    else draw_net_ui(x, y, w, h, mid);
#endif
}

#ifdef WEB
/* ---- pause menu ------------------------------------------------------- */

static int pause_rows(void) { return net_on() ? 2 : 3; }

static const char *pause_name(int row) {
    static const char *const solo[3] = { "RESUME", "SAVE WALK", "MAIN MENU" };
    return row && net_on() ? "LEAVE GAME" : solo[row];
}

static void pause_update(const Input *in) {
    navigate(in, &ui.row, pause_rows());
    if (!in->cross) return;
    audio.blips++;
    if (ui.row == 0) {
        g.paused = 0;
        saving.message = MSG_NONE;
    } else if (net_on()) net_leave(FRIENDS, left_row());
    else if (ui.row == 1) {
        saving.walk = 1;
        saving.message = MSG_SAVING;
    } else {
        new_walk();
        go_to(MAIN_MENU, first_row());
    }
}
#endif

/* ---- public API ------------------------------------------------------- */

void game_init(void) {
    memset(&mod, 0, sizeof mod);
    memset(&ui, 0, sizeof ui);
    mod_reset();
    wx = weathers[mod.weather];
    ui.screen = MAIN_MENU;
    ui.cheats = 1;
    ui.fps = 60;
    new_walk();
    memset(&saved, 0, sizeof saved);
    memset(&saving, 0, sizeof saving);
    store_settings(&saved);
    ui.row = first_row();
}

/* ---- saving ----------------------------------------------------------- */

int game_save_size(void) { return sizeof(Save); }

int game_load(const void *data, int size) {
    Save s;
    if (size != (int)sizeof s) return 0;
    memcpy(&s, data, sizeof s);
    /* Counts are compared by difference, so they may wrap round. */
    if (!save_ok(&s)) return 0;
    if (saved.magic && (int32_t)(s.count - saved.count) <= 0) return 1;
    saved = s;
    ui.who = s.set.who;
    ui.cheats = s.set.cheats;
    ui.fps = s.set.fps;
    mod.show_fps = s.set.show_fps;
    audio.music = s.set.music;
    ui.row = first_row();
    return 1;
}

int game_save(const void **data, int *file, int quitting) {
    next_save = saved;
    store_settings(&next_save);
    /* Writing takes a moment, so settings wait for a quiet one. */
    int quiet = quitting || g.paused || ui.screen == MAIN_MENU;
    int changed = memcmp(&next_save.set, &saved.set, sizeof saved.set) != 0;
    /* A walk saved before version 2.2.0 is listed once, without being asked. */
    saving.list = saving.walk || (saved.has_walk && !saved.listed && quiet && !quitting);
    if (!saving.list && !(quiet && changed)) return 0;
    if (saving.list) next_save.listed = 1;
    if (saving.walk) {
        next_save.has_walk = 1;
        next_save.pos = g.pos;
        next_save.time = g.time;
        next_save.facing = g.facing;
        next_save.autowalk = g.autowalk;
        next_save.speed = mod.speed;
        next_save.jump = mod.jump;
        next_save.freeze = mod.freeze;
        next_save.weather = mod.weather;
    }
    next_save.magic = SAVE_MAGIC;
    next_save.count++;
    next_save.sum = save_sum(&next_save);
    *data = &next_save;
    *file = next_save.count & 1;
    return sizeof next_save;
}

int game_save_listing(char title[64], char detail[128]) {
    if (!saving.list) return 0;
    snprintf(title, 64, "Colon Street, %d m", (int)((next_save.pos >> 8) / PX_PER_M));
    const char *name = cast[next_save.set.who].name;
    char who[16];
    int i = 0;
    for (; name[i] && i < 15; i++) who[i] = i ? name[i] + ('a' - 'A') : name[i];
    who[i] = 0;
    snprintf(detail, 128, "Character: %s\nChoose Continue in the main menu to carry on.", who);
    return 1;
}

void game_save_done(int ok, int listed) {
    if (saving.walk) saving.message = !ok ? MSG_FAILED : listed ? MSG_SAVED : MSG_UNLISTED;
    if (ok) saved = next_save;
    else { /* do not try again every frame */
        saved.set = next_save.set;
        saved.listed = 1;
    }
    saving.walk = 0;
    saving.skip_frame = 1;
}

int game_idle(void) { return g.paused || mod.open || ui.screen != PLAYING; }
int game_fps(void) { return ui.fps; }

static void update_weather(void) {
    g.anim++;
    for (int i = 0; i < 9; i++) {
        float d = weathers[mod.weather].v[i] - wx.v[i];
        wx.v[i] += fabsf(d) < .012f ? d : d > 0 ? .012f : -.012f;
    }
    g.drift += wx.wind * 3;
    g.fall += .5f + wx.wind * 1.6f;
    /* Wrap where every flake pattern repeats, before floats lose precision. */
    if (g.drift >= 65536) g.drift -= 65536;
    if (g.fall >= 2 * 35 * (VIEW_H + 4)) g.fall -= 2 * 35 * (VIEW_H + 4);

    if (g.flash) g.flash--;
    if (g.thunder_in && --g.thunder_in == 0) audio.thunders++;
    if (mod.weather == STORM && wx.rain > .9f && --g.next_bolt <= 0) {
        g.bolt_seed = hash((int)g.anim, 83);
        g.next_bolt = 300 + g.bolt_seed % 360; /* every 5 to 11 seconds */
        g.flash = 14;
        g.thunder_in = 30;
    }
    audio.wind = (int)(wx.wind * 256);
    audio.rain = (int)(wx.rain * 256);
    audio.foul = wx.wind + wx.rain + wx.white > .3f;
}

static void update_jump(const Input *in) {
    if (in->cross) g.jump_wait = 8;
    else if (g.jump_wait) g.jump_wait--;

    if (g.height > 0) {
        g.height += g.rise - GRAVITY / 2;
        g.rise -= GRAVITY;
        if (g.height <= 0) {
            g.height = g.rise = 0;
            audio.steps++;
        }
    }
    if (g.height <= 0 && g.jump_wait) {
        g.jump_wait = 0;
        g.rise = JUMP_SPEED * sqrtf(mod.jump);
        g.height = 0.01f; /* airborne */
        audio.jumps++;
    }
}

void game_update(const Input *in) {
    if (in->triangle) audio.music = !audio.music;

    /* Behind the main menu he strolls along by himself. */
    static const Input nothing;
    const int playing = ui.screen == PLAYING;
    if (!playing) {
        ui_update(in);
        in = &nothing;
    }

    int combo = in->l_up && !mod.combo;
    mod.combo = in->l_up;
#ifdef WEB
    combo = 0; /* no mods in the browser */
#endif
    if (combo && !g.paused && ui.cheats) {
        mod.open = !mod.open;
        ui.held = -1; /* Up is still down: do not move the cursor */
        ui.repeat = 0;
        audio.blips++;
        return;
    }
    if (mod.open) {
        menu_update(in);
        update_weather(); /* so choices can be seen straight away */
        return;
    }

#ifdef WEB
    if (g.paused && playing && !in->start) {
        pause_update(in);
        if (ui.screen != PLAYING) return;
        if (!g.paused) in = &nothing; /* the same key must not make him jump */
    }
    if (in->start) { ui.row = 0; ui.held = -1; }
#endif
    if (in->start) {
        g.paused = !g.paused;
        saving.message = MSG_NONE;
    }
    if (g.paused && in->square && !net_on()) {
        saving.walk = 1; /* main.c writes it straight after this step */
        saving.message = MSG_SAVING;
        audio.blips++;
    }
#ifdef WEB
    if (net_on() && g.paused && in->circle) {
        net_leave(FRIENDS, left_row());
        return;
    }
#endif
    if (g.paused && in->circle) {
        new_walk();
        go_to(MAIN_MENU, first_row());
    }
    audio.paused = g.paused && !net_on();
    const int still = net_on() && g.paused; /* friends do not wait */
    if (still) in = &nothing;
    if ((g.paused && !net_on()) || (!playing) != (ui.screen != PLAYING)) return;
    if (in->circle) g.autowalk = !g.autowalk;

    g.frame++;
    update_weather();
#ifdef WEB
    if (net.state) {
        /* How far the last step really went, jumps and mods included. */
        net.f[net.me].moving = (float)(g.pos / 256.0 - net.last_pos);
        net.last_pos = g.pos / 256.0;
        net_update();
    }
#endif
    if (!mod.freeze) g.time += 1.0f / DAY_FRAMES;
    if (g.time >= 1) g.time -= 1;

    /* Forward only: left does nothing, and auto-walk needs no button. */
    int dir = !still && (in->dir > 0 || g.autowalk);
    const int fast = playing ? mod.speed : 1;
    float target = dir * (in->run ? RUN_SPEED : WALK_SPEED) * fast;
    const float accel = 0.05f * fast;
    if (g.speed < target) g.speed = fminf(g.speed + accel, target);
    else g.speed = fmaxf(g.speed - accel, target);

    update_jump(in);

    audio.running = fabsf(g.speed) > WALK_SPEED + 0.1f;
    if (g.height > 0) {
        /* A 4x jump hangs about twice as long (see update_jump), so it also
           flies about twice as fast to land four times as far. The 1.7 is the
           part-frames lost at take-off and landing. */
        const float hang = 2 * JUMP_SPEED / GRAVITY;
        float boost = mod.jump * (hang + 1.7f) / (hang * sqrtf(mod.jump) + 1.7f);
        g.pos += (int)(g.speed * boost * 256);
        return;
    }
    g.pos += (int)(g.speed * 256);
    /* One foot lands as the cycle passes 0.5 and the other as it wraps. */
    int half = g.phase >= 0.5f;
    g.phase += fminf(fabsf(g.speed) / (4 * stride_for(fabsf(g.speed))), .09f);
    if (g.phase >= 1) g.phase -= 1;
    if (half != (g.phase >= 0.5f)) audio.steps++;
}

void game_frame_time(unsigned shown, unsigned work) {
    if (shown > 1000000) return; /* the PSP was asleep, not stuttering */
    if (saving.skip_frame) { /* nor is writing a save */
        saving.skip_frame = 0;
        return;
    }
    perf.shown[perf.next] = shown;
    perf.work[perf.next] = work;
    perf.next = (perf.next + 1) % HISTORY;
    if (shown > frame_goal() + FRAME_US / 2) perf.stutters++; /* missed a refresh */

    perf.frames++;
    perf.time += shown;
    perf.work_sum += work;
    if (work > perf.busiest) perf.busiest = work;
    if (perf.time >= 500000) { /* numbers change twice a second */
        perf.fps = (perf.frames * 1000000u + perf.time / 2) / perf.time;
        perf.load = perf.busiest * 100 / frame_goal();
        perf.frame_tenths = (perf.time / perf.frames + 50) / 100;
        perf.work_tenths = (perf.work_sum / perf.frames + 50) / 100;
        perf.frames = perf.time = perf.work_sum = perf.busiest = 0;
    }
}

/* One column per frame, newest on the right, 1.25 ms per pixel. The solid part
 * is work, the dim part is waiting for the screen. A frame that missed its
 * refresh is red all the way up. */
static void draw_graph(void) {
    const uint16_t back = pack(20, 22, 40), edge = pack(232, 236, 255);
    const uint16_t dim = pack(150, 158, 190), idle = pack(52, 58, 92);
    const uint16_t good = pack(90, 220, 110), warn = pack(255, 214, 90);
    const uint16_t bad = pack(255, 80, 80), guide = pack(120, 128, 165);
    const int x = 152, y = 4 + HUD_DOWN, w = HISTORY + 4, top = y + 11, tall = 32;
    const int base = top + tall;
    char buf[24];

    rect(x, y, w, tall + 36, edge);
    rect(x + 1, y + 1, w - 2, tall + 34, back);
    snprintf(buf, sizeof buf, "%d FPS", perf.fps);
    text(x + 3, y + 3, buf, 1, perf.fps >= ui.fps - 1 ? good : perf.fps >= ui.fps * 5 / 6 ? warn : bad);
    snprintf(buf, sizeof buf, "LOAD %d%%", perf.load);
    text(x + w - 3 - text_width(buf), y + 3, buf, 1, edge);

    for (int i = 0; i < HISTORY; i++) {
        int k = (perf.next + i) % HISTORY;
        int shown = perf.shown[k] / 1250, work = perf.work[k] / 1250;
        int missed = perf.shown[k] > frame_goal() + FRAME_US / 2;
        if (shown > tall) shown = tall;
        if (work > tall) work = tall;
        if (perf.shown[k] && work < 1) work = 1;
        rect(x + 2 + i, base - shown, 1, shown, missed ? bad : idle);
        if (!missed)
            rect(x + 2 + i, base - work, 1, work,
                 perf.work[k] > frame_goal() * 4 / 5 ? warn : good);
        /* Dotted lines at 60 and 30 fps. */
        if (i % 3 == 0) {
            px(x + 2 + i, base - FRAME_US / 1250 - 1, guide);
            px(x + 2 + i, base - FRAME_US * 2 / 1250 - 1, guide);
        }
    }
    snprintf(buf, sizeof buf, "FRAME %d.%dMS", perf.frame_tenths / 10, perf.frame_tenths % 10);
    text(x + 3, base + 3, buf, 1, dim);
    snprintf(buf, sizeof buf, "WORK %d.%dMS", perf.work_tenths / 10, perf.work_tenths % 10);
    text(x + 3, base + 10, buf, 1, good);
    snprintf(buf, sizeof buf, "STUTTERS %d", perf.stutters);
    text(x + 3, base + 17, buf, 1, perf.stutters ? bad : dim);
}

static void text_right(int y, const char *s) {
    text(VIEW_W - 5 - text_width(s), y, s, 1, pal[HUD]);
}

void game_draw(uint16_t *canvas) {
    fb = canvas;
#ifdef WEB
    nzones = 0;
#endif
    const int man_x = VIEW_W / 2;
    int world = (int)(g.pos >> 8), cam = world - man_x;

    update_palette();
    audio.night = (int)(night * 256);
    draw_sky();
    draw_clouds(cam);
    draw_overcast(cam >> 4);
    draw_bolt();
    draw_mountains(cam >> 3);
    draw_skyline(cam >> 2);
    draw_buildings(cam);
    draw_ground(cam);
    draw_people(cam);
    draw_wires(cam);
    draw_tornado();
    draw_traffic(cam, 0);
    draw_traffic(cam, 1);
    draw_stalls(cam);
    draw_obelisk(cam);
    draw_signs(cam);
    draw_fog(cam);
#ifdef WEB
    if (net_on()) draw_friends(cam);
    else
#endif
    draw_player(man_x);
    draw_falling(cam);

    if (ui.screen != PLAYING) {
        draw_ui();
        return;
    }
    char buf[24];
    snprintf(buf, sizeof buf, "%dM", world / PX_PER_M);
    text(6, 6, buf, 2, pal[HUD]);

#ifdef WEB
    if (net_on()) draw_my_ping();
    if (net_on()) draw_news();
    if (net_on() && !net.open) draw_mic_button(5, 20);
#endif
#ifdef WEB
    if (net_on() && net.details) ; /* the panel has it all */
    else
#endif
    if (mod.show_fps == FPS_GRAPH) {
        draw_graph();
    } else if (mod.show_fps == FPS_NUMBER) {
        snprintf(buf, sizeof buf, "%d FPS", perf.fps);
        text_right(6 + HUD_DOWN, buf);
        snprintf(buf, sizeof buf, "LOAD %d%%", perf.load);
        text_right(13 + HUD_DOWN, buf);
    }
    if (mod.open) {
        draw_menu();
    } else if (g.paused) {
#ifdef WEB
        title(man_x, 20, "PAUSED", 3);
        for (int i = 0; i < pause_rows(); i++) {
            outlined(man_x, 52 + i * 13, pause_name(i), 2, i == ui.row ? GOLD : EDGE);
            row_zone(man_x - 60, 50 + i * 13, 120, 13, &ui.row, i);
        }
#else
        title(man_x, 36, "PAUSED", 3);
        outlined(man_x, 60, "START: RESUME   SQUARE: SAVE   O: MAIN MENU", 1, EDGE);
#endif
        static const char *const messages[NMESSAGES] = { "", "SAVING...", "WALK SAVED",
            "WALK SAVED, BUT NOT IN THE PSP SAVE LIST",
            
#ifdef WEB
            "COULD NOT SAVE: BROWSER STORAGE IS OFF"
#else
            "COULD NOT SAVE: MEMORY STICK FULL OR LOCKED"
#endif
        };
        #ifdef WEB
        const int my = 42;
#else
        const int my = 72;
#endif
        if (saving.message) outlined(man_x, my, messages[saving.message], 1, GOLD);
    } else if (g.frame < 5 * 60) { /* a reminder as the walk begins */
#ifdef WEB
        if (web_touch) return; /* the buttons are labelled */
        outlined(man_x, 124, ui.cheats && !net_on() ? "D: WALK   SPACE: JUMP   SHIFT: RUN   Q: MODS   ESC: MENU"
                 : "D: WALK   SPACE: JUMP   SHIFT: RUN   ESC: MENU", 1, EDGE);
#else
        outlined(man_x, 124, ui.cheats ? "X: JUMP   R: RUN   L+UP: MOD MENU   START: PAUSE"
                 : "X: JUMP   R: RUN   START: PAUSE", 1, EDGE);
#endif
    }
}

/* ---- what page.html calls for keys and clicks -------------------------- */

#ifdef WEB
int web_context(void) {
    return ui.screen != PLAYING ? IN_MENU : mod.open ? IN_MODS : g.paused ? IN_PAUSE : IN_GAME;
}

int web_state(void) { /* for the buttons under the game */
    return (ui.screen == PLAYING) | g.paused << 1 | mod.open << 2 | (g.autowalk != 0) << 3
         | (audio.music != 0) << 4 | (ui.cheats && !net_on()) << 5 | (net.state >= NET_LOBBY && !net.open) << 6
         | (ui.screen == MAIN_MENU) << 7;
}

void web_set_touch(int on) { web_touch = on; }

/* The zone at a point, or the nearest one within reach, for fingers. */
static int find_zone(int x, int y, int reach) {
    int best = -1, near = reach + 1;
    for (int i = nzones - 1; i >= 0; i--) {
        int dx = x < zones[i].x ? zones[i].x - x : x - (zones[i].x + zones[i].w - 1);
        int dy = y < zones[i].y ? zones[i].y - y : y - (zones[i].y + zones[i].h - 1);
        int d = dx > dy ? dx : dy;
        if (d < 0) d = 0;
        if (d < near) { near = d; best = i; }
    }
    return best;
}

int web_hover(int x, int y) {
    int i = find_zone(x, y, 0);
    if (i < 0) return 0;
    if (zones[i].hover && *zones[i].var != zones[i].val) {
        *zones[i].var = zones[i].val;
        audio.blips++;
    }
    return 1;
}

/* Returns what to press: 1 cross, 2 circle, 4 left, 8 right, 16 microphone,
 * 32 and up to remove the friend in a seat, 512 and up to add them. */
int web_click(int x, int y, int reach) {
    int i = find_zone(x, y, reach);
    if (i < 0) return 0;
    if (zones[i].var) {
        *zones[i].var = zones[i].val;
        if (!zones[i].press && !zones[i].dir) audio.blips++;
    }
    ui.held = 0; /* so a quick second click counts as well */
    if (between(zones[i].press, PRESS_KICK, PRESS_PAL - 1)) { /* the first click only asks */
        int seat = 0;
        while (PRESS_KICK << seat < zones[i].press) seat++;
        if (!net.sure || net.kick != seat) {
            net.kick = seat;
            net.sure = 3 * 60;
            audio.blips++;
            return 0;
        }
        net.sure = 0;
    }
    return zones[i].press | (zones[i].dir < 0) << 2 | (zones[i].dir > 0) << 3;
}
#endif

/* ---- what page.html calls to play with friends ------------------------- */

#ifdef WEB
int net_request(void) {
    int r = net.request;
    net.request = WEB_NOTHING;
    return r;
}

int net_code(void) { return net.code; }
int net_screen(void) { return ui.screen == JOIN ? 1 : ui.screen == NAMES ? 2 + net.taken
                            : ui.screen == PALS ? 4 : ui.screen == COOLDOWN ? 5 : 0; }

/* Names: page.html writes up to 12 characters here, then calls net_named. */
static char name_in[NAME_MAX + 1];
char *net_name_buffer(void) { return name_in; }

void net_named(int i) {
    if (!between(i, 0, CROWD - 1)) return;
    int n = 0;
    for (const char *c = name_in; n < NAME_MAX && *c; c++)
        if ((*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9')) net.f[i].name[n++] = *c;
    net.f[i].name[n] = 0;
}

void net_kicked(int i) {
    if (between(i, 0, CROWD - 1)) net.f[i].kicked = 1;
}

void net_info(int i, int ping, int mic) {
    if (!between(i, 0, CROWD - 1)) return;
    net.f[i].ping = between(ping, 0, 99999) ? ping : -1;
    net.f[i].mic = mic != 0;
}

/* The name has been chosen, or Back pressed. */
void net_name_done(int ok) {
    if (ui.screen != NAMES) return;
    if (net.taken) {
        net.taken = 0;
        if (!ok) go_to(FRIENDS, left_row());
        else if (net.open) net_join_open();
        else net_join(); /* the same code, with the new name */
    } else if (ok) go_to(PICK, 0);
    else go_to(MAIN_MENU, R_FRIENDS);
}

void net_type(int d) { /* a number key on the code screen; -1 rubs out */
    if (ui.screen != JOIN) return;
    audio.blips++;
    if (d < 0) {
        if (net.at) net.at--;
        net.digit[net.at] = 0;
        return;
    }
    net.digit[net.at] = d % 10;
    if (net.at < 2) net.at++;
    else net_join();
}

void net_ready(int code, int slot) {
    if (net.state != NET_CONNECTING || !between(slot, 0, PLAYERS - 1)) return;
    memset(net.f, 0, sizeof net.f);
    memset(net.news, 0, sizeof net.news);
    net.code = code;
    net.me = slot;
    for (int i = 0; i < PLAYERS; i++) net.f[i].ping = -1;
    net.host = -1;
    net.state = NET_LOBBY;
}

void net_failed(int notice) {
    if (!net.state) return;
    if (notice == NAME_TAKEN) {
        net_leave(NAMES, 0);
        net.taken = 1;
        return;
    }
    net_leave(NOTICE, 0);
    net.back = net.open || net.hosting || notice > 3 ? FRIENDS : JOIN;
    net.back_row = left_row();
    net.notice = between(notice, 1, NNOTICES - 1) ? notice : 5;
    net.at = 0;
}

/* The host has started: join in, next to whoever is there already. */
void net_go(double at) {
    if (net.state != NET_LOBBY || net.hosting) return;
    net_start();
    if (!(at >= 0 && at < 1e9)) at = 0;
    g.pos = (int64_t)(at * 256) + net.me * 20 * 256;
    net.last_pos = g.pos / 256.0;
}

int net_playing(void) { return net_on(); }

/* Into the freeroam, or into another seat of it when its host has changed. */
void net_enter(int slot, double at) {
    if (!net.open || !between(slot, 0, CROWD - 1)) return;
    const int fresh = net.state == NET_CONNECTING;
    if (!fresh && !net_on()) return;
    if (fresh || slot != net.me) memset(net.f, 0, sizeof net.f);
    net.me = slot;
    net.f[slot].ping = -1;
    if (!fresh) return;
    memset(net.news, 0, sizeof net.news);
    net_start();
    if (!(at >= 0 && at < 1e9)) at = 0;
    g.pos = (int64_t)(at * 256);
    net.last_pos = g.pos / 256.0;
}

/* Who hosts a private game now. */
void net_host(int i) {
    if (!between(i, 0, PLAYERS - 1) || i == net.host) return;
    const int first = net.host < 0;
    net.host = i;
    net.hosting = i == net.me;
    if (!first) tell(i, "IS THE HOST NOW");
}

void net_lead(int on) { net.hosting = on != 0; } /* the freeroam's host sets the clock */

void net_join_code(int code) { /* from the list of friends */
    if (ui.screen != PALS || !between(code, 0, 999)) return;
    net.digit[0] = code / 100;
    net.digit[1] = code / 10 % 10;
    net.digit[2] = code % 10;
    net_join();
}

void net_pals_done(int roam) {
    if (ui.screen != PALS) return;
    if (roam) net_join_open();
    else go_to(FRIENDS, F_LIST);
}

void net_pal(int i, int state) {
    if (!between(i, 0, PLAYERS - 1) || net.f[i].pal == state) return;
    net.f[i].pal = state;
    if (state == PAL_ASKS) tell(i, "ADDED YOU");
    if (state == PAL_FRIEND && ui.screen == LOBBY && net.f[i].name[0]) tell(i, "IS YOUR FRIEND");
}

/* Removed from a game, with this long to wait before coming back. */
void net_cooldown(int ms) {
    if (net.state) net_leave(COOLDOWN, 0);
    net.wait = ms;
}

void net_wait(int ms) { net.wait = ms; } /* kept up to date on every page */

static Friend sent;
/* Called once per message sent. */
double net_mine(int field) {
    switch (field) {
    case 0:
        sent = (Friend){ .used = 1, .who = ui.who, .speed = g.speed, .phase = g.phase, .height = g.height,
                         .rise = g.rise, .moving = net.f[net.me].moving, .pos = g.pos / 256.0 };
        return sent.who;
    case 1: return sent.pos;
    case 2: return sent.speed;
    case 3: return sent.phase;
    case 4: return sent.height;
    case 5: return sent.rise;
    case 6: return sent.moving;
    }
    return 0;
}

static float limited(double v, float lo, float hi) { /* also turns NaN into lo */
    return v >= lo ? v <= hi ? (float)v : hi : lo;
}

/* News from another browser, so nothing in it is taken on trust. */
void net_friend(int i, int used, int who, double pos, double speed, double phase,
                double height, double rise, double moving) {
    if (!between(i, 0, CROWD - 1) || i == net.me || !net.state) return;
    Friend *f = &net.f[i];
    if (!used) {
        if (f->used) tell_left(i);
        f->used = 0;
        f->pal = PAL_NONE;
        if (net.kick == i) net.sure = 0; /* the next one in that seat is someone else */
        return;
    }
    pos = pos >= -1e6 && pos < 1e9 ? pos : 0;
    double off = pos - f->pos;
    if (!f->used || fabs(off) > 90) f->pos = pos;
    else f->pos += off * .35; /* ease over small differences */
    f->used = 1;
    f->who = between(who, 0, NCHARS - 1) ? who : STICKMAN;
    f->facing = 1;
    f->speed = limited(speed, 0, RUN_SPEED);
    f->phase = limited(phase, 0, .999f);
    f->height = limited(height, 0, 18);
    f->rise = limited(rise, -4, 4);
    f->moving = limited(moving, 0, 3);
}

double net_world(int field) { return field ? g.time : g.anim; }

void net_set_world(double anim, double time) {
    if (!net_on() || net.hosting) return;
    if (anim >= 0 && anim < 4e9) {
        double off = anim - g.anim;
        if (fabs(off) > 20) g.anim = (unsigned)anim;
        else if (fabs(off) > 3) g.anim += off > 0 ? 1 : -1;
    }
    time = limited(time, 0, .9999f);
    if (fabs(time - g.time) > .002) g.time = (float)time;
}
#endif
