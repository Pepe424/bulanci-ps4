/* Unit tests of the Windows layer, controllers and scaler. Runs in an empty save directory:
 * test-compat EXE SAVEDIR; run twice, the second time with "again", to check that settings persist. */
#include "../compatibility/graphics/scale.h"
#include "../compatibility/input/pads.h"
#include "../compatibility/win32/win32.h"
#include <stdlib.h>
#include <string.h>
void rt_bind_thread(Cpu *c);
static uint64_t now;
static const char *save_dir;
uint64_t plat_time_us(void) { return now; } void plat_sleep_us(uint64_t u) { now += u; } void plat_log(const char *l) { puts(l); } void plat_fatal(const char *l) { puts(l); }
int plat_init(void) { return 0; } int plat_present(const void *p, int w, int h, int i, int b) { (void)p; (void)w; (void)h; (void)i; (void)b; return 1; }
int plat_poll(PlatEvent *e) { (void)e; return 0; } void plat_pads(PadState p[MAX_PADS]) { (void)p; } _Noreturn void plat_exit(int c) { exit(c); }
const char *plat_data_dir(void) { return "original"; } const char *plat_save_dir(void) { return save_dir; }
int plat_audio_start(int r, void (*f)(int16_t *, int)) { (void)r; (void)f; return 0; }

static int bad, checks;
#define OK(x) do { checks++; if (!(x)) { bad++; printf("tests/compat.c:%d: %s\n", __LINE__, #x); } } while (0)
static Cpu *c;
#define W(name, ...) call(name, (u32[]){__VA_ARGS__}, sizeof((u32[]){__VA_ARGS__}) / 4)
static u32 call(const char *name, const u32 *a, u32 n) {
    u32 sp = c->esp, r = rt_guest_call(c, win32_import(name), n, a);
    OK(c->esp == sp); /* stdcall: the callee pops its arguments */
    return r;
}
static u32 wide(const char *s) { u32 p = mem_alloc(2 * (u32)strlen(s) + 2); for (u32 k = 0; k <= strlen(s); k++) gw16(p + 2 * k, (u8)s[k]); return p; }

static void windows(int again) {
    u32 b = mem_alloc(256), key = mem_alloc(4), n = mem_alloc(4), name = wide("Test Value");
    if (again) {
        OK(W("RegOpenKeyExW", 0x80000002, wide("x"), 0, 1, key) == 0);
        gw32(n, 16); memset(G8(b), 0xaa, 16);
        OK(W("RegQueryValueExW", gr32(key), name, 0, 0, b, n) == 0 && gr32(n) == 5 && !memcmp(G8(b), "\0\x01\xff\n ", 5) && *G8(b + 5) == 0xaa);
        gw32(n, 2);
        OK(W("RegQueryValueExW", gr32(key), name, 0, 0, b, n) == 234 && gr32(n) == 5); /* ERROR_MORE_DATA */
        OK(W("RegQueryValueExW", gr32(key), wide("Missing"), 0, 0, b, n) == 2);
        return;
    }
    OK(W("RegOpenKeyExW", 0x80000002, wide("x"), 0, 1, key) == 2); /* first start: nothing saved */
    OK(W("RegCreateKeyExW", 0x80000002, wide("x"), 0, 0, 0, 0, 0, key, 0) == 0);
    memcpy(G8(b), "\0\x01\xff\n ", 5);
    OK(W("RegSetValueExW", gr32(key), name, 0, 3, b, 5) == 0);

    strcpy((char *)G8(b), "\xc8\x65\x9a"); /* "Češ" in Windows-1250 */
    OK(W("MultiByteToWideChar", 1250, 0, b, 0xffffffff, 0, 0) == 4);
    OK(W("MultiByteToWideChar", 1250, 0, b, 0xffffffff, b + 64, 4) == 4 && gr16(b + 64) == 0x10c && gr16(b + 66) == 'e' && gr16(b + 68) == 0x161 && !gr16(b + 70));
    OK(W("MultiByteToWideChar", 1250, 0, b, 0xffffffff, b + 64, 3) == 0);
    OK(W("WideCharToMultiByte", 1250, 0, b + 64, 0xffffffff, b + 128, 16, 0, 0) == 4 && !strcmp((char *)G8(b + 128), "\xc8\x65\x9a"));
    OK(W("lstrlenW", b + 64) == 3);

    u32 p = W("HeapAlloc", 1, 8, 1000); /* HEAP_ZERO_MEMORY */
    int zero = 1; for (u32 k = 0; k < 1000; k++) zero &= !*G8(p + k);
    OK(p && !(p & 15) && zero && W("HeapSize", 1, 0, p) == 1000);
    gw32(p, 0x12345678);
    u32 q = W("HeapReAlloc", 1, 0, p, 100000);
    OK(q && gr32(q) == 0x12345678 && W("HeapSize", 1, 0, q) == 100000 && W("HeapFree", 1, 0, q) == 1);

    u32 t = call("TlsAlloc", NULL, 0);
    OK(W("TlsGetValue", t) == 0 && W("TlsSetValue", t, 77) == 1 && W("TlsGetValue", t) == 77);
    gw32(b, 5);
    OK(W("InterlockedIncrement", b) == 6 && W("InterlockedDecrement", b) == 5 && W("InterlockedExchange", b, 9) == 5 && gr32(b) == 9);
    u32 e = W("CreateEventW", 0, 0, 0, 0); /* auto reset */
    OK(W("WaitForSingleObject", e, 0) == 258 && W("SetEvent", e) == 1 && W("WaitForSingleObject", e, 0) == 0 && W("WaitForSingleObject", e, 0) == 258);
    OK(W("CloseHandle", e) == 1);
}

