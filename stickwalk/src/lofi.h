/* StickWalk - the browser version's music: a calm lo-fi piece written for this
 * game. Electric piano, bass, soft drums and vinyl crackle, 72 bpm, 32 bars.
 * Included by audio.c, which owns rnd(). */

#define LOFI_STEP (AUDIO_RATE * 60 / 72 / 4) /* a sixteenth note */
#define LOFI_BARS 32
#define KEYS 20
#define ECHO (LOFI_STEP * 3)

/* Bass note, then the four notes of the right hand. */
enum { FM9, EM7, DM9, CM9, AM9, GSUS, FM6 };
static const uint8_t lofi_chord[][5] = {
    [FM9] = { 41, 57, 60, 64, 67 }, [EM7] = { 40, 55, 59, 62, 64 },
    [DM9] = { 38, 53, 57, 60, 64 }, [CM9] = { 36, 52, 55, 59, 62 },
    [AM9] = { 45, 55, 59, 60, 64 }, [GSUS] = { 43, 53, 57, 60, 64 },
    [FM6] = { 41, 56, 60, 62, 65 } };
static const uint8_t lofi_bars[2][8] = {
    { FM9, EM7, DM9, CM9, FM9, EM7, AM9, GSUS },
    { AM9, FM9, DM9, GSUS, AM9, EM7, FM9, FM6 } };

/* The tune, by sixteenths; 0 rests. */
static const uint8_t lofi_tune[2][8][16] = {
    { { [4] = 76, [6] = 79, [10] = 76 }, { [2] = 74, [8] = 71 },
      { [4] = 72, [6] = 74, [10] = 76, [14] = 72 }, { [4] = 74, [8] = 67 },
      { [4] = 76, [6] = 79, [10] = 81 }, { [2] = 79, [8] = 74 },
      { [4] = 76, [6] = 72, [10] = 71 }, { [4] = 69, [10] = 67 } },
    { { [0] = 84, [6] = 83, [10] = 79 }, { [4] = 81, [10] = 76 },
      { [0] = 77, [4] = 76, [8] = 74, [12] = 72 }, { [4] = 74 },
      { [0] = 76, [6] = 79, [10] = 83 }, { [4] = 79, [10] = 76 },
      { [2] = 72, [6] = 74, [10] = 76 }, { [4] = 77, [8] = 72, [12] = 68 } } };

static struct {
    struct { float phase, inc, env, bright, fade; int wait; } key[KEYS];
    int next_key, at, step;
    float bass, bass_inc, bass_env, bass_hold;
    float kick, kick_env, snare_env, snare, hat_env, hat_lp, noise_lp, duck;
    float echo[2][ECHO], low[2], rumble, pop, hiss, wow, pan;
} lofi;
static float lofi_sine[1025];

static float lofi_sin(float turns) { /* turns: 0..1 is a full circle */
    float p = (turns - floorf(turns)) * 1024;
    int i = (int)p;
    if (i > 1023) i = 1023;
    return lofi_sine[i] + (lofi_sine[i + 1] - lofi_sine[i]) * (p - i);
}

static float lofi_hz(int note) { return 440 * powf(2, (note - 69) / 12.0f) / AUDIO_RATE; }

static void lofi_key(int note, float loud, float seconds, int wait) {
    int i = lofi.next_key;
    lofi.next_key = (i + 1) % KEYS;
    lofi.key[i].inc = lofi_hz(note);
    lofi.key[i].phase = 0;
    lofi.key[i].env = loud;
    lofi.key[i].bright = loud;
    lofi.key[i].fade = expf(-1 / (seconds * AUDIO_RATE));
    lofi.key[i].wait = wait;
}

static void lofi_sequence(void) { /* called on each sixteenth */
    const int bar = lofi.step / 16, s = lofi.step % 16, part = bar / 8, in = bar % 8;
    const int second = part == 2;            /* the middle part has its own chords */
    const uint8_t *c = lofi_chord[lofi_bars[second][in]];
    const int drums = !(part == 0 && in < 2) && !(part == 3 && in > 5); /* in and out gently */
    const int tune = part == 1 || part == 2 || (part == 3 && in < 4);
    const float human = .85f + (rnd() & 255) / 1000.0f;

    if (s == 0 || (s == 10 && (in & 1)))
        for (int i = 1; i < 5; i++) /* rolled, like a relaxed hand */
            lofi_key(c[i], (s ? .09f : .15f) * human, 1.5f, (i - 1) * 620);
    if (tune && lofi_tune[second][in][s]) lofi_key(lofi_tune[second][in][s], .2f * human, .9f, rnd() & 511);

    if (s == 0 || s == 7 || s == 10) {
        lofi.bass_inc = lofi_hz(s == 7 ? c[0] + 7 : c[0]);
        lofi.bass_hold = s ? .2f : .28f;
    }
    if (drums) {
        if (s == 0 || s == 10 || (s == 7 && (in & 1))) { lofi.kick = 0; lofi.kick_env = s == 7 ? .6f : 1; }
        if (s == 4 || s == 12) lofi.snare_env = .8f * human;
        if (s % 2 == 0 || (s == 15 && in == 3)) lofi.hat_env = (s % 4 == 2 ? .5f : .28f) * human;
    }
    lofi.step = (lofi.step + 1) % (LOFI_BARS * 16);
}

