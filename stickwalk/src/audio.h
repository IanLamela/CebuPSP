/* StickWalk - platform independent sound synthesiser. */
#ifndef AUDIO_H
#define AUDIO_H
#include <stdint.h>

#define AUDIO_RATE 44100

/* Written by the game loop, read by the audio thread. */
typedef struct {
    volatile unsigned steps; /* counts up each time a foot lands */
    volatile int running;    /* footsteps land harder */
    volatile int night;      /* 0 day .. 256 night */
    volatile int paused;
    volatile int music;
} AudioState;

extern AudioState audio;

void audio_init(void);
void audio_render(int16_t *out, int frames); /* interleaved stereo */
#endif
