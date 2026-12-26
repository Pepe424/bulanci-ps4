/* PS4 platform: sceVideoOut frame buffers filled by the CPU, sceAudioOut, scePad for up to four
 * logged-in users. Everything the game writes goes to /download0/bulanci. */
#include "../platform.h"
#include "../../compatibility/graphics/scale.h"
#include <orbis/AudioOut.h>
#include <orbis/Pad.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define SAVE "/download0/bulanci"

static FILE *log_file;
static uint64_t t0;
uint64_t plat_time_us(void) { return sceKernelGetProcessTime() - t0; }
void plat_sleep_us(uint64_t us) { sceKernelUsleep((uint32_t)us); }
void plat_log(const char *l) {
    static int lines;
    if (log_file && lines++ < 5000) { fprintf(log_file, "[%8.3f] %s\n", (double)plat_time_us() / 1e6, l); fflush(log_file); }
}
#define LOG(...) do { char b_[256]; snprintf(b_, sizeof b_, __VA_ARGS__); plat_log(b_); } while (0)
_Noreturn void plat_exit(int code) {
    LOG("exit %d", code);
    if (log_file) fflush(log_file);
    sceSystemServiceLoadExec("exit", NULL); /* returning from main crashes a PS4 title */
    for (;;) sceKernelUsleep(100000);
}
void plat_fatal(const char *why) {
    OrbisNotificationRequest r;
    memset(&r, 0, sizeof r);
    r.type = NotificationRequest;
    r.useIconImageUri = 1;
    r.targetId = -1;
    snprintf(r.message, sizeof r.message, "%s", why);
    sceKernelSendNotificationRequest(0, &r, sizeof r, 0);
    plat_log(why);
    sceSystemServiceHideSplashScreen();
    sceKernelUsleep(4000000);
    plat_exit(1);
}
const char *plat_data_dir(void) { return "/app0"; }
const char *plat_save_dir(void) { return SAVE; }

/* ---- display: the game hands over a picture, a thread scales it into the hidden buffer and flips ---- */
#define NBUF 2
static int video = -1, out_w, out_h;
static uint32_t *fb[NBUF];
static OrbisKernelEqueue flips;
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static uint8_t *pic[2]; /* [0] waiting, [1] being drawn */
static size_t pic_cap[2];
static int pic_ready, pw, ph, ppitch, pbpp;

