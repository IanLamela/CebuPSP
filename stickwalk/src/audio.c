/* StickWalk - all sound is synthesised here; there are no audio files. */
#include <math.h>
#include "audio.h"

AudioState audio = { .music = 1 };

#ifndef WEB
#define EIGHTH (AUDIO_RATE * 60 / 104 / 2) /* eighth note at 104 bpm */
#define BARS 16

/* Root, third and fifth of each bar's chord (MIDI notes). */
static const uint8_t chords[BARS][3] = {
    { 48, 52, 55 }, { 43, 47, 50 }, { 45, 48, 52 }, { 41, 45, 48 },
    { 48, 52, 55 }, { 43, 47, 50 }, { 41, 45, 48 }, { 43, 47, 50 },
    { 45, 48, 52 }, { 40, 43, 47 }, { 41, 45, 48 }, { 48, 52, 55 },
    { 41, 45, 48 }, { 48, 52, 55 }, { 43, 47, 50 }, { 43, 47, 50 } };

/* One note per eighth; 0 lets the previous note ring. */
static const uint8_t melody[BARS][8] = {
    { 76, 0, 79, 0, 76, 74, 72, 0 }, { 74, 0, 71, 0, 67, 0, 0, 0 },
    { 72, 0, 76, 0, 72, 71, 69, 0 }, { 69, 0, 72, 0, 77, 0, 76, 0 },
    { 76, 0, 79, 0, 76, 74, 72, 0 }, { 74, 0, 79, 0, 74, 0, 0, 0 },
    { 72, 0, 69, 0, 72, 74, 77, 0 }, { 74, 0, 0, 0, 71, 0, 0, 0 },
    { 81, 0, 76, 0, 72, 0, 76, 0 }, { 79, 0, 76, 0, 71, 0, 0, 0 },
    { 77, 0, 72, 0, 69, 0, 72, 0 }, { 76, 0, 0, 0, 72, 0, 0, 0 },
    { 69, 72, 77, 0, 76, 0, 74, 0 }, { 72, 0, 76, 0, 79, 0, 0, 0 },
    { 74, 0, 76, 0, 74, 0, 71, 0 }, { 67, 0, 0, 0, 0, 0, 0, 0 } };

#endif

typedef struct { uint32_t phase, inc; int env; } Voice; /* env 0..65536 */

static uint32_t note_inc[128];
static Voice bird, jump, blip;
static int wind_lp, wind_lp2, rain_lp, boom_lp, boom_env;
static uint32_t gust;
static uint32_t rng = 0x1234567, cricket_phase, cricket_time, bird_wait;
static unsigned steps_seen, jumps_seen, blips_seen, thunders_seen;
#ifndef WEB
static Voice lead, arp, bass, thump;
static int tick, eighth, step_env, step_lp;
#endif
static int master, music_gain, bird_notes;

#define MUSIC_LEVEL 22000 /* of 32767; footsteps and voices stay clear */

static uint32_t hz(float f) { return (uint32_t)(f * (4294967296.0f / AUDIO_RATE)); }

static uint32_t rnd(void) {
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng;
}

static int triangle(uint32_t p) { /* -16384..16383 */
    int v = (int)(p >> 16);
    return (v < 32768 ? v : 65535 - v) - 16384;
}

static int pulse(uint32_t p, uint32_t width) { return p < width ? 8192 : -8192; }

static void strike(Voice *v, uint32_t inc) { v->inc = inc; v->env = 65536; }

static int decay(Voice *v, int shift) { /* returns level 0..256 */
    v->phase += v->inc;
    v->env -= (v->env >> shift) + (v->env > 0);
    return v->env >> 8;
}

void audio_init(void) {
    for (int i = 0; i < 128; i++) note_inc[i] = hz(440.0f * powf(2, (i - 69) / 12.0f));
    steps_seen = audio.steps;
    bird_wait = AUDIO_RATE * 2;
}

#ifndef WEB
static void sequence(void) { /* called once per eighth note */
    int bar = eighth >> 3, beat = eighth & 7;
    static const uint8_t pattern[8] = { 0, 1, 2, 1, 0, 1, 2, 1 };
    if (melody[bar][beat]) strike(&lead, note_inc[melody[bar][beat]]);
    strike(&arp, note_inc[chords[bar][pattern[beat]] + 12]);
    if (beat == 0 || beat == 4 || beat == 7) strike(&bass, note_inc[chords[bar][0]]);
    eighth = (eighth + 1) % (BARS * 8);
}

#endif

#ifdef WEB
#include "lofi.h"
#else
static int music_sample(int night) {
    if (tick == 0) sequence();
    if (++tick >= EIGHTH) tick = 0;
    int l = pulse(lead.phase, 0x80000000u) * decay(&lead, 14) >> 8;
    int a = pulse(arp.phase, 0x40000000u) * decay(&arp, 12) >> 8;
    int b = triangle(bass.phase) * decay(&bass, 13) >> 8;
    /* The tune steps back at night and leaves room for the crickets. */
    l = l * (256 - night * 5 / 8) >> 8;
    return (l * 5 >> 3) + (a * 2 >> 3) + (b * 5 >> 3);
}
#endif

