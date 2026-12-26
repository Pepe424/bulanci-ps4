/* Replay the vectors of vectors.py through translated code and compare registers, memory, st0 and,
 * for single instructions, the flags. usage: diff VECTORS EXE */
#include "../runtime/recomp.h"
#include "../runtime/runtime.h"
#include "../platform/platform.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
enum { SCR = 0x02000000, STK = 0x03000000, SIZE = 0x20000, DATA = 0x4ae000, DSIZE = 0xc200, TEB = STK + SIZE - 0x1000, RET = 0x05000000, FLAGS = SCR + 0x1fff0 };
void rt_bind_thread(Cpu *c);
typedef struct { u32 a; RtFn f; const char *n; } T;
#pragma weak test_funcs
extern const T test_funcs[];
/* platform stubs */
uint64_t plat_time_us(void) { return 0; } void plat_sleep_us(uint64_t u) { (void)u; } void plat_log(const char *l) { puts(l); } void plat_fatal(const char *l) { puts(l); }
int plat_init(void) { return 0; } int plat_present(const void *p, int w, int h, int i, int b) { (void)p; (void)w; (void)h; (void)i; (void)b; return 1; }
int plat_poll(PlatEvent *e) { (void)e; return 0; } void plat_pads(PadState p[MAX_PADS]) { (void)p; } _Noreturn void plat_exit(int c) { exit(c); }
const char *plat_data_dir(void) { return "original"; } const char *plat_save_dir(void) { return "build/tests"; }
int plat_audio_start(int r, void (*f)(int16_t *, int)) { (void)r; (void)f; return 0; }

static const char *what = "?";
static u32 cur, now[9];
static void crash(int s, siginfo_t *i, void *u) { (void)u; printf("signal %d in %08x %s, guest address %llx\n", s, cur, what, (unsigned long long)((u8 *)i->si_addr - g_mem));
    for (int k = 0; k < 9; k++) printf(" %08x", now[k]);
    puts(""); fflush(NULL); _exit(1); }