static const uint8_t keys[MAX_PADS][6] = {{1, 2, 3, 4, 5, 6}, {11, 12, 13, 14, 15, 16}, {21, 22, 23, 24, 25, 26}, {31, 32, 33, 34, 35, 36}};
static char ev[400];
static const char *pads(const PadState p[MAX_PADS], int n, int match) { /* events as text */
    PlatEvent e;
    ev[0] = 0;
    now += 10000; pads_update(p, keys, n, match, now);
    while (pads_next(&e)) if (e.type != PE_MOUSE_MOVE) sprintf(ev + strlen(ev), "%s%d%c ", e.type == PE_KEY ? "k" : "b", e.a, e.b ? '+' : '-');
    return ev;
}
static void controllers(void) {
    PadState p[MAX_PADS] = {{0, 0, 0, 0}};
    for (int k = 0; k < 4; k++) p[k].connected = 1;
    pads(p, 4, 1);
    for (int k = 0; k < 4; k++) p[k].buttons = PAD_CROSS;
    OK(!strcmp(pads(p, 4, 1), "k5+ k15+ k25+ k35+ "));
    OK(!strcmp(pads(p, 4, 1), "")); /* held: no repeats */
    p[2].connected = 0; /* unplugged while firing */
    OK(!strcmp(pads(p, 4, 1), "k25- "));
    OK(!strcmp(pads(p, 4, 0), "k5- k15- k35- b0+ ")); /* match ends: nothing stays pressed */
    for (int k = 0; k < 4; k++) p[k].buttons = 0;
    OK(!strcmp(pads(p, 4, 1), "b0- "));
    p[1].lx = -100; p[1].ly = 60;
    OK(!strcmp(pads(p, 4, 1), "k11+ ")); /* dominant axis only */
    p[1].ly = 120;
    OK(!strcmp(pads(p, 4, 1), "k11- k14+ "));
    p[1].lx = p[1].ly = 10; p[3].buttons = PAD_UP;
    OK(!strcmp(pads(p, 2, 1), "k14- ")); /* dead zone; the fourth controller has no player */
    p[3].buttons = PAD_OPTIONS;
    OK(!strcmp(pads(p, 2, 1), "k1+ "));
    p[3].buttons = PAD_R;
    pads(p, 2, 0); OK(pads_pages() == 1 && pads_pages() == 0);
    for (int k = 0; k < 60; k++) pads(p, 2, 0); /* held 0.6 s: repeats after 0.4 s, every 0.1 s */
    OK(pads_pages() == 3);
    p[3].buttons = PAD_L; pads(p, 2, 0); OK(pads_pages() == -1);
    p[3].buttons = 0; pads(p, 2, 0); OK(pads_pages() == 0);
}

static void scaler(int dw, int dh, int bpp) {
    enum { W0 = 800, H0 = 600 };
    static uint32_t src[W0 * H0], out[3840 * 2160 + 1];
    for (int k = 0; k < W0 * H0; k++) if (bpp == 32) src[k] = 0x00ff0000; else ((u16 *)src)[k] = 0xf800;
    out[dw * dh] = 0x1234;
    scale_frame(src, W0, H0, W0 * bpp / 8, bpp, out, dw, dh, dw);
    int w = dw * H0 > dh * W0 ? dh * W0 / H0 : dw, x0 = (dw - w) / 2, wrong = 0;
    for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++)
        if (x < x0 - 1 || x > x0 + w) wrong += (out[y * dw + x] & 0xffffff) != 0;
        else if (x > x0 && x < x0 + w - 1) wrong += (out[y * dw + x] & 0xffffff) != 0xff0000;
    OK(!wrong); OK(out[dw * dh] == 0x1234);
}

int main(int ac, char **av) {
    if (ac < 3) return 2;
    save_dir = av[2];
    if (rt_init(av[1])) return 2;
    c = rt_new_cpu(0x10000); rt_bind_thread(c);
    windows(ac > 3);
    if (ac == 3) { controllers(); scaler(1920, 1080, 32); scaler(3840, 2160, 32); scaler(1280, 720, 16); }
    printf("compatibility: %d checks, %d failed\n", checks, bad);
    return bad != 0;
}