static int video_mode(int w, int h) {
    size_t one = ((size_t)w * (size_t)h * 4 + 0x1fffff) & ~(size_t)0x1fffff;
    off_t phys = 0;
    void *va = NULL;
    int r = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), one * NBUF, 0x200000, ORBIS_KERNEL_WC_GARLIC, &phys);
    if (r) { LOG("video memory: %08x", (unsigned)r); return -1; }
    r = sceKernelMapDirectMemory(&va, one * NBUF, 0x33 /* CPU and GPU, read and write */, 0, phys, 0x200000);
    if (r) { LOG("video map: %08x", (unsigned)r); sceKernelReleaseDirectMemory(phys, one * NBUF); return -1; }
    void *p[NBUF];
    for (int k = 0; k < NBUF; k++) { p[k] = (uint8_t *)va + one * (size_t)k; fb[k] = p[k]; }
    OrbisVideoOutBufferAttribute a;
    memset(&a, 0, sizeof a);
    sceVideoOutSetBufferAttribute(&a, 0x80000000u /* A8R8G8B8 sRGB */, ORBIS_VIDEO_OUT_TILING_MODE_LINEAR, 0, (uint32_t)w, (uint32_t)h, (uint32_t)w);
    r = sceVideoOutRegisterBuffers(video, 0, p, NBUF, &a);
    if (r < 0) { LOG("video buffers %dx%d: %08x", w, h, (unsigned)r); sceKernelReleaseDirectMemory(phys, one * NBUF); return -1; }
    out_w = w; out_h = h;
    return 0;
}
static void *display(void *arg) {
    (void)arg;
    int k = 0, shown = 0, n = 0;
    uint64_t spent = 0, since = plat_time_us();
    for (;;) {
        pthread_mutex_lock(&lk);
        while (!pic_ready) pthread_cond_wait(&cv, &lk);
        uint8_t *t = pic[0]; pic[0] = pic[1]; pic[1] = t;
        size_t c = pic_cap[0]; pic_cap[0] = pic_cap[1]; pic_cap[1] = c;
        int w = pw, h = ph, pitch = ppitch, bpp = pbpp;
        pic_ready = 0;
        pthread_mutex_unlock(&lk);
        while (sceVideoOutIsFlipPending(video) > 0) { /* the other buffer is still on screen */
            OrbisKernelEvent ev;
            int got;
            OrbisKernelUseconds limit = 50000;
            sceKernelWaitEqueue(flips, &ev, 1, &got, &limit);
        }
        uint64_t a = plat_time_us();
        scale_frame(pic[1], w, h, pitch, bpp, fb[k], out_w, out_h, out_w);
        __builtin_ia32_sfence();
        spent += plat_time_us() - a;
        int r = sceVideoOutSubmitFlip(video, k, ORBIS_VIDEO_OUT_FLIP_VSYNC, n);
        if (r && !shown) LOG("flip: %08x", (unsigned)r);
        if (!shown) { sceSystemServiceHideSplashScreen(); shown = 1; }
        k = (k + 1) % NBUF;
        if (++n % 600 == 0) {
            uint64_t now = plat_time_us();
            LOG("600 frames in %.1f s, scaling %.2f ms each", (double)(now - since) / 1e6, (double)spent / 600e3);
            since = now; spent = 0;
        }
    }
    return NULL;
}
int plat_present(const void *px, int w, int h, int pitch, int bpp) {
    if (pthread_mutex_trylock(&lk)) return 0;
    int ok = !pic_ready;
    size_t need = (size_t)h * (size_t)pitch;
    if (ok && pic_cap[0] < need) { free(pic[0]); pic[0] = malloc(need); pic_cap[0] = pic[0] ? need : 0; ok = pic[0] != NULL; }
    if (ok) {
        memcpy(pic[0], px, need);
        pw = w; ph = h; ppitch = pitch; pbpp = bpp;
        pic_ready = 1;
        pthread_cond_signal(&cv);
    }
    pthread_mutex_unlock(&lk);
    return ok;
}
static int video_init(void) {
    video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
    if (video < 0) { LOG("video: %08x", (unsigned)video); return -1; }
    OrbisVideoOutResolutionStatus st;
    memset(&st, 0, sizeof st);
    int r = sceVideoOutGetResolutionStatus(video, &st), neo = sceKernelIsNeoMode();
    LOG("output %ux%u (%08x), Pro mode %d", st.width, st.height, (unsigned)r, neo);
    /* Other outputs (720p, 1080i, 1440p) are scaled by the console from 1080p. */
    if (!(neo && !r && st.width >= 3840 && !video_mode(3840, 2160)) && video_mode(1920, 1080)) return -1;
    LOG("drawing %dx%d", out_w, out_h);
    sceKernelCreateEqueue(&flips, "flips");
    sceVideoOutAddFlipEvent(flips, video, NULL);
    sceVideoOutSetFlipRate(video, ORBIS_VIDEO_OUT_FLIP_60HZ);
    pthread_t t;
    return pthread_create(&t, NULL, display, NULL);
}