#ifndef WEB
static int step_sample(void) {
    unsigned s = audio.steps;
    if (s != steps_seen) {
        steps_seen = s;
        step_env = audio.running ? 65536 : 46000;
        thump.phase = 0;
        thump.inc = hz(s & 1 ? 95 : 82); /* left and right feet differ */
        thump.env = step_env;
    }
    /* A crunch of filtered noise over a soft low thump. */
    int noise = (int)(rnd() & 32767) - 16384;
    step_lp += (noise - step_lp) >> 2;
    step_env -= (step_env >> 10) + (step_env > 0);
    int t = triangle(thump.phase) * decay(&thump, 11) >> 8;
    return (step_lp * (step_env >> 8) >> 8) + (t >> 1);
}
#endif

static int cricket_sample(void) {
    /* Three quick chirps, then a rest. */
    uint32_t t = cricket_time++ % (AUDIO_RATE * 4 / 5);
    cricket_phase += hz(4300) ;
    uint32_t slot = t / 1400;
    if (slot >= 6 || slot & 1) return 0;
    int p = t % 1400, ramp = p < 700 ? p : 1400 - p;
    return triangle(cricket_phase) * ramp / 700 / 7;
}

static int bird_sample(void) {
    if (bird_wait) bird_wait--;
    else if (bird_notes == 0) {
        bird_notes = 2 + rnd() % 3;
        bird_wait = 1;
    } else {
        strike(&bird, hz(2300 + rnd() % 900));
        bird_wait = --bird_notes ? AUDIO_RATE / 9 : AUDIO_RATE * (3 + rnd() % 6);
    }
    bird.inc += bird.inc >> 13; /* chirp upwards */
    if (bird.env < 600) { bird.env = 0; bird.inc = 0; }
    return triangle(bird.phase) * decay(&bird, 10) >> 11;
}

static int effect_sample(void) { /* jump, menu and weather */
    if (audio.jumps != jumps_seen) {
        jumps_seen = audio.jumps;
        strike(&jump, hz(260));
    }
    if (audio.blips != blips_seen) {
        blips_seen = audio.blips;
        strike(&blip, hz(880));
    }
    if (audio.thunders != thunders_seen) {
        thunders_seen = audio.thunders;
        boom_env = 65536;
    }
    jump.inc += jump.inc >> 13; /* rising whoop */
    int out = pulse(jump.phase, 0x80000000u) * decay(&jump, 11) >> 10;
    out += pulse(blip.phase, 0x80000000u) * decay(&blip, 9) >> 10;

    int noise = (int)(rnd() & 32767) - 16384;
    if (audio.wind) { /* low howl that swells and fades */
        gust += hz(0.23f);
        int swell = 160 + (triangle(gust) * 90 >> 14);
        wind_lp += (noise - wind_lp) >> 4;
        wind_lp2 += (wind_lp - wind_lp2) >> 4;
        out += (wind_lp2 * 3 * swell >> 8) * audio.wind >> 8;
    }
    if (audio.rain) { /* hiss: noise with the lows removed */
        rain_lp += (noise - rain_lp) >> 1;
        out += ((noise - rain_lp) * audio.rain >> 8) / 6;
    }
    if (boom_env > 300) {
        boom_lp += (noise - boom_lp) >> 6;
        boom_env -= boom_env >> 15 | 1;
        out += boom_lp * 4 * (boom_env >> 8) >> 8;
    }
    return out;
}

void audio_render(int16_t *out, int frames) {
    const int night = audio.night, want = audio.paused ? 0 : 4096;
    const int want_music = audio.music ? 4096 : 0;
    for (int i = 0; i < frames; i++) {
        /* Fade rather than cut, so pausing and muting never click. */
        master += (want > master) - (want < master);
        music_gain += (want_music > music_gain) - (want_music < music_gain);
        int l = 0, r = 0;
        if (master) {
            #ifdef WEB
            int mid = effect_sample(); /* no footsteps: the owner wants only the music */
#else
            int mid = step_sample() + effect_sample();
#endif
#ifdef WEB
            float ml = 0, mr = 0;
            if (music_gain) lofi_sample(&ml, &mr);
            const int sl = (int)(ml * MUSIC_LEVEL) * music_gain >> 12, sr = (int)(mr * MUSIC_LEVEL) * music_gain >> 12;
#else
            const int sl = 0, sr = 0;
            if (music_gain) mid += music_sample(night) * music_gain >> 12;
#endif
            int c = night > 128 && !audio.foul ? cricket_sample() * (night - 128) >> 7 : 0;
            int b = night < 64 && !audio.foul ? bird_sample() : 0;
            l = (mid + sl + c / 2 + b) * master >> 12;
            r = (mid + sr + c + b / 2) * master >> 12;
        } else {
            steps_seen = audio.steps;
            jumps_seen = audio.jumps;
            blips_seen = audio.blips;
            thunders_seen = audio.thunders;
        }
        if (l > 32767) l = 32767;
        if (l < -32768) l = -32768;
        if (r > 32767) r = 32767;
        if (r < -32768) r = -32768;
        *out++ = (int16_t)l;
        *out++ = (int16_t)r;
    }
}
