#include "runtime.h"
#include "../compatibility/win32/win32.h"
#include "../platform/platform.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

u8 *g_mem;
static RtFn *text_map;
static u8 *cont_map;
static struct { const char *name; HleFn fn; u32 nargs, calls; } hle[1024];
static u32 nhle;
static pthread_key_t cpu_key;

void rt_log(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    plat_log(b);
}

u32 rt_hle(const char *name, HleFn fn, u32 nargs) {
    if (nhle == sizeof hle / sizeof *hle) { rt_log("too many native functions"); abort(); }
    hle[nhle].name = name; hle[nhle].fn = fn; hle[nhle].nargs = nargs;
    return HLE_BASE + 4 * nhle++;
}

void rt_profile(void) { /* native calls since the last report */
    for (u32 k = 0; k < nhle; k++) if (hle[k].calls) { rt_log("  %8u %s", hle[k].calls, hle[k].name); hle[k].calls = 0; }
}
Cpu *rt_current(void) { return pthread_getspecific(cpu_key); }

static void backtrace_guest(Cpu *c) {
    rt_log("  eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x ebp=%08x esp=%08x thread=%u",
           c->eax, c->ebx, c->ecx, c->edx, c->esi, c->edi, c->ebp, c->esp, c->thread_id);
    int shown = 0;
    for (u32 a = c->esp & ~3u; a < c->esp + 0x1000 && a < ARENA_SIZE - 4 && shown < 24; a += 4) {
        u32 v = gr32(a);
        if (v > rt_text_lo + 6 && v < rt_text_hi && (g_mem[v - 5] == 0xe8 || g_mem[v - 6] == 0xff || g_mem[v - 3] == 0xff || g_mem[v - 2] == 0xff)) {
            rt_log("  [esp+%03x] return to %08x", a - c->esp, v);
            shown++;
        }
    }
}

void rt_dump(void) { Cpu *c = rt_current(); if (c) { rt_log("arena %p", (void *)g_mem); backtrace_guest(c); } }
void rt_trap(Cpu *c, u32 at, const char *why) {
    rt_log("TRAP at %08x: %s", at, why);
    backtrace_guest(c);
    plat_fatal(why);
    abort();
}
void rt_bad_return(Cpu *c, u32 expected) {
    rt_log("return address %08x, expected %08x", c->retaddr, expected);
    rt_trap(c, expected, "unbalanced return");
}
void rt_divide_error(Cpu *c, u32 at) {
    rt_log("divide error at %08x", at);
    rt_raise(c, 0xC0000094u, 0, 0, 0);
    rt_trap(c, at, "divide error not handled");
}

static void call_hle(Cpu *c, u32 t) {
    u32 k = (t - HLE_BASE) / 4;
    if (k >= nhle || (t & 3)) rt_trap(c, t, "call to an unknown address");
    c->retaddr = gr32(c->esp);
    if (hle[k].fn == com_unimplemented) rt_log("not implemented: %s", hle[k].name);
    u32 ret = c->retaddr, sp = c->esp;
    hle[k].calls++;
    u32 r = hle[k].fn(c, (const u32 *)(g_mem + sp + 4));
    c->esp = sp + 4 + 4 * hle[k].nargs;
    c->eax = r;
    c->retaddr = ret;
}

void rt_call(Cpu *c, u32 t) {
    if (t - rt_text_lo < rt_text_hi - rt_text_lo) {
        RtFn f = text_map[t - rt_text_lo];
        if (!f) rt_trap(c, t, "indirect call to code the recompiler did not find");
        f(c);
        return;
    }
    call_hle(c, t);
}