/* ---- controllers: one per logged-in user, player 1 is whoever started the game ---- */
static struct { int user, pad; } slot[MAX_PADS] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
static void find_users(void) {
    OrbisUserServiceLoginUserIdList l;
    if (sceUserServiceGetLoginUserIdList(&l)) return;
    for (int k = 0; k < MAX_PADS; k++) {
        int here = 0;
        for (int j = 0; j < 4; j++) here |= l.userId[j] == slot[k].user;
        if (slot[k].user != -1 && !here) {
            LOG("player %d left", k + 1);
            if (slot[k].pad >= 0) scePadClose(slot[k].pad);
            slot[k].user = slot[k].pad = -1;
        }
    }
    for (int j = 0; j < 4; j++) {
        int u = l.userId[j], k = 0, known = 0;
        if (u == -1) continue;
        for (int i = 0; i < MAX_PADS; i++) known |= slot[i].user == u && slot[i].pad >= 0;
        if (known) continue;
        while (k < MAX_PADS && slot[k].user != u && slot[k].user != -1) k++;
        if (k == MAX_PADS) continue;
        int h = scePadOpen(u, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
        if (h < 0) continue; /* tried again on the next round */
        static const OrbisPadColor col[MAX_PADS] = {{0, 160, 40, 255}, {200, 120, 80, 255}, {200, 180, 0, 255}, {90, 90, 255, 255}};
        OrbisPadColor c = col[k]; /* the default colours of the four players */
        scePadSetLightBar(h, &c);
        slot[k].user = u; slot[k].pad = h;
        LOG("player %d: controller %d", k + 1, h);
    }
}
void plat_pads(PadState p[MAX_PADS]) {
    static uint64_t next;
    if (plat_time_us() >= next) { find_users(); next = plat_time_us() + 1000000; }
    static const struct { uint32_t orbis; unsigned pad; } map[] = {
        {ORBIS_PAD_BUTTON_UP, PAD_UP}, {ORBIS_PAD_BUTTON_DOWN, PAD_DOWN}, {ORBIS_PAD_BUTTON_LEFT, PAD_LEFT}, {ORBIS_PAD_BUTTON_RIGHT, PAD_RIGHT},
        {ORBIS_PAD_BUTTON_CROSS, PAD_CROSS}, {ORBIS_PAD_BUTTON_CIRCLE, PAD_CIRCLE}, {ORBIS_PAD_BUTTON_SQUARE, PAD_SQUARE}, {ORBIS_PAD_BUTTON_TRIANGLE, PAD_TRIANGLE},
        {ORBIS_PAD_BUTTON_L1 | ORBIS_PAD_BUTTON_L2, PAD_L}, {ORBIS_PAD_BUTTON_R1 | ORBIS_PAD_BUTTON_R2, PAD_R}, {ORBIS_PAD_BUTTON_OPTIONS, PAD_OPTIONS}};
    for (int k = 0; k < MAX_PADS; k++) {
        OrbisPadData d;
        if (slot[k].pad < 0) continue;
        memset(&d, 0, sizeof d);
        if (scePadReadState(slot[k].pad, &d) || !d.connected || (d.buttons & 0x80000000u)) continue; /* the system menu has the input */
        p[k].connected = 1;
        p[k].lx = d.leftStick.x - 128; p[k].ly = d.leftStick.y - 128;
        for (size_t j = 0; j < sizeof map / sizeof *map; j++) if (d.buttons & map[j].orbis) p[k].buttons |= map[j].pad;
    }
}
int plat_poll(PlatEvent *e) { (void)e; return 0; } /* no keyboard or mouse */

/* ---- sound ---- */
#define GRAIN 256
static int audio = -1;
static void (*fill_)(int16_t *, int);
static void *audio_main(void *a) {
    (void)a;
    static int16_t b[2][GRAIN * 2] __attribute__((aligned(64)));
    for (int k = 0;; k ^= 1) { fill_(b[k], GRAIN); if (sceAudioOutOutput(audio, b[k]) < 0) sceKernelUsleep(5000); }
    return NULL;
}
int plat_audio_start(int rate, void (*fill)(int16_t *, int)) {
    int r = sceAudioOutInit();
    audio = sceAudioOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, GRAIN, (uint32_t)rate, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    LOG("audio init %08x port %08x", (unsigned)r, (unsigned)audio);
    if (audio < 0) return -1;
    fill_ = fill;
    pthread_t t;
    return pthread_create(&t, NULL, audio_main, NULL);
}

int plat_init(void) {
    t0 = sceKernelGetProcessTime();
    mkdir(SAVE, 0777);
    rename(SAVE "/log.txt", SAVE "/log-previous.txt");
    log_file = fopen(SAVE "/log.txt", "w");
    LOG("start, version " VERSION);
    OrbisUserServiceInitializeParams up = {ORBIS_KERNEL_PRIO_FIFO_NORMAL};
    int u = sceUserServiceInitialize(&up), first = -1;
    if (!sceUserServiceGetInitialUser(&first)) slot[0].user = first;
    LOG("users %08x, controllers %08x", (unsigned)u, (unsigned)scePadInit());
    if (video_init()) plat_fatal("Bulánci: obraz nelze spustit");
    return 0;
}
