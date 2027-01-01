/* StickWalk - game logic and pixel renderer.
 *
 * Nothing in the world is stored: every mountain, tree and pebble is derived
 * from a hash of its position, so the road never ends and never repeats, and
 * is the same when you walk back. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "game.h"
#include "audio.h"

#define HORIZON 97         /* hills cover everything from here to the road */
#define GROUND 110        /* y of the line the stickman walks on */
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

enum { CLEAR, SUNNY, FOGGY, SNOWY, SNOWSTORM, STORM, TORNADO, NWEATHER };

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

enum { PLAYING, MAIN_MENU, OPTIONS, CONTROLS, ABOUT };

static struct {
    int screen, row;
    int version;       /* shown on the About page */
    int held, repeat;  /* key repeat, shared by every menu */
    int cheats, fps;   /* options */
} ui;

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

enum { SKY_TOP, SKY_LOW, MOUNT, SNOW, HILL, HILL_TREE, LEAF, LEAF_LIT, TRUNK,
       GRASS, GRASS_LIT, DIRT, DIRT_DARK, CLOUD, WOOD, INK, HUD, NCOL };

static const uint32_t keys[4][NCOL] = {
    /* day */
    { 0x4AA3E8, 0xC4ECF5, 0x8FB0CC, 0xF2F8FC, 0x77B59A, 0x5A9C84, 0x3C8A4A,
      0x63B255, 0x6B4A35, 0x5DB34C, 0x8FD45F, 0xC99B62, 0xA97B4B, 0xFFFFFF,
      0xA87848, 0x1B1B24, 0x1B2A3C },
    /* sunset and dawn */
    { 0x5B4B8A, 0xFFB070, 0x9A6A92, 0xFFD2B8, 0x84587C, 0x6B4669, 0x5A5245,
      0x8F7448, 0x4D3038, 0x7F8144, 0xC4A450, 0xB57850, 0x8F5A42, 0xFFCFB0,
      0x8A5A40, 0x1E1420, 0xFFF0D8 },
    /* night */
    { 0x0B1030, 0x2C3C6C, 0x28335C, 0x5C6C98, 0x1E2A4C, 0x172140, 0x16304A,
      0x21445A, 0x1C2038, 0x1F4450, 0x30606A, 0x3E4260, 0x2F3350, 0x3A4878,
      0x4A4660, 0xE8ECFF, 0xE8ECFF },
    /* midnight */
    { 0x04061A, 0x151F45, 0x171E40, 0x414E78, 0x111938, 0x0C1430, 0x0C2036,
      0x153043, 0x12142A, 0x123038, 0x20484F, 0x2A2D46, 0x1E2138, 0x242F56,
      0x343149, 0xE8ECFF, 0xE8ECFF },
};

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
        [MOUNT] = .9f, [SNOW] = .9f, [HILL] = .75f, [HILL_TREE] = .7f,
        [LEAF] = .5f, [LEAF_LIT] = .5f, [TRUNK] = .35f, [GRASS] = .25f,
        [GRASS_LIT] = .25f, [DIRT] = .15f, [DIRT_DARK] = .15f, [CLOUD] = .6f,
        [WOOD] = .15f };
    static const float snow_on[NCOL] = {
        [MOUNT] = .6f, [HILL] = .75f, [HILL_TREE] = .3f, [LEAF] = .2f,
        [LEAF_LIT] = .9f, [GRASS] = .85f, [GRASS_LIT] = .6f, [DIRT] = .6f,
        [DIRT_DARK] = .4f };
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
    blend(col[GRASS], gold, .12f * wx.rays * (1 - night));
    blend(col[GRASS_LIT], gold, .25f * wx.rays * (1 - night));
    blend(col[LEAF_LIT], gold, .2f * wx.rays * (1 - night));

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
    for (int c = 0; c < NCOL; c++) pal[c] = pack3(col[c]);

    /* These switch instead of fading: halfway they would match the scenery. */
    uint32_t ink = keys[night > 0.35f ? 2 : 0][INK];
    uint32_t hud = keys[(g.time > 0.37f && g.time < 0.96f) || wx.dark > .4f ? 2 : 0][HUD];
    pal[INK] = pack(ink >> 16, ink >> 8 & 255, ink & 255);
    pal[HUD] = pack(hud >> 16, hud >> 8 & 255, hud & 255);
}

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