/* Flags the processor documentation leaves undefined for an instruction. */
static u32 undefined(const char *n) {
    enum { C = 1, P = 4, Z = 0x40, S = 0x80, O = 0x800 };
    if (strstr(n, "mul ")) return P | Z | S;
    if (strstr(n, "div ")) return C | P | Z | S | O;
    if (!strncmp(n, "bs", 2)) return C | P | S | O;
    if (!strncmp(n, "bt", 2)) return P | S | O | Z;
    if (!strncmp(n, "sh", 2) || !strncmp(n, "sa", 2) || !strncmp(n, "ro", 2) || !strncmp(n, "rc", 2)) return O | (strstr(n, "shl ") || strstr(n, "shr ") ? C : 0);
    return 0;
}
static u8 *slurp(const char *p, size_t *n) { FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(2); } fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); u8 *b = malloc(*n); if (fread(b, 1, *n, f) != *n) exit(2); fclose(f); return b; }
int main(int ac, char **av) {
    if (ac < 3 || rt_init(av[2])) return 2;
    size_t n;
    u8 *v = slurp(av[1], &n), *p = v + 12 * 2 * SIZE;
    static u8 data[DSIZE], want[3][SIZE];
    static const u32 at[3] = {SCR, STK, DATA}, len[3] = {SIZE, SIZE, DSIZE};
    memcpy(data, g_mem + DATA, DSIZE);
    struct sigaction sa = {.sa_sigaction = crash, .sa_flags = SA_SIGINFO};
    static const int sig[] = {SIGSEGV, SIGFPE, SIGABRT, SIGALRM, SIGILL};
    for (int k = 0; k < 5; k++) sigaction(sig[k], &sa, NULL);
    Cpu *c = rt_new_cpu(0x10000);
    rt_bind_thread(c);
    unsigned runs = 0, bad = 0;
    while (p < v + n) {
        u32 in[9], img, end[9], cnt, e; u64 m;
        memcpy(in, p, 4); memcpy(&img, p + 4, 4); memcpy(in + 1, p + 8, 32); p += 40;
        const u8 *s = v + (size_t)img * 2 * SIZE;
        memcpy(g_mem + SCR, s, SIZE); memcpy(want[0], s, SIZE);
        memcpy(g_mem + STK, s + SIZE, SIZE); memcpy(want[1], s + SIZE, SIZE);
        memcpy(g_mem + DATA, data, DSIZE); memcpy(want[2], data, DSIZE);
        memcpy(end, p, 36); p += 36; memcpy(&m, p, 8); p += 8; memcpy(&e, p, 4); p += 4; memcpy(&cnt, p, 4); p += 4;
        for (; cnt--; p += 8) { u32 w[2]; memcpy(w, p, 8); for (int k = 0; k < 3; k++) if (w[0] - at[k] < len[k]) memcpy(want[k] + (w[0] - at[k]), w + 1, 4); }
        c->mxcsr = 0x1f80;
        RtFn f = NULL;
        what = ""; memcpy(now, in, 36);
        cur = in[0];
        if (test_funcs) { for (const T *t = test_funcs; t->a; t++) if (t->a == cur) { f = t->f; what = t->n; } }
        else for (u32 k = 0; k < rt_nfuncs; k++) if (rt_funcs[k].addr == cur) f = rt_funcs[k].fn;
        if (!f) { printf("%08x: no translation\n", cur); bad++; continue; }
        memcpy(&c->eax, in + 1, 32);
        c->fs = TEB; c->top = 0; c->sw = 0; c->df = 0; c->eh = NULL; memset(c->xmm, 0, sizeof c->xmm);
        rt_fldcw(c, 0x27f);
        alarm(20);
        f(c);
        alarm(0);
        runs++;
        char why[200] = "";
        u32 *r = &c->eax;
        static const char *const rn[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
        for (int k = 0; k < 8; k++) if (r[k] != end[k] && !*why) snprintf(why, sizeof why, "%s %08x, original %08x", rn[k], r[k], end[k]);
        if ((c->top & 7) != end[8] && !*why) snprintf(why, sizeof why, "x87 top %u, original %u", c->top & 7, end[8]);
        if (end[8] == 7) { u64 g; u16 x; memcpy(&g, &c->st[7], 8); memcpy(&x, (u8 *)&c->st[7] + 8, 2); if ((g != m || x != (e & 0xffff)) && !*why) snprintf(why, sizeof why, "st0 %04x:%016llx, original %04x:%016llx", x, (unsigned long long)g, e, (unsigned long long)m); }
        if (test_funcs) { u32 mask = 0x8c5 & ~undefined(what), a, b; memcpy(&a, g_mem + FLAGS, 4); memcpy(&b, want[0] + FLAGS - SCR, 4);
            if ((a ^ b) & mask && !*why) snprintf(why, sizeof why, "flags %03x, original %03x", a & mask, b & mask);
            u16 sa_, sb; memcpy(&sa_, g_mem + FLAGS + 4, 2); memcpy(&sb, want[0] + FLAGS + 4 - SCR, 2); /* condition bits after comparisons */
            if ((sa_ ^ sb) & 0x4500 && (!strncmp(what, "fcom", 4) || !strncmp(what, "fucom", 5) || !strncmp(what, "ftst", 4) || !strncmp(what, "fxam", 4) || !strncmp(what, "fprem", 5)) && !*why) snprintf(why, sizeof why, "status %04x, original %04x", sa_, sb);
            memcpy(want[0] + FLAGS - SCR, g_mem + FLAGS, 8); memset(g_mem + in[5] - 4, 0, 4); memset(want[1] + (in[5] - 4 - STK), 0, 4); }
        for (int k = 0; k < 3 && !*why; k++) if (memcmp(g_mem + at[k], want[k], len[k])) for (u32 j = 0; j < len[k]; j++) if (g_mem[at[k] + j] != want[k][j]) { snprintf(why, sizeof why, "byte %08x is %02x, original %02x", at[k] + j, g_mem[at[k] + j], want[k][j]); break; }
        if (*why && bad++ < 60) printf("%08x %s: %s\n", cur, what, why);
    }
    printf("%u runs compared, %u differ\n", runs, bad);
    return bad != 0;
}
