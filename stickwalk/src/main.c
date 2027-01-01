/* StickWalk - PSP entry point: input, display and the HOME button. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspaudio.h>
#include <pspgu.h>
#include <psppower.h>
#include <stdio.h>
#include <string.h>
#include "game.h"
#include "audio.h"

PSP_MODULE_INFO("StickWalk", PSP_MODULE_USER, 2, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);

#define SCR_W 480
#define SCR_H 272
#define BUF_W 512

/* Shared with the GPU, so each gets its own 64-byte cache lines. */
static unsigned int __attribute__((aligned(64))) list[4096];
static uint16_t __attribute__((aligned(64))) canvas[STRIDE * VIEW_H];
static volatile int running = 1;

typedef struct { short u, v; short x, y, z; } Vertex;

static int exit_callback(int a, int b, void *c) {
    (void)a; (void)b; (void)c;
    running = 0;
    return 0;
}

static int callback_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    int cb = sceKernelCreateCallback("exit", exit_callback, NULL);
    sceKernelRegisterExitCallback(cb);
    sceKernelSleepThreadCB();
    return 0;
}

#define AUDIO_FRAMES 1024 /* 23 ms; must be a multiple of 64 */

static int audio_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    static int16_t __attribute__((aligned(64))) buf[2][AUDIO_FRAMES * 2];
    int ch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, AUDIO_FRAMES,
                               PSP_AUDIO_FORMAT_STEREO);
    if (ch < 0) return ch; /* no sound, but the game still plays */
    for (int i = 0; running; i ^= 1) {
        audio_render(buf[i], AUDIO_FRAMES);
        sceAudioOutputBlocking(ch, PSP_AUDIO_VOLUME_MAX, buf[i]);
    }
    sceAudioChRelease(ch);
    return 0;
}

static void gu_start(void) {
    const int frame = BUF_W * SCR_H * 2; /* bytes per 16-bit buffer */
    sceKernelDcacheWritebackInvalidateAll();
    sceGuInit();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_5650, (void *)0, BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, (void *)frame, BUF_W);
    sceGuOffset(2048 - SCR_W / 2, 2048 - SCR_H / 2);
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_5650, 0, 0, GU_FALSE);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST); /* keep the pixels crisp */
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

static void present(unsigned start) {
    sceKernelDcacheWritebackRange(canvas, sizeof canvas);
    sceGuStart(GU_DIRECT, list);
    sceGuTexFlush();
    sceGuTexImage(0, 256, 256, STRIDE, canvas);
    /* Narrow strips stay inside the GPU's texture cache. */
    const int strip = 16, n = VIEW_W / strip;
    Vertex *v = sceGuGetMemory(n * 2 * sizeof(Vertex));
    for (int i = 0; i < n; i++) {
        int u = i * strip;
        v[i * 2] = (Vertex){ u, 0, u * 2, 0, 0 };
        v[i * 2 + 1] = (Vertex){ u + strip, VIEW_H, (u + strip) * 2, SCR_H, 0 };
    }
    sceGuDrawArray(GU_SPRITES,
                   GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                   n * 2, 0, v);
    sceGuFinish();
    sceGuSync(0, 0);
    unsigned done = sceKernelGetSystemTimeLow();
    /* The screen refreshes 60 times a second; at 30 fps skip every other one. */
    static unsigned last_refresh;
    const unsigned refreshes = 60 / game_fps();
    do sceDisplayWaitVblankStart();
    while (sceDisplayGetVcount() - last_refresh < refreshes);
    last_refresh = sceDisplayGetVcount();
    static unsigned last;
    unsigned now = sceKernelGetSystemTimeLow();
    if (last) game_frame_time(now - last, done - start);
    last = now;
    sceGuSwapBuffers();
}

/* Save files live next to EBOOT.PBP. */
static char save_path[2][256];

static void find_saves(const char *eboot) {
    const char *slash = eboot ? strrchr(eboot, '/') : NULL;
    int dir = slash ? (int)(slash - eboot) + 1 : 0;
    for (int i = 0; i < 2; i++) {
        snprintf(save_path[i], sizeof save_path[i], "%.*sSAVE%d.DAT", dir, dir ? eboot : "", i + 1);
        char buf[256];
        SceUID f = sceIoOpen(save_path[i], PSP_O_RDONLY, 0);
        if (f < 0) continue;
        int n = sceIoRead(f, buf, sizeof buf);
        sceIoClose(f);
        game_load(buf, n);
    }
}

static void save_if_needed(int quitting) {
    const void *data;
    int file, size = game_save(&data, &file, quitting);
    if (!size) return;
    scePowerLock(0); /* no going to sleep halfway */
    int ok = 0;
    SceUID f = sceIoOpen(save_path[file], PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (f >= 0) {
        ok = sceIoWrite(f, data, size) == size;
        if (sceIoClose(f) < 0) ok = 0;
    }
    scePowerUnlock(0);
    game_save_done(ok);
}

int main(int argc, char **argv) {
    int th = sceKernelCreateThread("callbacks", callback_thread, 0x11, 0xFA0,
                                   THREAD_ATTR_USER, 0);
    if (th >= 0) sceKernelStartThread(th, 0, 0);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    gu_start();
    game_init();
    find_saves(argc > 0 ? argv[0] : NULL);

    audio_init();
    /* Higher priority than the game loop, so drawing never starves it. */
    th = sceKernelCreateThread("audio", audio_thread, 0x12, 0x4000,
                               THREAD_ATTR_USER, 0);
    if (th >= 0) sceKernelStartThread(th, 0, 0);

    unsigned int prev = ~0u; /* ignore buttons still held from the XMB */
    while (running) {
        unsigned start = sceKernelGetSystemTimeLow();
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(&pad, 1);
        unsigned int pressed = pad.Buttons & ~prev;
        prev = pad.Buttons;

        Input in = { 0 };
        if ((pad.Buttons & PSP_CTRL_RIGHT) || pad.Lx > 128 + 50) in.dir++;
        if ((pad.Buttons & PSP_CTRL_LEFT) || pad.Lx < 128 - 50) in.dir--;
        if ((pad.Buttons & PSP_CTRL_DOWN) || pad.Ly > 128 + 50) in.vert++;
        if ((pad.Buttons & PSP_CTRL_UP) || pad.Ly < 128 - 50) in.vert--;
        in.l_up = (pad.Buttons & PSP_CTRL_LTRIGGER) && (pad.Buttons & PSP_CTRL_UP);
        in.run = (pad.Buttons & (PSP_CTRL_RTRIGGER | PSP_CTRL_SQUARE)) != 0;
        in.cross = (pressed & PSP_CTRL_CROSS) != 0;
        in.circle = (pressed & PSP_CTRL_CIRCLE) != 0;
        in.triangle = (pressed & PSP_CTRL_TRIANGLE) != 0;
        in.square = (pressed & PSP_CTRL_SQUARE) != 0;
        in.start = (pressed & PSP_CTRL_START) != 0;

        /* Auto-walk needs no buttons, so stop the PSP dozing off mid-walk.
           While paused or in the menu, normal power saving applies. */
        if (!game_idle()) scePowerTick(PSP_POWER_TICK_ALL);

        game_update(&in);
        if (game_fps() == 30) { /* two steps a frame keep the same speed */
            in.cross = in.circle = in.triangle = in.square = in.start = 0;
            game_update(&in);
        }
        save_if_needed(0);
        game_draw(canvas);
        present(start);
    }
    save_if_needed(1); /* settings changed just before quitting */
    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