/* One stereo sample, about -1 to 1. */
static void lofi_sample(float *left, float *right) {
    if (lofi_sine[256] == 0) for (int i = 0; i <= 1024; i++) lofi_sine[i] = sinf(i * 6.2831853f / 1024);
    if (lofi.at == 0) lofi_sequence();
    /* Swing: every other sixteenth comes late. */
    if (++lofi.at >= (lofi.step & 1 ? LOFI_STEP * 116 / 100 : LOFI_STEP * 84 / 100)) lofi.at = 0;

    lofi.wow += .45f / AUDIO_RATE; /* a slightly worn tape */
    if (lofi.wow >= 1) lofi.wow -= 1;
    lofi.pan += .9f / AUDIO_RATE;
    if (lofi.pan >= 1) lofi.pan -= 1;
    const float bend = 1 + .0016f * lofi_sin(lofi.wow);

    float keys = 0;
    for (int i = 0; i < KEYS; i++) {
        if (lofi.key[i].env < .0004f) continue;
        if (lofi.key[i].wait) { lofi.key[i].wait--; continue; }
        lofi.key[i].phase += lofi.key[i].inc * bend;
        if (lofi.key[i].phase >= 1) lofi.key[i].phase -= 1;
        const float p = lofi.key[i].phase;
        keys += lofi.key[i].env * lofi_sin(p + .16f * lofi_sin(p) + lofi.key[i].bright * .35f * lofi_sin(p * 4));
        lofi.key[i].env *= lofi.key[i].fade;
        lofi.key[i].bright *= .99985f;
    }

    lofi.rumble += (keys - lofi.rumble) * .006f; /* keeps the deep end for the bass */
    keys -= lofi.rumble;

    lofi.bass_env += (lofi.bass_hold - lofi.bass_env) * .004f;
    lofi.bass_hold *= .99994f;
    lofi.bass += lofi.bass_inc * bend;
    if (lofi.bass >= 1) lofi.bass -= 1;
    const float b = lofi.bass_env * (lofi_sin(lofi.bass) + .18f * lofi_sin(lofi.bass * 2));

    const float noise = (float)(rnd() & 65535) / 32768 - 1;
    lofi.kick += (42 + 75 * lofi.kick_env * lofi.kick_env) / AUDIO_RATE;
    if (lofi.kick >= 1) lofi.kick -= 1;
    lofi.kick_env *= .99982f;
    lofi.snare += 176.0f / AUDIO_RATE;
    if (lofi.snare >= 1) lofi.snare -= 1;
    lofi.snare_env *= .99965f;
    lofi.hat_env *= .9985f;
    lofi.noise_lp += (noise - lofi.noise_lp) * .32f;
    lofi.hat_lp += (noise - lofi.hat_lp) * .55f;
    const float drums = .34f * lofi.kick_env * lofi_sin(lofi.kick)
        + lofi.snare_env * (.13f * lofi.noise_lp + .07f * lofi.snare_env * lofi_sin(lofi.snare))
        + .05f * lofi.hat_env * (noise - lofi.hat_lp);

    if ((rnd() & 16383) < 3) lofi.pop = ((rnd() & 255) / 255.0f - .5f) * .16f; /* crackle */
    lofi.pop *= .93f;
    lofi.hiss += (noise - lofi.hiss) * .12f;

    const float dip = 1 - .22f * lofi.kick_env; /* the chords breathe with the drum */
    const float sway = .16f * lofi_sin(lofi.pan);
    static int e;
    float *out[2] = { left, right };
    const float dry[2] = { keys * dip * (1 + sway), keys * dip * (1 - sway) };
    const float back[2] = { lofi.echo[1][e], lofi.echo[0][e] }; /* echoes cross over */
    for (int ch = 0; ch < 2; ch++) {
        lofi.echo[ch][e] = dry[ch] * .22f + back[ch] * .32f;
        const float mix = dry[ch] + back[ch] + b * .9f * dip + drums;
        lofi.low[ch] += (mix - lofi.low[ch]) * .42f; /* soft on top, like an old radio */
        const float x = lofi.low[ch] + lofi.pop + lofi.hiss * .007f;
        *out[ch] = x / (1 + .35f * fabsf(x)); /* warm, and never harsh */
    }
    e = (e + 1) % ECHO;
}