static void draw_mountains(int scroll) {
    for (int x = 0; x < VIEW_W; x++) {
        int w = x + scroll;
        float h = noise(w, 6, 1) * 50 + noise(w, 4, 2) * 14 + noise(w, 2, 3) * 3;
        int top = 92 - (int)h;
        column(x, top, HORIZON, pal[MOUNT]);
        int snow = 54 + (int)(hash(w >> 1, 4) % 4);
        if (top < snow) column(x, top, snow, pal[SNOW]);
    }
}

static void draw_hills(int scroll) {
    int last = scroll - 1000, ridge = 0;
    for (int x = 0; x < VIEW_W; x++) {
        int w = x + scroll;
        int top = 96 - (int)(noise(w, 6, 11) * 16);
        /* A jagged row of tiny pines along the ridge. */
        int cell = w >> 3, in = w & 7;
        uint32_t h = hash(cell, 12);
        if (h % 4) {
            if (cell != last) ridge = 96 - (int)(noise(cell * 8 + 4, 6, 11) * 16);
            last = cell;
            int d = in < 4 ? 3 - in : in - 4;
            column(x, ridge - 7 - (int)(h >> 8) % 4 + d * 3, top, pal[HILL_TREE]);
        }
        column(x, top, HORIZON, pal[HILL]);
    }
    rect(0, HORIZON, VIEW_W, GROUND - HORIZON, pal[HILL]);
}

static void draw_tree(int x, uint32_t h) {
    int base = GROUND - 3;
    if (h & 1) { /* pine */
        int tall = 30 + (h >> 4) % 14;
        rect(x - 1, base - 6, 3, 6, pal[TRUNK]);
        for (int i = 0; i < tall; i++) {
            int w = i * 9 / tall + i % 7 / 2;
            int y = base - 5 - tall + i;
            rect(x - w, y, w * 2 + 1, 1, pal[LEAF]);
            rect(x - w, y, w / 2 + 1, 1, pal[LEAF_LIT]);
        }
    } else { /* round */
        int r = 8 + (h >> 4) % 4, y = base - 16 - r / 2;
        rect(x - 1, y, 3, base - y, pal[TRUNK]);
        disc(x - r / 2 - 1, y, r - 3, pal[LEAF]);
        disc(x + r / 2 + 1, y + 1, r - 3, pal[LEAF]);
        disc(x, y - r / 2, r - 1, pal[LEAF]);
        disc(x - 3, y - r / 2 - 2, r / 2 - 1, pal[LEAF_LIT]);
        disc(x - r / 2 - 3, y - 1, 2, pal[LEAF_LIT]);
    }
}

static void draw_trees(int scroll) {
    for (int c = (scroll >> 5) - 1; c <= (scroll + VIEW_W + 16) >> 5; c++) {
        uint32_t h = hash(c, 21);
        if ((h >> 24) % 5 < 2) continue; /* leave clearings */
        draw_tree(c * 32 - scroll + (h >> 8) % 20, h);
    }
}