void rt_jump(Cpu *c, u32 t) {
    if (t - rt_text_lo < rt_text_hi - rt_text_lo && cont_map[t - rt_text_lo]) {
        /* Resume in the host frame that owns the guest frame. After a C++ catch esp already
         * points into it; an __except block is entered with only ebp restored. */
        u32 in = cont_map[t - rt_text_lo] == 1 ? c->esp : c->ebp;
        EhFrame *e = c->eh;
        while (e && e->esp <= in) e = e->prev;
        if (!e) rt_trap(c, t, "no landing frame");
        c->eh = e;
        c->top = e->top;
        c->resume = t;
        longjmp(e->jb, 1);
    }
    rt_call(c, t);
}

void rt_resume(Cpu *c) { rt_call(c, c->resume); }

u32 rt_guest_call(Cpu *c, u32 fn, u32 n, const u32 *args) {
    Cpu s = *c;
    for (u32 k = n; k--;) { c->esp -= 4; gw32(c->esp, args[k]); }
    c->esp -= 4;
    gw32(c->esp, 0xdeadbee0u);
    rt_call(c, fn);
    u32 r = c->eax;
    /* Callee-saved state and the stack belong to the caller, whichever convention was used. */
    c->esp = s.esp; c->ebx = s.ebx; c->ebp = s.ebp; c->esi = s.esi; c->edi = s.edi; c->ecx = s.ecx; c->edx = s.edx;
    return r;
}

Cpu *rt_new_cpu(u32 stack) {
    static u32 ids = 0x100;
    Cpu *c = aligned_alloc(64, (sizeof *c + 63) & ~63ul);
    memset(c, 0, sizeof *c);
    u32 base = mem_alloc(stack + 0x1000);
    if (!base) { rt_log("no memory for a guest stack"); abort(); }
    u32 teb = base + stack;
    memset(G8(teb), 0, 0x1000);
    c->thread_id = __atomic_add_fetch(&ids, 4, __ATOMIC_RELAXED);
    gw32(teb, 0xffffffffu);
    gw32(teb + 4, teb);
    gw32(teb + 8, base);
    gw32(teb + 0x18, teb);
    gw32(teb + 0x24, c->thread_id);
    c->fs = teb;
    c->esp = teb - 64;
    c->mxcsr = 0x1f80;
    c->cw = 0x27f; /* Windows default: 53-bit precision */
    return c;
}
void rt_free_cpu(Cpu *c) { mem_free(gr32(c->fs + 8)); free(c); }

