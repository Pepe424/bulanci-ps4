/* Headless Linux platform for tests: scripted input, PPM frame dumps, WAV capture.
 *   BUL_SCRIPT  "ms key NAME|HEX down|up", "ms tap HEX", "ms move X Y", "ms click", "ms pad N BUTTONS(hex) LX LY", "ms char C", "ms shot NAME", "ms quit" per line
 *   BUL_OUT     output directory (default .) */
#include "../platform.h"
#include <execinfo.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
typedef struct { uint64_t at; PlatEvent e; char shot[64]; } Step;
static Step steps[4096];
static int nsteps, cur;
static uint64_t t0;
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *last; static int lw, lh, lp, lb; static unsigned frames;
static FILE *wav; static uint32_t wav_n;
static const char *out_dir(void) { const char *o = getenv("BUL_OUT"); return o ? o : "."; }
uint64_t plat_time_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000 - t0; }
void plat_sleep_us(uint64_t us) { struct timespec t = {(time_t)(us / 1000000), (long)(us % 1000000) * 1000}; nanosleep(&t, NULL); }
void plat_log(const char *l) { fprintf(stderr, "[%8.3f] %s\n", (double)plat_time_us() / 1e6, l); }
void plat_fatal(const char *w) { fprintf(stderr, "FATAL: %s\n", w); }
static void shot(const char *name) {
    char p[512];
    snprintf(p, sizeof p, "%s/%s.ppm", out_dir(), name);
    pthread_mutex_lock(&lk);
    FILE *f = last ? fopen(p, "wb") : NULL;
    if (f) {
        fprintf(f, "P6 %d %d 255\n", lw, lh);
        for (int y = 0; y < lh; y++) for (int x = 0; x < lw; x++) {
            uint8_t c[3];
            if (lb == 16) { uint16_t v; memcpy(&v, last + y * lp + 2 * x, 2); c[0] = (uint8_t)((v >> 11) * 255 / 31); c[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63); c[2] = (uint8_t)((v & 31) * 255 / 31); }
            else { uint8_t *q = last + y * lp + 4 * x; c[0] = q[2]; c[1] = q[1]; c[2] = q[0]; }
            fwrite(c, 1, 3, f);
        }
        fclose(f);
    }
    pthread_mutex_unlock(&lk);
    fprintf(stderr, "[%8.3f] shot %s (%u presents so far)%s\n", (double)plat_time_us() / 1e6, name, frames, f ? "" : " FAILED");
}
_Noreturn void plat_exit(int code) {
    fprintf(stderr, "presents %u in %.1f s\n", frames, (double)plat_time_us() / 1e6);
    if (wav) { uint32_t n = wav_n + 36; fseek(wav, 4, SEEK_SET); fwrite(&n, 4, 1, wav); fseek(wav, 40, SEEK_SET); fwrite(&wav_n, 4, 1, wav); fclose(wav); }
    fflush(NULL);
    _exit(code);
}
static void add(uint64_t at, PlatEvent e, const char *s) { if (nsteps < 4096) { steps[nsteps].at = at * 1000; steps[nsteps].e = e; snprintf(steps[nsteps++].shot, 64, "%s", s); } }
static int cmp(const void *a, const void *b) { const Step *x = a, *y = b; return x->at < y->at ? -1 : x->at > y->at ? 1 : x < y ? -1 : 1; }
void rt_dump(void);
void rt_profile(void);
static void on_crash(int sig, siginfo_t *si, void *u) {
    (void)u;
    void *f[40];
    fprintf(stderr, "signal %d, address %p\n", sig, si->si_addr);
    backtrace_symbols_fd(f, backtrace(f, 40), 2);
    rt_dump();
    _exit(139);
}
int plat_init(void) {
    struct sigaction sa = {.sa_sigaction = on_crash, .sa_flags = SA_SIGINFO};
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGILL, &sa, NULL); sigaction(SIGFPE, &sa, NULL); sigaction(SIGABRT, &sa, NULL);
    t0 = plat_time_us();
    const char *s = getenv("BUL_SCRIPT");
    FILE *f = s ? fopen(s, "r") : NULL;
    char l[256], w[32], x[64], y[32], lx[16], ly[16];
    while (f && fgets(l, sizeof l, f)) {
        unsigned long at;
        x[0] = y[0] = lx[0] = ly[0] = 0;
        if (sscanf(l, "%lu %31s %63s %31s %15s %15s", &at, w, x, y, lx, ly) < 2) continue;
        if (!strcmp(w, "pad")) add(at, (PlatEvent){-3, atoi(x) & 3, (int)strtol(y, 0, 16) | (atoi(lx) & 255) << 16 | (int)((unsigned)(atoi(ly) & 255) << 24)}, "");
        if (!strcmp(w, "key")) add(at, (PlatEvent){PE_KEY, (int)strtol(x, 0, 16), !strcmp(y, "down")}, "");
        if (!strcmp(w, "tap")) { add(at, (PlatEvent){PE_KEY, (int)strtol(x, 0, 16), 1}, ""); add(at + 80, (PlatEvent){PE_KEY, (int)strtol(x, 0, 16), 0}, ""); }
        if (!strcmp(w, "move")) add(at, (PlatEvent){PE_MOUSE_MOVE, atoi(x), atoi(y)}, "");
        if (!strcmp(w, "button")) add(at, (PlatEvent){PE_MOUSE_BUTTON, atoi(x), atoi(y)}, "");
        if (!strcmp(w, "click")) { add(at, (PlatEvent){PE_MOUSE_BUTTON, 0, 1}, ""); add(at + 80, (PlatEvent){PE_MOUSE_BUTTON, 0, 0}, ""); }
        if (!strcmp(w, "char")) add(at, (PlatEvent){PE_CHAR, x[0], 0}, "");
        if (!strcmp(w, "shot")) add(at, (PlatEvent){0, 0, 0}, x);
        if (!strcmp(w, "quit")) add(at, (PlatEvent){PE_QUIT, 0, 0}, "");
        if (!strcmp(w, "profile")) add(at, (PlatEvent){-2, 0, 0}, "");
        if (!strcmp(w, "kill")) add(at, (PlatEvent){-1, 0, 0}, "");
    }
    if (f) fclose(f);
    qsort(steps, (size_t)nsteps, sizeof *steps, cmp);
    return 0;
}
static PadState pads[MAX_PADS];
void plat_pads(PadState p[MAX_PADS]) { memcpy(p, pads, sizeof pads); }
int plat_poll(PlatEvent *e) {
    while (cur < nsteps && steps[cur].at <= plat_time_us()) {
        Step *s = &steps[cur++];
        if (s->e.type == -1) plat_exit(0);
        if (s->e.type == -3) { pads[s->e.a] = (PadState){1, (unsigned)s->e.b & 0xffff, (int8_t)(s->e.b >> 16), (int8_t)(s->e.b >> 24)}; continue; }
        if (s->e.type == -2) { rt_profile(); continue; }
        if (s->e.type) { *e = s->e; return 1; }
        shot(s->shot);
    }
    return 0;
}
int plat_present(const void *px, int w, int h, int pitch, int bpp) {
    static uint64_t next; /* behave like a 60 Hz display */
    uint64_t now = plat_time_us();
    if (now < next) return 0;
    next = now + 16667;
    pthread_mutex_lock(&lk);
    last = realloc(last, (size_t)(h * pitch));
    memcpy(last, px, (size_t)(h * pitch));
    lw = w; lh = h; lp = pitch; lb = bpp; frames++;
    pthread_mutex_unlock(&lk);
    return 1;
}
const char *plat_data_dir(void) { const char *d = getenv("BUL_DATA"); return d ? d : "original"; }
const char *plat_save_dir(void) { const char *d = getenv("BUL_SAVE"); return d ? d : "save"; }
static void (*fill_)(int16_t *, int);
static int rate_;
static void *audio(void *p) {
    (void)p;
    int16_t b[2 * 480];
    uint64_t n = 0, start = plat_time_us();
    for (;;) {
        fill_(b, 480);
        if (wav) { fwrite(b, 4, 480, wav); wav_n += 4 * 480; }
        n += 480;
        uint64_t due = start + n * 1000000 / (uint64_t)rate_, now = plat_time_us();
        if (due > now) plat_sleep_us(due - now);
    }
    return NULL;
}
int plat_audio_start(int rate, void (*fill)(int16_t *, int)) {
    char p[512];
    snprintf(p, sizeof p, "%s/audio.wav", out_dir());
    wav = fopen(p, "wb");
    uint32_t h[11] = {0x46464952, 0, 0x45564157, 0x20746d66, 16, 0x20001, (uint32_t)rate, (uint32_t)rate * 4, 0x100004, 0x61746164, 0};
    if (wav) fwrite(h, 1, 44, wav);
    fill_ = fill; rate_ = rate;
    pthread_t t;
    return pthread_create(&t, NULL, audio, NULL);
}