static void draw_ground(int cam) {
    rect(0, GROUND - 4, VIEW_W, 4, pal[GRASS]);
    rect(0, GROUND, VIEW_W, 13, pal[DIRT]);
    rect(0, GROUND + 12, VIEW_W, 1, pal[DIRT_DARK]);
    rect(0, GROUND + 13, VIEW_W, VIEW_H - GROUND - 13, pal[GRASS]);

    for (int x = 0; x < VIEW_W; x++) {
        uint32_t h = hash(x + cam, 31);
        /* Ragged grass edges either side of the road. */
        if (h & 1) px(x, GROUND - 5, pal[GRASS]);
        if (h % 7 == 0) column(x, GROUND - 7, GROUND - 4, pal[GRASS_LIT]);
        if (h & 2) px(x, GROUND, pal[GRASS]);
        if (h & 4) px(x, GROUND + 12, pal[GRASS]);
        if (h >> 8 & 1) px(x, GROUND + 13, pal[GRASS_LIT]);
        if ((h >> 10) % 9 == 0) column(x, GROUND + 16 + (h >> 16) % 7,
                                       GROUND + 18 + (h >> 16) % 7, pal[GRASS_LIT]);
    }
    for (int c = (cam >> 4) - 1; c <= (cam + VIEW_W) >> 4; c++) {
        uint32_t h = hash(c, 32);
        int x = c * 16 - cam + (h >> 4) % 12;
        /* pebbles */
        rect(x, GROUND + 3 + (h >> 8) % 7, 1 + (h >> 12) % 3, 1, pal[DIRT_DARK]);
        /* flowers, glowing a little at night */
        if ((h >> 16) % 4 == 0 && wx.white < .5f) {
            static const uint8_t rgb[3][3] = {
                { 255, 110, 130 }, { 255, 225, 90 }, { 245, 245, 255 } };
            const uint8_t *k = rgb[(h >> 20) % 3];
            float d = 1 - 0.45f * night;
            uint16_t f = pack(k[0] * d, k[1] * d, k[2] * d);
            int y = GROUND + 17 + (h >> 22) % 5;
            px(x, y - 1, f); px(x, y + 1, f); px(x - 1, y, f); px(x + 1, y, f);
            px(x, y, pal[TRUNK]);
        }
    }
}

static int floor_div(int a, int b) { return a / b - (a % b < 0); }