/* Structured exceptions: walk the guest handler chain like ntdll does. */
static u32 nested; /* guest address of h_nested */
static u32 h_nested(Cpu *c, const u32 *a) { (void)c; (void)a; return 1; } /* continue search */
static u32 call_handler(Cpu *c, u32 frame, u32 rec, u32 ctx) {
    u32 disp = c->esp - 16, reg = c->esp - 32;
    Cpu s = *c;
    c->esp -= 48;
    u32 a[4] = {rec, frame, ctx, disp};
    gw32(disp, 0);
    /* Windows registers a frame of its own around every handler. The C++ runtime relinks the topmost
     * frame when a catch block rethrows; without this one it would link the catching frame to itself. */
    gw32(reg, gr32(c->fs)); gw32(reg + 4, nested);
    gw32(c->fs, reg);
    u32 r = rt_guest_call(c, gr32(frame + 4), 4, a);
    gw32(c->fs, gr32(reg));
    c->esp = s.esp;
    return r;
}
void rt_raise(Cpu *c, u32 code, u32 flags, u32 n, u32 args) {
    u32 sp = c->esp;
    c->esp = (c->esp - 0x400) & ~15u;
    u32 rec = c->esp + 0x20, ctx = c->esp + 0x80;
    memset(G8(rec), 0, 0x380);
    gw32(rec, code); gw32(rec + 4, flags); gw32(rec + 12, c->retaddr);
    if (n > 15) n = 15;
    gw32(rec + 16, n);
    for (u32 k = 0; k < n; k++) gw32(rec + 20 + 4 * k, gr32(args + 4 * k));
    gw32(ctx, 0x10007);
    if (code != 0xE06D7363u) rt_log("exception %08x at %08x", code, c->retaddr);
    else if (n < 3 || !gr32(args + 8)) rt_log("C++ rethrow from %08x", c->retaddr);
    else {
        u32 ti = gr32(gr32(gr32(args + 8) + 12) + 4); /* first catchable type */
        rt_log("C++ throw %s from %08x", (char *)G8(gr32(ti + 4) + 8), c->retaddr);
    }
    static int trace = -1;
    if (trace < 0) trace = getenv("BUL_TRACE_THROW") != NULL;
    if (trace) backtrace_guest(c);
    for (u32 f = gr32(c->fs); f != 0xffffffffu; f = gr32(f)) {
        if (call_handler(c, f, rec, ctx) == 0) { c->esp = sp; return; }
    }
    rt_log("unhandled exception %08x", code);
    c->esp = sp;
    rt_trap(c, c->retaddr, "unhandled exception");
}
static u32 h_RtlUnwind(Cpu *c, const u32 *a) {
    u32 target = a[0], rec = a[2], ret = a[3], own = 0;
    if (!rec) {
        own = 1;
        c->esp -= 0x80;
        rec = c->esp + 0x10;
        memset(G8(rec), 0, 0x50);
        gw32(rec, 0xC0000027u);
    }
    gw32(rec + 4, gr32(rec + 4) | 2 | (target ? 0 : 4));
    u32 ctx = c->esp - 0x340;
    memset(G8(ctx), 0, 0x320);
    c->esp -= 0x360;
    for (u32 f = gr32(c->fs); f != 0xffffffffu && f != target; f = gr32(c->fs)) {
        u32 next = gr32(f);
        call_handler(c, f, rec, ctx);
        gw32(c->fs, next);
    }
    (void)own;
    return ret;
}
static u32 h_RaiseException(Cpu *c, const u32 *a) { rt_raise(c, a[0], a[1] & 1, a[3] ? a[2] : 0, a[3]); return 0; }

void rt_cpuid(u32 *a, u32 *b, u32 *c, u32 *d) {
    /* Pentium II class: FPU, TSC, CX8, CMOV. Keeps the original on its scalar paths. */
    if (*a == 0) { *a = 1; *b = 0x756e6547; *d = 0x49656e69; *c = 0x6c65746e; }
    else { *a = 0x633; *b = 0; *c = 0; *d = 0x8111; }
}
u64 rt_rdtsc(void) { return plat_time_us() * 1000; }

void rt_rep_movs(Cpu *c, u32 di, u32 si, u32 n, u32 w) {
    if (!c->df) {
        u32 b = n * w;
        if (di - si >= b) { memmove(g_mem + di, g_mem + si, b); return; }
        for (u32 k = 0; k < b; k += w) for (u32 j = 0; j < w; j++) g_mem[di + k + j] = g_mem[si + k + j];
    } else
        for (u32 k = 0; k < n; k++) { u32 t = 0; memcpy(&t, g_mem + si - k * w, w); memcpy(g_mem + di - k * w, &t, w); }
}
void rt_rep_stos(Cpu *c, u32 di, u32 v, u32 n, u32 w) {
    if (c->df) { for (u32 k = 0; k < n; k++) memcpy(g_mem + di - k * w, &v, w); return; }
    if (w == 1) { memset(g_mem + di, (int)v, n); return; }
    for (u32 k = 0; k < n; k++) memcpy(g_mem + di + k * w, &v, w);
}

