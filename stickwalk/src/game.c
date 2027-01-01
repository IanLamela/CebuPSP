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

#define GROUND 110        /* y of the line the stickman walks on */
#define PX_PER_M 16
#define SIGN_PX (50 * PX_PER_M) /* a distance sign every 50 m */
#define DAY_FRAMES (120 * 60)   /* a full day lasts two minutes */
#define WALK_SPEED 0.62f  /* pixels per frame */
#define RUN_SPEED 1.5f
#define PI 3.14159265f

#ifndef START_TIME
#define START_TIME 0.0f   /* 0 day, .42 sunset, .7 night, .92 dawn */
#endif

static struct {
    int64_t pos;   /* world position, 1/256 pixel */
    float speed;   /* signed, pixels per frame */
    float phase;   /* walk cycle, 0..1 */
    float time;    /* time of day, 0..1 */
    int facing, autowalk, paused;
    unsigned frame;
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

/* Smooth 1D noise, 0..1, with a feature every 2^shift pixels. */
static float noise(int x, int shift, uint32_t seed) {
    int cell = x >> shift;
    float f = (float)(x - (cell << shift)) / (float)(1 << shift);
    float a = (hash(cell, seed) & 1023) / 1023.0f;
    float b = (hash(cell + 1, seed) & 1023) / 1023.0f;
    f = f * f * (3 - 2 * f);
    return a + (b - a) * f;
}

static inline void px(int x, int y, uint16_t c) {
    if ((unsigned)x < VIEW_W && (unsigned)y < VIEW_H) fb[y * STRIDE + x] = c;
}

static void rect(int x, int y, int w, int h, uint16_t c) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) px(i, j, c);
}

static void disc(int cx, int cy, int r, uint16_t c) {
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r + r / 2) px(cx + x, cy + y, c);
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

static const uint32_t keys[3][NCOL] = {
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
};

static uint16_t pal[NCOL];
static float sky_top[3], sky_low[3];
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