static void draw_signs(int cam) {
    int first = floor_div(cam - 20, SIGN_PX);
    for (int s = first; s * SIGN_PX < cam + VIEW_W + 20; s++) {
        int x = s * SIGN_PX - cam;
        char label[16];
        if (s) snprintf(label, sizeof label, "%dM", s * (SIGN_PX / PX_PER_M));
        else strcpy(label, "GO");
        int w = text_width(label) + 6;
        rect(x - 1, GROUND - 16, 2, 15, pal[TRUNK]);
        rect(x - w / 2 - 1, GROUND - 26, w + 2, 11, pal[TRUNK]);
        rect(x - w / 2, GROUND - 25, w, 9, pal[WOOD]);
        text_center(x, GROUND - 23, label, 1, pal[TRUNK]);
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
            disc(c + s, base - 1 - i % 3, 2 + i % 2, i & 1 ? pal[DIRT_DARK] : storm_lit);
        }
        for (int i = 0; i < 16; i++) { /* debris circling the foot */
            float a = g.anim * (.08f + i % 4 * .015f) + i * 2.1f;
            int r = 10 + i % 5 * 4;
            px(c + (int)(wave(a + PI / 2) * r), base - 4 - i * 2 + (int)(wave(a) * 3), pal[TRUNK]);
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
    int drops = (int)(wx.rain * 65);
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

/* ---- the stickman ----------------------------------------------------- */

/* Two-bone limb: finds the middle joint and draws both halves. */
static void limb(float x0, float y0, float x1, float y1, float len, int bend,
                 uint16_t c) {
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
    line(mx, my, x1, y1, c);
}

/* Legs only reach so far; beyond that he takes faster steps instead. */
static float stride_for(float speed) { return fminf(4.5f + speed * 3.0f, 9.5f); }

static void draw_stickman(int x) {
    float v = fabsf(g.speed);
    float move = v > WALK_SPEED ? 1 : v / WALK_SPEED;              /* 0..1 */
    float run = clamp01((v - WALK_SPEED) / (RUN_SPEED - WALK_SPEED));
    int air = g.height > 0;
    float stride = stride_for(v) * move, lift = (3 + 3 * run) * move;
    int f = g.facing;
    uint16_t ink = pal[INK];
    int floor_y = GROUND + 5;

    int shade = 7 - (int)(g.height / 14); /* shadow shrinks as he rises */
    rect(x - shade, floor_y + 1, shade * 2 + 1, 1, pal[DIRT_DARK]);
    rect(x - shade + 2, floor_y + 2, shade * 2 - 3, 1, pal[DIRT_DARK]);
    floor_y -= (int)(g.height + 0.5f);

    float bob = fabsf(sinf(g.phase * 2 * PI)) * (1 + run) * move;
    if (move < 0.05f) bob = (g.frame / 40) & 1 ? 0.6f : 0; /* breathing */
    if (air) bob = 0;
    float hip_y = floor_y - 12 + run - bob;
    float neck_x = x + f * (run * 3 + move), neck_y = hip_y - 10;

    for (int i = 0; i < 2; i++) {
        /* Planted feet slide back at exactly ground speed, then swing over. */
        float p = g.phase + i * 0.5f, off, up = 0;
        p -= floorf(p);
        if (p < 0.5f) off = stride * (1 - 4 * p);
        else {
            float s = (p - 0.5f) * 2;
            off = stride * (2 * s - 1);
            up = sinf(s * PI) * lift;
        }
        if (air) { /* legs split, knees up on the way up */
            off = i ? -5 : 6;
            up = (i ? 1 : 4) + (g.rise > 0 ? 2 : 0);
        } else if (move < 1) off += (i ? -2 : 2) * (1 - move); /* stand feet apart */
        float foot_x = x + f * off, foot_y = floor_y - up;
        limb(x, hip_y, foot_x, foot_y, 7, f, ink);
        px((int)floorf(foot_x + 0.5f) + (f > 0 ? 2 : -1),
           (int)floorf(foot_y + 0.5f), ink); /* toe */

        /* Each arm swings against its leg. */
        float swing = -off * 1.05f;
        if (air) /* arms thrown up and out */
            limb(neck_x, neck_y + 2, neck_x + (i ? -7 : 7),
                 neck_y - (g.rise > 0 ? 3 : 0), 5, i ? 1 : -1, ink);
        else limb(neck_x, neck_y + 2, neck_x + f * (swing + run * 2),
             neck_y + 11 - run * 4 - fabsf(swing) * 0.2f, 5, -f, ink);
    }
    line(x, hip_y, neck_x, neck_y, ink);
    int hx = (int)floorf(neck_x + 0.5f) + (f > 0 ? 1 : 0);
    int hy = (int)floorf(neck_y + 0.5f) - 4;
    disc(hx, hy, 4, ink);
    px(hx + f * 2, hy - 1, night > 0.35f ? pal[SKY_TOP] : pal[SNOW]); /* eye */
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

/* A name on the left and, if it has one, its value between arrows. */
static void menu_row(int x, int y, int w, const char *name, const char *val, int on) {
    if (on) rect(x + 2, y - 2, w - 4, 9, pack(58, 64, 110));
    text(x + 5, y, name, 1, on ? GOLD : DIM);
    if (!*val) return;
    text_center(x + w - 30, y, val, 1, on ? EDGE : DIM);
    if (on) {
        text(x + w - 56, y, "<", 1, GOLD);
        text(x + w - 7, y, ">", 1, GOLD);
    }
}

static void draw_menu(void) {
    static const char *const names[NROWS] = {
        "SPEED", "JUMP", "DAY CYCLE", "TIME", "WEATHER", "SHOW FPS",
        "RESET ALL", "CLOSE" };
    static const char *const sky[NWEATHER] = {
        "CLEAR", "SUNNY", "FOGGY", "SNOW", "SNOWSTORM", "STORM", "TORNADO" };
    const int x = 4, y = 20, w = 104, h = 101;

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
    }
    text_center(x + w / 2, y + h - 7, mod.row >= M_RESET ? "X: SELECT" : "LEFT-RIGHT: CHANGE", 1, DIM);
}

/* ---- main menu -------------------------------------------------------- */

enum { O_CHEATS, O_RATE, O_SHOW, O_CONTROLS, O_BACK, NOPTIONS };

static const struct { const char *name, *changes[7]; } versions[] = {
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

static void ui_update(const Input *in) {
    int step;
    switch (ui.screen) {
    case MAIN_MENU:
        navigate(in, &ui.row, 3);
        if (!in->cross && !in->start) break;
        if (ui.row == 0) {
            new_walk();
            go_to(PLAYING, 0);
        } else go_to(ui.row == 1 ? OPTIONS : ABOUT, 0);
        break;
    case OPTIONS:
        step = navigate(in, &ui.row, NOPTIONS);
        if (step) option_change(step);
        if (in->circle || (in->cross && ui.row == O_BACK)) go_to(MAIN_MENU, 1);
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
        if (in->circle || in->cross) go_to(MAIN_MENU, 2);
        break;
    }
}

static void draw_ui(void) {
    const int x = 24, y = 10, w = 192, h = 116, mid = VIEW_W / 2;
    if (ui.screen == MAIN_MENU) {
        static const char *const items[3] = { "PLAY", "OPTIONS", "ABOUT" };
        title(mid, 14, "STICKWALK", 4);
        for (int i = 0; i < 3; i++)
            outlined(mid, 43 + i * 13, items[i], 2, i == ui.row ? GOLD : EDGE);
        int half = text_width(items[ui.row]) + 8, ry = 43 + ui.row * 13;
        outlined(mid - half, ry, ">", 2, GOLD);
        outlined(mid + half, ry, "<", 2, GOLD);
        outlined(mid, 127, "UP-DOWN: CHOOSE   X: SELECT", 1, EDGE);
        text(VIEW_W - 5 - text_width("V" GAME_VERSION), 6, "V" GAME_VERSION, 1, pal[HUD]);
    } else if (ui.screen == OPTIONS) {
        static const char *const names[NOPTIONS] = {
            "CHEATS", "FRAME RATE", "SHOW FPS", "CONTROLS GUIDE", "BACK" };
        static const char *const help[NOPTIONS] = {
            "ALLOW THE MOD MENU, L+UP WHILE PLAYING",
            "60 IS SMOOTHER, 30 IS LESS WORK FOR THE PSP",
            "FRAME RATE AS A NUMBER OR LIVE GRAPH",
            "SEE WHAT EVERY BUTTON DOES", "RETURN TO THE MAIN MENU" };
        const char *val[NOPTIONS] = { ui.cheats ? "ALLOWED" : "OFF",
            ui.fps == 60 ? "60 FPS" : "30 FPS", fps_names[mod.show_fps], "", "" };
        panel(x, y, w, h, "OPTIONS");
        for (int i = 0; i < NOPTIONS; i++)
            menu_row(x, y + 20 + i * 12, w, names[i], val[i], i == ui.row);
        text_center(mid, y + 88, help[ui.row], 1, EDGE);
        text_center(mid, y + h - 9, ui.row >= O_CONTROLS ? "X: SELECT   O: BACK"
                    : "LEFT-RIGHT: CHANGE   O: BACK", 1, DIM);
    } else if (ui.screen == CONTROLS) {
        static const char *const keys[][2] = {
            { "D-PAD OR ANALOG", "WALK LEFT, RIGHT" }, { "R OR SQUARE", "RUN, HOLD" },
            { "X", "JUMP" }, { "O", "AUTO-WALK ON, OFF" },
            { "L+UP", "MOD MENU, IF ALLOWED" }, { "TRIANGLE", "MUSIC ON, OFF" },
            { "START", "PAUSE" }, { "START, THEN O", "MAIN MENU" },
            { "HOME", "QUIT THE GAME" } };
        panel(x, y, w, h, "CONTROLS");
        for (int i = 0; i < 9; i++) {
            text(x + 12, y + 18 + i * 9, keys[i][0], 1, GOLD);
            text(x + 92, y + 18 + i * 9, keys[i][1], 1, EDGE);
        }
        text_center(mid, y + h - 9, "O: BACK", 1, DIM);
    } else if (ui.screen == ABOUT) {
        panel(x, y, w, h, "ABOUT STICKWALK");
        text_center(mid, y + 17, "MADE BY IANLAMELA", 1, GOLD);
        text_center(mid, y + 25, "GITHUB.COM/IANLAMELA/CEBUPSP", 1, EDGE);
        rect(x + 8, y + 34, w - 16, 1, DIM);
        text_center(mid, y + 40, versions[ui.version].name, 1, GOLD);
        text(mid - 40, y + 40, "<", 1, GOLD);
        text(mid + 38, y + 40, ">", 1, GOLD);
        for (int i = 0; i < 7 && versions[ui.version].changes[i]; i++) {
            text(x + 9, y + 51 + i * 9, "-", 1, DIM);
            text(x + 16, y + 51 + i * 9, versions[ui.version].changes[i], 1, EDGE);
        }
        text_center(mid, y + h - 9, "LEFT-RIGHT: OTHER VERSIONS   O: BACK", 1, DIM);
    }
}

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
    if (wx.rain > .9f && --g.next_bolt <= 0) {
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

    if (in->start) g.paused = !g.paused;
    if (g.paused && in->circle) {
        new_walk();
        go_to(MAIN_MENU, 0);
    }
    audio.paused = g.paused;
    if (g.paused || (!playing) != (ui.screen != PLAYING)) return;
    if (in->circle) g.autowalk = !g.autowalk;

    g.frame++;
    update_weather();
    if (!mod.freeze) g.time += 1.0f / DAY_FRAMES;
    if (g.time >= 1) g.time -= 1;

    /* The D-pad steers; with nothing held, auto-walk keeps heading right. */
    int dir = in->dir ? in->dir : g.autowalk;
    const int fast = playing ? mod.speed : 1;
    float target = dir * (in->run ? RUN_SPEED : WALK_SPEED) * fast;
    const float accel = 0.05f * fast;
    if (g.speed < target) g.speed = fminf(g.speed + accel, target);
    else g.speed = fmaxf(g.speed - accel, target);

    if (g.speed > 0) g.facing = 1;
    if (g.speed < 0) g.facing = -1;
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
    const int x = 152, y = 4, w = HISTORY + 4, top = y + 11, tall = 32;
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
    const int man_x = VIEW_W / 2;
    int world = (int)(g.pos >> 8), cam = world - man_x;

    update_palette();
    audio.night = (int)(night * 256);
    draw_sky();
    draw_clouds(cam);
    draw_overcast(cam >> 4);
    draw_bolt();
    draw_mountains(cam >> 3);
    draw_hills(cam >> 2);
    draw_tornado();
    draw_trees(cam >> 1);
    draw_ground(cam);
    draw_signs(cam);
    draw_fog(cam);
    draw_stickman(man_x);
    draw_falling(cam);

    if (ui.screen != PLAYING) {
        draw_ui();
        return;
    }
    char buf[24];
    snprintf(buf, sizeof buf, "%dM", world / PX_PER_M);
    text(6, 6, buf, 2, pal[HUD]);

    if (mod.show_fps == FPS_GRAPH) {
        draw_graph();
    } else if (mod.show_fps == FPS_NUMBER) {
        snprintf(buf, sizeof buf, "%d FPS", perf.fps);
        text_right(6, buf);
        snprintf(buf, sizeof buf, "LOAD %d%%", perf.load);
        text_right(13, buf);
    }
    if (mod.open) {
        draw_menu();
    } else if (g.paused) {
        title(man_x, 36, "PAUSED", 3);
        outlined(man_x, 60, "START: RESUME   O: MAIN MENU", 1, EDGE);
    } else if (g.frame < 5 * 60) { /* a reminder as the walk begins */
        outlined(man_x, 124, ui.cheats ? "X: JUMP   R: RUN   L+UP: MOD MENU   START: PAUSE"
                 : "X: JUMP   R: RUN   START: PAUSE", 1, EDGE);
    }
}