/* Guest heap: power-of-two-ish size classes over a bump region. Blocks carry a 16-byte header. */
static pthread_mutex_t heap_lock = PTHREAD_MUTEX_INITIALIZER;
static u32 heap_top = HEAP_BASE, heap_used, heap_peak, bins[128];
#define HMAGIC 0x48454150u
static u32 size_class(u32 *n) { /* four steps per octave */
    u32 s = *n < 16 ? 16 : *n;
    u32 b = 31 - (u32)__builtin_clz(s), step = b >= 6 ? 1u << (b - 2) : 16;
    s = (s + step - 1) & ~(step - 1);
    *n = s;
    b = 31 - (u32)__builtin_clz(s);
    return b < 6 ? s / 16 : b * 4 - 20 + ((s >> (b - 2)) & 3);
}
u32 mem_alloc(u32 size) {
    if (size > ARENA_SIZE / 2) return 0;
    u32 n = size, k = size_class(&n), p;
    pthread_mutex_lock(&heap_lock);
    if ((p = bins[k])) bins[k] = gr32(p);
    else if (heap_top + n + 16 <= ARENA_SIZE - 0x1000) { p = heap_top + 16; heap_top += (n + 31) & ~15u; }
    else { pthread_mutex_unlock(&heap_lock); rt_log("guest heap exhausted (%u bytes asked)", size); return 0; }
    heap_used += n;
    if (heap_used > heap_peak) heap_peak = heap_used;
    gw32(p - 16, HMAGIC); gw32(p - 12, size); gw32(p - 8, k); gw32(p - 4, n);
    pthread_mutex_unlock(&heap_lock);
    return p;
}
void mem_free(u32 p) {
    if (!p) return;
    pthread_mutex_lock(&heap_lock);
    if (gr32(p - 16) != HMAGIC) rt_log("bad free of %08x", p);
    else {
        u32 k = gr32(p - 8);
        gw32(p - 16, 0);
        heap_used -= gr32(p - 4);
        gw32(p, bins[k]);
        bins[k] = p;
    }
    pthread_mutex_unlock(&heap_lock);
}
u32 mem_size(u32 p) { return gr32(p - 16) == HMAGIC ? gr32(p - 12) : 0xffffffffu; }
void mem_stats(u32 *used, u32 *peak) { *used = heap_used; *peak = heap_peak; }

void rt_bind_thread(Cpu *c) { pthread_setspecific(cpu_key, c); rt_fldcw(c, c->cw); }

int rt_init(const char *path) {
    pthread_key_create(&cpu_key, NULL);
    g_mem = mmap(NULL, ARENA_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (g_mem == MAP_FAILED) { rt_log("cannot reserve guest memory"); return -1; }
    mprotect(g_mem, 0x10000, PROT_NONE);
    FILE *f = fopen(path, "rb");
    if (!f) { rt_log("cannot open %s", path); return -1; }
    int bad = fread(g_mem + rt_image_base, 1, 0x1000, f) != 0x1000;
    for (u32 k = 0; k < rt_nsections && !bad; k++) {
        fseek(f, rt_sections[k].file, SEEK_SET);
        bad = fread(g_mem + rt_sections[k].va, 1, rt_sections[k].size, f) != rt_sections[k].size;
    }
    fclose(f);
    if (bad) { rt_log("%s is not the expected executable", path); return -1; }
    text_map = calloc(rt_text_hi - rt_text_lo, sizeof *text_map);
    cont_map = calloc(rt_text_hi - rt_text_lo, 1);
    for (u32 k = 0; k < rt_nfuncs; k++) text_map[rt_funcs[k].addr - rt_text_lo] = rt_funcs[k].fn;
    for (u32 k = 0; k < rt_ncontinuations; k++) cont_map[rt_continuations[k] - rt_text_lo] = 1;
    for (u32 k = 0; k < rt_nseh_blocks; k++) cont_map[rt_seh_blocks[k] - rt_text_lo] = 2;
    win32_add("RtlUnwind", h_RtlUnwind, 4);
    nested = rt_hle("nested exception", h_nested, 0);
    win32_add("RaiseException", h_RaiseException, 4);
    win32_init();
    for (u32 k = 0; k < rt_nimports; k++) gw32(rt_imports[k].slot, win32_import(rt_imports[k].name));
    return 0;
}

void rt_run(void) {
    Cpu *c = rt_new_cpu(0x100000);
    rt_bind_thread(c);
    c->esp -= 4;
    gw32(c->esp, 0xdeadbee0u);
    rt_call(c, rt_entry);
}