static void update_palette(void) {
    static const struct { float t; int key; } stops[] = {
        { 0, 0 }, { .32f, 0 }, { .42f, 1 }, { .52f, 2 },
        { .82f, 2 }, { .92f, 1 }, { 1.0f, 0 }
    };
    int i = 0;
    while (i < 5 && g.time >= stops[i + 1].t) i++;
    float f = (g.time - stops[i].t) / (stops[i + 1].t - stops[i].t);
    int a = stops[i].key, b = stops[i + 1].key;
    for (int c = 0; c < NCOL; c++) {
        float o[3];
        mix(keys[a][c], keys[b][c], f, o);
        pal[c] = pack(o[0], o[1], o[2]);
    }
    mix(keys[a][SKY_TOP], keys[b][SKY_TOP], f, sky_top);
    mix(keys[a][SKY_LOW], keys[b][SKY_LOW], f, sky_low);
    night = (a == 2) * (1 - f) + (b == 2) * f;

    /* These switch instead of fading: halfway they would match the scenery. */
    uint32_t ink = keys[night > 0.35f ? 2 : 0][INK];
    uint32_t hud = keys[g.time > 0.37f && g.time < 0.96f ? 2 : 0][HUD];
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
                       space = { 3, { 0 } };
    if (c >= '0' && c <= '9') return &digits[c - '0'];
    if (c >= 'A' && c <= 'Z') return &letters[c - 'A'];
    return c == '-' ? &dash : c == ':' ? &colon : &space;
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
static void title(int cx, int y, const char *s, int scale) {
    uint16_t edge = pal[night > 0.35f ? SKY_TOP : INK];
    for (int dy = -1; dy <= 2; dy++)
        for (int dx = -1; dx <= 1; dx++) text_center(cx + dx, y + dy, s, scale, edge);
    text_center(cx, y, s, scale, pal[night > 0.35f ? HUD : SNOW]);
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
    for (int y = 0; y < GROUND; y++) {
        int level = y * bands * 16 / GROUND; /* band * 16 + dither amount */
        uint16_t pat[4];
        for (int x = 0; x < 4; x++)
            pat[x] = band[(level >> 4) + ((level & 15) > bayer[y & 3][x])];
        uint16_t *row = fb + y * STRIDE;
        for (int x = 0; x < VIEW_W; x++) row[x] = pat[x & 3];
    }

    if (night > 0.3f) {
        uint16_t bright = pack(255, 255, 240), dim = pack(120, 135, 190);
        for (int i = 0; i < 60; i++) {
            uint32_t h = hash(i, 90);
            int twinkle = ((g.frame >> 4) + h) % 23 == 0;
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
        disc(x, y, 9, pack(255, 226, 130));
        disc(x, y, 7, pack(255, 246, 190));
    } else {
        float a = (day - 0.56f) / 0.44f;
        int x = (int)(a * (VIEW_W + 30)) - 15;
        int y = 84 - (int)(sinf(a * PI) * 62);
        uint16_t crater = pack(190, 196, 220);
        disc(x, y, 7, pack(232, 236, 250));
        disc(x - 2, y - 2, 1, crater);
        disc(x + 3, y + 1, 1, crater);
        px(x - 1, y + 4, crater);
    }
}

static void draw_clouds(int cam) {
    int scroll = (cam >> 4) + (int)(g.frame >> 4);
    for (int c = (scroll >> 6) - 1; c <= (scroll + VIEW_W) >> 6; c++) {
        uint32_t h = hash(c, 7);
        if (h % 3 == 0) continue;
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
        column(x, top, GROUND, pal[MOUNT]);
        int snow = 54 + (int)(hash(w >> 1, 4) % 4);
        if (top < snow) column(x, top, snow, pal[SNOW]);
    }
}

static void draw_hills(int scroll) {
    for (int x = 0; x < VIEW_W; x++) {
        int w = x + scroll;
        int top = 96 - (int)(noise(w, 6, 11) * 16);
        /* A jagged row of tiny pines along the ridge. */
        int cell = w >> 3, in = w & 7;
        uint32_t h = hash(cell, 12);
        if (h % 4) {
            int ridge = 96 - (int)(noise(cell * 8 + 4, 6, 11) * 16);
            int d = in < 4 ? 3 - in : in - 4;
            column(x, ridge - 7 - (int)(h >> 8) % 4 + d * 3, GROUND, pal[HILL_TREE]);
        }
        column(x, top, GROUND, pal[HILL]);
    }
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
        if ((h >> 16) % 4 == 0) {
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

static float stride_for(float speed) { return 4.5f + speed * 3.0f; }

static void draw_stickman(int x) {
    float v = fabsf(g.speed);
    float move = v > WALK_SPEED ? 1 : v / WALK_SPEED;              /* 0..1 */
    float run = fmaxf(0, (v - WALK_SPEED) / (RUN_SPEED - WALK_SPEED));
    float stride = stride_for(v) * move, lift = (3 + 3 * run) * move;
    int f = g.facing;
    uint16_t ink = pal[INK];
    int floor_y = GROUND + 5;

    rect(x - 7, floor_y + 1, 15, 1, pal[DIRT_DARK]); /* shadow */
    rect(x - 5, floor_y + 2, 11, 1, pal[DIRT_DARK]);

    float bob = fabsf(sinf(g.phase * 2 * PI)) * (1 + run) * move;
    if (move < 0.05f) bob = (g.frame / 40) & 1 ? 0.6f : 0; /* breathing */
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
        if (move < 1) off += (i ? -2 : 2) * (1 - move); /* stand feet apart */
        float foot_x = x + f * off, foot_y = floor_y - up;
        limb(x, hip_y, foot_x, foot_y, 7, f, ink);
        px((int)floorf(foot_x + 0.5f) + (f > 0 ? 2 : -1),
           (int)floorf(foot_y + 0.5f), ink); /* toe */

        /* Each arm swings against its leg. */
        float swing = -off * 1.05f;
        limb(neck_x, neck_y + 2, neck_x + f * (swing + run * 2),
             neck_y + 11 - run * 4 - fabsf(swing) * 0.2f, 5, -f, ink);
    }
    line(x, hip_y, neck_x, neck_y, ink);
    int hx = (int)floorf(neck_x + 0.5f) + (f > 0 ? 1 : 0);
    int hy = (int)floorf(neck_y + 0.5f) - 4;
    disc(hx, hy, 4, ink);
    px(hx + f * 2, hy - 1, night > 0.35f ? pal[SKY_TOP] : pal[SNOW]); /* eye */
}

/* ---- public API ------------------------------------------------------- */

void game_init(void) {
    memset(&g, 0, sizeof g);
    g.facing = 1;
    g.autowalk = 1;
    g.time = START_TIME;
}

int game_paused(void) { return g.paused; }

void game_update(const Input *in) {
    if (in->triangle) audio.music = !audio.music;
    if (in->start) g.paused = !g.paused;
    audio.paused = g.paused;
    if (g.paused) return;
    if (in->cross) g.autowalk = !g.autowalk;

    g.frame++;
    g.time += 1.0f / DAY_FRAMES;
    if (g.time >= 1) g.time -= 1;

    /* The D-pad steers; with nothing held, auto-walk keeps heading right. */
    int dir = in->dir ? in->dir : g.autowalk;
    float target = dir * (in->run ? RUN_SPEED : WALK_SPEED);
    const float accel = 0.05f;
    if (g.speed < target) g.speed = fminf(g.speed + accel, target);
    else g.speed = fmaxf(g.speed - accel, target);

    if (g.speed > 0) g.facing = 1;
    if (g.speed < 0) g.facing = -1;
    g.pos += (int)(g.speed * 256);
    /* One foot lands as the cycle passes 0.5 and the other as it wraps. */
    int half = g.phase >= 0.5f;
    g.phase += fabsf(g.speed) / (4 * stride_for(fabsf(g.speed)));
    if (g.phase >= 1) g.phase -= 1;
    if (half != (g.phase >= 0.5f)) audio.steps++;
    audio.running = fabsf(g.speed) > WALK_SPEED + 0.1f;
}

void game_draw(uint16_t *canvas) {
    fb = canvas;
    const int man_x = VIEW_W / 2;
    int world = (int)(g.pos >> 8), cam = world - man_x;

    update_palette();
    audio.night = (int)(night * 256);
    draw_sky();
    draw_clouds(cam);
    draw_mountains(cam >> 3);
    draw_hills(cam >> 2);
    draw_trees(cam >> 1);
    draw_ground(cam);
    draw_signs(cam);
    draw_stickman(man_x);

    char buf[24];
    snprintf(buf, sizeof buf, "%dM", world / PX_PER_M);
    text(6, 6, buf, 2, pal[HUD]);

    if (g.paused) {
        title(man_x, 36, "PAUSED", 3);
    } else if (g.frame < 6 * 60) {
        title(man_x, 26, "STICKWALK", 4);
        text_center(man_x, 54, "D-PAD: WALK   R: RUN   X: AUTO-WALK", 1, pal[HUD]);
        text_center(man_x, 62, "TRIANGLE: MUSIC   START: PAUSE", 1, pal[HUD]);
    }
}
