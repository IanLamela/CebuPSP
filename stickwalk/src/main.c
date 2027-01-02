/* StickWalk - PSP entry point: input, display and the HOME button. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspaudio.h>
#include <pspgu.h>
#include <psppower.h>
#include <psputility.h>
#include <stdio.h>
#include <string.h>
#include "game.h"
#include "audio.h"

PSP_MODULE_INFO("StickWalk", PSP_MODULE_USER, 2, 2);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(4096); /* the save utility needs memory of its own */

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

static void gu_state(void) {
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDepthMask(GU_TRUE);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_5650, 0, 0, GU_FALSE);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST); /* keep the pixels crisp */
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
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
    gu_state();
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

/* Queues the canvas, scaled up to fill the screen. */
static void blit(void) {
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
}

static void present(unsigned start) {
    blit();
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

/* ---- saving ----------------------------------------------------------- */

/* The PSP's own save format, shown in the Saved Data Utility. This is a second
 * copy: the game reads it only when its own files are gone. */
#define LIST_GAME "STICKWALK"
#define LIST_SLOT "0000"
#define LIST_FILE "DATA.BIN"

__asm__(".section .data\n.balign 64\n"
        "icon_png: .incbin \"assets/ICON0.PNG\"\nicon_end:\n.balign 64\n"
        "pic_png: .incbin \"assets/PIC1.PNG\"\npic_end:\n.balign 64\n.previous\n");
extern char icon_png[], icon_end[], pic_png[], pic_end[];

static char __attribute__((aligned(64))) list_data[1024];

static int utility_step(void) { /* the utility expects the game to keep drawing */
    int status = sceUtilitySavedataGetStatus();
    blit();
    sceGuFinish();
    sceGuSync(0, 0);
    if (status == PSP_UTILITY_DIALOG_VISIBLE) sceUtilitySavedataUpdate(1);
    else if (status == PSP_UTILITY_DIALOG_QUIT) sceUtilitySavedataShutdownStart();
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
    return status;
}

/* Saves or loads list_data without asking anything. Returns 1 if it worked. */
static int listed_save(PspUtilitySavedataMode mode, int size, const char *title, const char *detail) {
    static SceUtilitySavedataParam __attribute__((aligned(64))) p;
    memset(&p, 0, sizeof p);
    p.base.size = sizeof p;
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &p.base.language);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_UNKNOWN, &p.base.buttonSwap);
    p.base.graphicsThread = 0x11;
    p.base.accessThread = 0x13;
    p.base.fontThread = 0x12;
    p.base.soundThread = 0x10;
    p.mode = mode;
    p.overwrite = 1;
    p.focus = PSP_UTILITY_SAVEDATA_FOCUS_LATEST;
    strcpy(p.gameName, LIST_GAME);
    strcpy(p.saveName, LIST_SLOT);
    strcpy(p.fileName, LIST_FILE);
    memcpy(p.key, "StickWalkColonSt", sizeof p.key);
    p.dataBuf = list_data;
    p.dataBufSize = sizeof list_data;
    p.dataSize = size;
    if (mode == PSP_UTILITY_SAVEDATA_AUTOSAVE) {
        strcpy(p.sfoParam.title, "StickWalk");
        snprintf(p.sfoParam.savedataTitle, sizeof p.sfoParam.savedataTitle, "%s", title);
        snprintf(p.sfoParam.detail, sizeof p.sfoParam.detail, "%s", detail);
        p.sfoParam.parentalLevel = 1;
        p.icon0FileData.buf = icon_png;
        p.icon0FileData.bufSize = p.icon0FileData.size = icon_end - icon_png;
        p.pic1FileData.buf = pic_png;
        p.pic1FileData.bufSize = p.pic1FileData.size = pic_end - pic_png;
    }
    sceKernelDcacheWritebackInvalidateAll();
    if (sceUtilitySavedataInitStart(&p) < 0) return 0;
    /* It starts as INIT and ends as NONE; give up after ten seconds. */
    int began = 0, ended = 0;
    for (int i = 0; i < 600 && !ended; i++) {
        int status = utility_step();
        if (status != PSP_UTILITY_DIALOG_NONE) began = 1;
        else if (began || i > 60) ended = 1;
    }
    if (!ended) { /* stuck: ask it to close, and leave it a moment to do so */
        sceUtilitySavedataShutdownStart();
        for (int i = 0; i < 60; i++) utility_step();
    }
    sceGuStart(GU_DIRECT, list); /* it may have left the GPU set up its way */
    gu_state();
    sceGuFinish();
    sceGuSync(0, 0);
    return ended && p.base.result == 0;
}

static int listed_save_exists(void) {
    SceIoStat st;
    return sceIoGetstat("ms0:/PSP/SAVEDATA/" LIST_GAME LIST_SLOT, &st) >= 0
        || sceIoGetstat("ef0:/PSP/SAVEDATA/" LIST_GAME LIST_SLOT, &st) >= 0;
}

/* Save files live next to EBOOT.PBP. */
static char save_path[2][256];

static void find_saves(const char *eboot) {
    int found = 0;
    const char *slash = eboot ? strrchr(eboot, '/') : NULL;
    int dir = slash ? (int)(slash - eboot) + 1 : 0;
    for (int i = 0; i < 2; i++) {
        snprintf(save_path[i], sizeof save_path[i], "%.*sSAVE%d.DAT", dir, dir ? eboot : "", i + 1);
        char buf[256];
        SceUID f = sceIoOpen(save_path[i], PSP_O_RDONLY, 0);
        if (f < 0) continue;
        int n = sceIoRead(f, buf, sizeof buf);
        sceIoClose(f);
        found += game_load(buf, n);
    }
    if (!found && listed_save_exists()
        && listed_save(PSP_UTILITY_SAVEDATA_AUTOLOAD, 0, NULL, NULL)) {
        static char __attribute__((aligned(8))) copy[256];
        memcpy(copy, list_data, sizeof copy);
        game_load(copy, game_save_size());
    }
}

static void save_if_needed(int quitting) {
    const void *data;
    int file, size = game_save(&data, &file, quitting);
    if (!size) return;
    char title[64], detail[128];
    int list_it = game_save_listing(title, detail), listed = 0, ok = 0;
    if (list_it) game_draw(canvas); /* this one takes a second, so say so */
    scePowerLock(0); /* no going to sleep halfway */
    SceUID f = sceIoOpen(save_path[file], PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (f >= 0) {
        ok = sceIoWrite(f, data, size) == size;
        if (sceIoClose(f) < 0) ok = 0;
    }
    if (list_it && ok) {
        memset(list_data, 0, sizeof list_data);
        memcpy(list_data, data, size);
        listed = listed_save(PSP_UTILITY_SAVEDATA_AUTOSAVE, size, title, detail);
    }
    scePowerUnlock(0);
    game_save_done(ok, listed);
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
