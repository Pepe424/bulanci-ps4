/* The part of kernel32, user32, gdi32, advapi32, ole32 and winmm the game imports. */
#include "../game/bulanci.h"
#include "../input/pads.h"
#include "win32.h"
#include "../../platform/platform.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define F(name) static u32 h_##name(Cpu *c, const u32 *a)
#define UNUSED (void)c, (void)a
static struct { const char *name; u32 addr; } imports[256];
static u32 nimports;
void win32_add(const char *name, HleFn fn, u32 nargs) {
    imports[nimports].name = name;
    imports[nimports++].addr = rt_hle(name, fn, nargs);
}
u32 win32_import(const char *name) {
    for (u32 k = 0; k < nimports; k++) if (!strcmp(imports[k].name, name)) return imports[k].addr;
    rt_log("import %s is not implemented", name);
    return rt_hle(name, com_unimplemented, 0);
}
u32 com_unimplemented(Cpu *c, const u32 *a) { (void)a; rt_trap(c, c->retaddr, "call to an unimplemented Windows function"); }

/* ---- strings ---- */
void win32_utf8(u32 w, char *out, size_t n) {
    size_t o = 0;
    for (u32 ch; (ch = gr16(w)) && o + 4 < n; w += 2) {
        if (ch < 0x80) out[o++] = (char)ch;
        else if (ch < 0x800) { out[o++] = (char)(0xc0 | ch >> 6); out[o++] = (char)(0x80 | (ch & 63)); }
        else { out[o++] = (char)(0xe0 | ch >> 12); out[o++] = (char)(0x80 | ((ch >> 6) & 63)); out[o++] = (char)(0x80 | (ch & 63)); }
    }
    out[o] = 0;
}
static u32 put_wide(u32 p, u32 cap, const char *s) { /* ASCII to UTF-16; returns length */
    u32 n = (u32)strlen(s);
    if (cap <= n) return n + 1;
    for (u32 k = 0; k <= n; k++) gw16(p + 2 * k, (u8)s[k]);
    return n;
}
/* Windows-1250 high half, the code page of the Czech original. */
static const u16 cp1250[128] = {
    0x20AC,0x81,0x201A,0x83,0x201E,0x2026,0x2020,0x2021,0x88,0x2030,0x160,0x2039,0x15A,0x164,0x17D,0x179,
    0x90,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x98,0x2122,0x161,0x203A,0x15B,0x165,0x17E,0x17A,
    0xA0,0x2C7,0x2D8,0x141,0xA4,0x104,0xA6,0xA7,0xA8,0xA9,0x15E,0xAB,0xAC,0xAD,0xAE,0x17B,
    0xB0,0xB1,0x2DB,0x142,0xB4,0xB5,0xB6,0xB7,0xB8,0x105,0x15F,0xBB,0x13D,0x2DD,0x13E,0x17C,
    0x154,0xC1,0xC2,0x102,0xC4,0x139,0x106,0xC7,0x10C,0xC9,0x118,0xCB,0x11A,0xCD,0xCE,0x10E,
    0x110,0x143,0x147,0xD3,0xD4,0x150,0xD6,0xD7,0x158,0x16E,0xDA,0x170,0xDC,0xDD,0x162,0xDF,
    0x155,0xE1,0xE2,0x103,0xE4,0x13A,0x107,0xE7,0x10D,0xE9,0x119,0xEB,0x11B,0xED,0xEE,0x10F,
    0x111,0x144,0x148,0xF3,0xF4,0x151,0xF6,0xF7,0x159,0x16F,0xFA,0x171,0xFC,0xFD,0x163,0x2D9};
F(MultiByteToWideChar) { /* cp, flags, src, n, dst, cap */
    UNUSED;
    u32 n = a[3] == 0xffffffffu ? (u32)strlen((char *)G8(a[2])) + 1 : a[3];
    if (!a[5]) return n;
    if (a[5] < n) { c->last_error = 122; return 0; }
    for (u32 k = 0; k < n; k++) { u8 ch = *G8(a[2] + k); gw16(a[4] + 2 * k, ch < 128 ? ch : cp1250[ch - 128]); }
    return n;
}
F(WideCharToMultiByte) { /* cp, flags, src, n, dst, cap, def, used */
    UNUSED;
    u32 n = a[3];
    if (n == 0xffffffffu) { for (n = 0; gr16(a[2] + 2 * n); n++) {} n++; }
    if (!a[5]) return n;
    if (a[5] < n) { c->last_error = 122; return 0; }
    for (u32 k = 0; k < n; k++) {
        u16 ch = gr16(a[2] + 2 * k);
        u8 o = '?';
        if (ch < 128) o = (u8)ch;
        else for (u32 j = 0; j < 128; j++) if (cp1250[j] == ch) o = (u8)(128 + j);
        *G8(a[4] + k) = o;
    }
    return n;
}
F(lstrlenA) { UNUSED; return a[0] ? (u32)strlen((char *)G8(a[0])) : 0; }
F(lstrlenW) { UNUSED; u32 n = 0; if (a[0]) while (gr16(a[0] + 2 * n)) n++; return n; }

/* ---- heap and virtual memory ---- */
F(GetProcessHeap) { UNUSED; return 0x10000; }
F(HeapCreate) { UNUSED; return 0x20000; }
F(HeapDestroy) { UNUSED; return 1; }
F(HeapAlloc) {
    UNUSED;
    u32 p = mem_alloc(a[2]);
    if (p && (a[1] & 8)) memset(G8(p), 0, a[2]);
    return p;
}
F(HeapFree) { UNUSED; mem_free(a[2]); return 1; }
F(HeapSize) { UNUSED; return mem_size(a[2]); }
F(HeapReAlloc) {
    UNUSED;
    u32 old = mem_size(a[2]);
    if (a[1] & 0x10) return 0; /* in place only: let the caller move it */
    u32 p = mem_alloc(a[3]);
    if (!p) return 0;
    memcpy(G8(p), G8(a[2]), old < a[3] ? old : a[3]);
    if ((a[1] & 8) && a[3] > old) memset(G8(p + old), 0, a[3] - old);
    mem_free(a[2]);
    return p;
}
F(VirtualAlloc) {
    UNUSED;
    if (a[0]) return a[0]; /* committing inside an earlier reservation */
    u32 raw = mem_alloc(a[1] + 0x10010);
    if (!raw) return 0;
    u32 p = (raw + 0x1000f) & ~0xffffu;
    gw32(p - 16, 0x56495254); gw32(p - 4, raw);
    memset(G8(p), 0, a[1]);
    return p;
}
F(VirtualFree) { UNUSED; if ((a[2] & 0x8000) && gr32(a[0] - 16) == 0x56495254) mem_free(gr32(a[0] - 4)); return 1; }
F(LocalFree) { UNUSED; mem_free(a[0]); return 0; }

/* ---- kernel objects ---- */
enum { K_FREE, K_FILE, K_EVENT, K_THREAD, K_FIND };
typedef struct {
    int kind;
    FILE *f;
    char *path; long pos; /* game data: reopened when needed, see file() */
    int signaled, manual;
    u32 exit_code, start, param;
    char **names; u32 count, next;
} Obj;
#define HANDLE0 0x700u
#define NOBJ 2048
static Obj objs[NOBJ];
static pthread_mutex_t klock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t kcond = PTHREAD_COND_INITIALIZER;
static u32 new_handle(int kind) {
    pthread_mutex_lock(&klock);
    for (u32 k = 0; k < NOBJ; k++) if (objs[k].kind == K_FREE) {
        memset(&objs[k], 0, sizeof *objs);
        objs[k].kind = kind;
        pthread_mutex_unlock(&klock);
        return HANDLE0 + 4 * k;
    }
    pthread_mutex_unlock(&klock);
    rt_log("out of handles");
    return 0;
}
static Obj *obj(u32 h, int kind) {
    u32 k = (h - HANDLE0) / 4;
    return k < NOBJ && !(h & 3) && objs[k].kind && (!kind || objs[k].kind == kind) ? &objs[k] : NULL;
}
/* The game keeps every level open, and there may be hundreds: only a few data files stay really open.
 * Hold flk while using the result. */
static pthread_mutex_t flk = PTHREAD_MUTEX_INITIALIZER;
static Obj *opened[8];
static FILE *file(Obj *o) {
    static unsigned turn;
    if (o->f || !o->path) return o->f;
    Obj **s = &opened[turn++ % 8];
    if (*s) { (*s)->pos = ftell((*s)->f); fclose((*s)->f); (*s)->f = NULL; *s = NULL; }
    if (!(o->f = fopen(o->path, "rb"))) { rt_log("reopen %s: %s", o->path, strerror(errno)); return NULL; }
    fseek(o->f, o->pos, SEEK_SET);
    return (*s = o)->f;
}
F(CloseHandle) {
    UNUSED;
    Obj *o = obj(a[0], 0);
    if (!o) { c->last_error = 6; return 0; }
    if (o->kind == K_FILE) {
        pthread_mutex_lock(&flk);
        for (int k = 0; k < 8; k++) if (opened[k] == o) opened[k] = NULL;
        if (o->f) fclose(o->f);
        free(o->path);
        pthread_mutex_unlock(&flk);
    }
    pthread_mutex_lock(&klock);
    if (o->kind == K_THREAD && !o->signaled) o->start = 0xffffffffu; /* the thread frees it when done */
    else o->kind = K_FREE;
    pthread_mutex_unlock(&klock);
    return 1;
}
F(CreateEventW) {
    UNUSED;
    u32 h = new_handle(K_EVENT);
    Obj *o = obj(h, 0);
    if (o) { o->manual = a[1] != 0; o->signaled = a[2] != 0; }
    return h;
}
void win32_signal_event(u32 h) {
    Obj *o = obj(h, K_EVENT);
    if (!o) return;
    pthread_mutex_lock(&klock);
    o->signaled = 1;
    pthread_cond_broadcast(&kcond);
    pthread_mutex_unlock(&klock);
}
F(SetEvent) { UNUSED; win32_signal_event(a[0]); return 1; }
F(WaitForSingleObject) {
    UNUSED;
    Obj *o = obj(a[0], 0);
    if (!o) { c->last_error = 6; return 0xffffffffu; }
    struct timespec ts;
    if (a[1] != 0xffffffffu) {
        clock_gettime(CLOCK_REALTIME, &ts);
        u64 ns = (u64)ts.tv_nsec + (u64)a[1] * 1000000u;
        ts.tv_sec += (time_t)(ns / 1000000000u);
        ts.tv_nsec = (long)(ns % 1000000000u);
    }
    pthread_mutex_lock(&klock);
    u32 r = 0;
    while (!o->signaled) {
        if (a[1] == 0) { r = 258; break; }
        int e = a[1] == 0xffffffffu ? pthread_cond_wait(&kcond, &klock) : pthread_cond_timedwait(&kcond, &klock, &ts);
        if (e && !o->signaled) { r = 258; break; }
    }
    if (!r && o->kind == K_EVENT && !o->manual) o->signaled = 0;
    pthread_mutex_unlock(&klock);
    return r;
}

/* Critical sections: owner, depth and lock state live in the guest structure. */
F(InitializeCriticalSection) { UNUSED; memset(G8(a[0]), 0, 24); gw32(a[0] + 4, 0xffffffffu); return 0; }
F(InitializeCriticalSectionAndSpinCount) { h_InitializeCriticalSection(c, a); return 1; }
F(DeleteCriticalSection) { UNUSED; return 0; }
static pthread_mutex_t cslock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cscond = PTHREAD_COND_INITIALIZER;
F(EnterCriticalSection) {
    u32 *own = (u32 *)G8(a[0] + 12), *rec = (u32 *)G8(a[0] + 8), id = c->thread_id;
    if (__atomic_load_n(own, __ATOMIC_ACQUIRE) == id) { ++*rec; return 0; }
    u32 z = 0;
    if (!__atomic_compare_exchange_n(own, &z, id, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        pthread_mutex_lock(&cslock);
        __atomic_add_fetch((u32 *)G8(a[0] + 16), 1, __ATOMIC_SEQ_CST);
        for (z = 0; !__atomic_compare_exchange_n(own, &z, id, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); z = 0)
            pthread_cond_wait(&cscond, &cslock);
        __atomic_sub_fetch((u32 *)G8(a[0] + 16), 1, __ATOMIC_SEQ_CST);
        pthread_mutex_unlock(&cslock);
    }
    *rec = 1;
    return 0;
}
F(LeaveCriticalSection) {
    UNUSED;
    u32 *own = (u32 *)G8(a[0] + 12), *rec = (u32 *)G8(a[0] + 8);
    if (--*rec) return 0;
    __atomic_store_n(own, 0, __ATOMIC_SEQ_CST);
    if (__atomic_load_n((u32 *)G8(a[0] + 16), __ATOMIC_SEQ_CST)) {
        pthread_mutex_lock(&cslock);
        pthread_cond_broadcast(&cscond);
        pthread_mutex_unlock(&cslock);
    }
    return 0;
}
F(InterlockedIncrement) { UNUSED; return __atomic_add_fetch((u32 *)G8(a[0]), 1, __ATOMIC_SEQ_CST); }
F(InterlockedDecrement) { UNUSED; return __atomic_sub_fetch((u32 *)G8(a[0]), 1, __ATOMIC_SEQ_CST); }
F(InterlockedExchange) { UNUSED; return __atomic_exchange_n((u32 *)G8(a[0]), a[1], __ATOMIC_SEQ_CST); }

/* ---- threads ---- */
typedef struct { Cpu *c; u32 start, param, handle; } ThreadArgs;
static void thread_done(Cpu *c, u32 h, u32 code) {
    pthread_mutex_lock(&klock);
    Obj *o = obj(h, K_THREAD);
    if (o) {
        o->signaled = 1;
        o->exit_code = code;
        if (o->start == 0xffffffffu) o->kind = K_FREE;
    }
    pthread_cond_broadcast(&kcond);
    pthread_mutex_unlock(&klock);
    rt_free_cpu(c);
}
static void *thread_main(void *p) {
    ThreadArgs t = *(ThreadArgs *)p;
    free(p);
    rt_bind_thread(t.c);
    t.c->last_error = 0;
    gw32(t.c->fs + 0xf00, t.handle);
    u32 r = rt_guest_call(t.c, t.start, 1, &t.param);
    thread_done(t.c, t.handle, r);
    return NULL;
}
F(CreateThread) { /* sa, stack, start, param, flags, idp */
    UNUSED;
    if (a[4]) rt_log("CreateThread: suspended start is not supported");
    ThreadArgs *t = malloc(sizeof *t);
    u32 h = new_handle(K_THREAD);
    *t = (ThreadArgs){rt_new_cpu(a[1] > 0x40000 ? a[1] : 0x40000), a[2], a[3], h};
    if (a[5]) gw32(a[5], t->c->thread_id);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1 << 20);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    if (pthread_create(&th, &at, thread_main, t)) { rt_log("CreateThread failed"); return 0; }
    return h;
}
F(ExitThread) { thread_done(c, gr32(c->fs + 0xf00), a[0]); pthread_exit(NULL); }
F(GetExitCodeThread) { UNUSED; Obj *o = obj(a[0], K_THREAD); if (!o) return 0; gw32(a[1], o->signaled ? o->exit_code : 259); return 1; }
F(GetCurrentThreadId) { UNUSED; return c->thread_id; }
F(GetCurrentProcessId) { UNUSED; return 0x1234; }
F(GetCurrentProcess) { UNUSED; return 0xffffffffu; }
F(Sleep) { UNUSED; plat_sleep_us(a[0] ? (u64)a[0] * 1000 : 100); return 0; }
static u32 tls_used;
F(TlsAlloc) { UNUSED; for (u32 k = 0; k < 32; k++) if (!(tls_used >> k & 1)) { tls_used |= 1u << k; return k; } return 0xffffffffu; }
F(TlsFree) { UNUSED; tls_used &= ~(1u << a[0]); return 1; }
F(TlsGetValue) { UNUSED; c->last_error = 0; return gr32(c->fs + 0xe10 + 4 * (a[0] & 31)); }
F(TlsSetValue) { UNUSED; gw32(c->fs + 0xe10 + 4 * (a[0] & 31), a[1]); return 1; }
F(GetLastError) { UNUSED; return c->last_error; }
F(SetLastError) { UNUSED; c->last_error = a[0]; return 0; }

/* ---- process ---- */
static void quit(u32 code) { rt_log("exit code %u", code); plat_exit((int)code); }
F(ExitProcess) { UNUSED; quit(a[0]); return 0; }
F(TerminateProcess) { UNUSED; quit(a[1]); return 0; }
F(GetVersionExA) { UNUSED; gw32(a[0] + 4, 5); gw32(a[0] + 8, 1); gw32(a[0] + 12, 2600); gw32(a[0] + 16, 2); *G8(a[0] + 20) = 0; if (gr32(a[0]) >= 156) memset(G8(a[0] + 148), 0, 8); return 1; }
F(GetStartupInfoA) { UNUSED; memset(G8(a[0]), 0, 68); gw32(a[0], 68); return 0; }
#define GAME_DIR "C:\\Bulanci\\"
static u32 static_a(const char *s) { u32 p = mem_alloc((u32)strlen(s) + 2); memset(G8(p), 0, strlen(s) + 2); strcpy((char *)G8(p), s); return p; }
static u32 static_w(const char *s) { u32 n = (u32)strlen(s), p = mem_alloc(2 * n + 4); memset(G8(p), 0, 2 * n + 4); put_wide(p, n + 1, s); return p; }
static u32 cmd_a, cmd_w, env_a, env_w;
F(GetCommandLineA) { UNUSED; return cmd_a; }
F(GetCommandLineW) { UNUSED; return cmd_w; }
F(GetEnvironmentStrings) { UNUSED; return env_a; }
F(GetEnvironmentStringsW) { UNUSED; return env_w; }
F(FreeEnvironmentStringsA) { UNUSED; return 1; }
F(FreeEnvironmentStringsW) { UNUSED; return 1; }
F(GetModuleFileNameA) { UNUSED; strcpy((char *)G8(a[1]), GAME_DIR "bulanci.exe"); return (u32)strlen(GAME_DIR "bulanci.exe"); }
F(GetModuleFileNameW) { UNUSED; return put_wide(a[1], a[2], GAME_DIR "bulanci.exe"); }
F(GetModuleHandleA) { UNUSED; if (!a[0]) return rt_image_base; return strcasecmp((char *)G8(a[0]), "mscoree.dll") ? 0x7c800000 : 0; }
F(LoadLibraryA) { UNUSED; rt_log("LoadLibrary(%s): not available", (char *)G8(a[0])); return 0; }
F(GetProcAddress) {
    UNUSED;
    const char *n = (char *)G8(a[1]);
    if (!strcmp(n, "InitializeCriticalSectionAndSpinCount")) {
        for (u32 k = 0; k < nimports; k++) if (!strcmp(imports[k].name, n)) return imports[k].addr;
    }
    return 0; /* the C runtime falls back when newer functions are missing */
}
F(GetStdHandle) { UNUSED; return 0; }
F(GetFileType) { UNUSED; return obj(a[0], K_FILE) ? 1 : 0; }
F(SetHandleCount) { UNUSED; return a[0]; }
F(SetStdHandle) { UNUSED; return 1; }
F(zero0) { UNUSED; return 0; }
F(GetConsoleMode) { UNUSED; return 0; }
F(WriteConsole) { UNUSED; return 0; }
F(IsDebuggerPresent) { UNUSED; return 0; }
F(SetUnhandledExceptionFilter) { UNUSED; return 0; }
F(UnhandledExceptionFilter) { UNUSED; rt_log("unhandled exception filter"); return 1; }
F(GetComputerNameW) { UNUSED; gw32(a[1], put_wide(a[0], gr32(a[1]), "PS4")); return 1; }
F(FormatMessageW) { /* flags, src, id, lang, buf, size, args */
    UNUSED;
    char m[64];
    snprintf(m, sizeof m, "Windows error 0x%08X", a[2]);
    if (a[0] & 0x100) { gw32(a[4], static_w(m)); return (u32)strlen(m); }
    return put_wide(a[4], a[5], m);
}

/* ---- locale ---- */
F(GetACP) { UNUSED; return 1250; }
F(GetOEMCP) { UNUSED; return 852; }
F(GetThreadLocale) { UNUSED; return 0x405; }
F(GetCPInfo) { UNUSED; memset(G8(a[1]), 0, 18); gw32(a[1], 1); *G8(a[1] + 4) = '?'; return 1; }
F(GetLocaleInfoA) { UNUSED; if (a[3]) { strcpy((char *)G8(a[2]), a[1] == 0x1004 ? "1250" : "0"); } return a[1] == 0x1004 ? 5 : 2; }
static u32 upper(u32 ch) {
    if (ch >= 'a' && ch <= 'z') return ch - 32;
    if ((ch >= 0xe0 && ch <= 0xfe && ch != 0xf7)) return ch - 32;
    if (ch >= 0x100 && ch < 0x138) return ch & ~1u;
    if ((ch >= 0x139 && ch < 0x149) || (ch >= 0x179 && ch < 0x17f)) return ch & 1 ? ch : ch - 1;
    if (ch >= 0x14a && ch < 0x178) return ch & ~1u;
    return ch;
}
static u32 lower(u32 ch) {
    if (ch >= 'A' && ch <= 'Z') return ch + 32;
    if (ch >= 0xc0 && ch <= 0xde && ch != 0xd7) return ch + 32;
    if (ch >= 0x100 && ch < 0x138) return ch | 1;
    if ((ch >= 0x139 && ch < 0x149) || (ch >= 0x179 && ch < 0x17f)) return ch & 1 ? ch + 1 : ch;
    if (ch >= 0x14a && ch < 0x178) return ch | 1;
    return ch;
}
static u32 ctype1(u32 ch) {
    u32 t = 0x200;
    if (upper(ch) != ch || ch == 0xdf) t |= 2 | 0x100;
    if (lower(ch) != ch) t |= 1 | 0x100;
    if (ch < 128) {
        if (isdigit((int)ch)) t |= 4;
        if (isspace((int)ch)) t |= 8;
        if (ispunct((int)ch)) t |= 0x10;
        if (iscntrl((int)ch)) t |= 0x20;
        if (ch == ' ' || ch == '\t') t |= 0x40;
        if (isxdigit((int)ch)) t |= 0x80;
    }
    return t;
}
F(GetStringTypeW) { /* type, src, n, out */
    UNUSED;
    u32 n = a[2] == 0xffffffffu ? h_lstrlenW(c, a + 1) + 1 : a[2];
    for (u32 k = 0; k < n; k++) gw16(a[3] + 2 * k, a[0] == 1 ? (u16)ctype1(gr16(a[1] + 2 * k)) : 0);
    return 1;
}
F(GetStringTypeA) { /* locale, type, src, n, out */
    UNUSED;
    u32 n = a[3] == 0xffffffffu ? (u32)strlen((char *)G8(a[2])) + 1 : a[3];
    for (u32 k = 0; k < n; k++) { u8 ch = *G8(a[2] + k); gw16(a[4] + 2 * k, a[1] == 1 ? (u16)ctype1(ch < 128 ? ch : cp1250[ch - 128]) : 0); }
    return 1;
}
F(LCMapStringW) { /* locale, flags, src, n, dst, cap */
    UNUSED;
    u32 n = a[3] == 0xffffffffu ? h_lstrlenW(c, a + 2) + 1 : a[3];
    if (!a[5]) return n;
    if (a[5] < n) return 0;
    for (u32 k = 0; k < n; k++) { u32 ch = gr16(a[2] + 2 * k); gw16(a[4] + 2 * k, (u16)(a[1] & 0x200 ? upper(ch) : a[1] & 0x100 ? lower(ch) : ch)); }
    return n;
}
F(LCMapStringA) {
    UNUSED;
    u32 n = a[3] == 0xffffffffu ? (u32)strlen((char *)G8(a[2])) + 1 : a[3];
    if (!a[5]) return n;
    if (a[5] < n) return 0;
    for (u32 k = 0; k < n; k++) {
        u8 b = *G8(a[2] + k);
        u32 ch = b < 128 ? b : cp1250[b - 128], u = a[1] & 0x200 ? upper(ch) : a[1] & 0x100 ? lower(ch) : ch;
        if (u != ch) { if (u < 128) b = (u8)u; else for (u32 j = 0; j < 128; j++) if (cp1250[j] == u) b = (u8)(128 + j); }
        *G8(a[4] + k) = b;
    }
    return n;
}

/* ---- time ---- */
F(GetTickCount) { UNUSED; return (u32)(plat_time_us() / 1000) + 100000; }
F(QueryPerformanceCounter) { UNUSED; u64 t = plat_time_us(); memcpy(G8(a[0]), &t, 8); return 1; }
F(GetSystemTimeAsFileTime) { UNUSED; u64 t = ((u64)time(NULL) + 11644473600ull) * 10000000ull; memcpy(G8(a[0]), &t, 8); return 0; }
F(GetLocalTime) {
    UNUSED;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    u16 v[8] = {(u16)(tm.tm_year + 1900), (u16)(tm.tm_mon + 1), (u16)tm.tm_wday, (u16)tm.tm_mday, (u16)tm.tm_hour, (u16)tm.tm_min, (u16)tm.tm_sec, 0};
    memcpy(G8(a[0]), v, 16);
    return 0;
}

/* ---- files ----
 * C:\Bulanci\x is looked up in the save directory, then in the read-only data directory.
 * Writes always go to the save directory. */
static int find_ci(const char *dir, const char *name, char *out, size_t n) {
    snprintf(out, n, "%s/%s", dir, name);
    if (access(out, F_OK) == 0) return 1;
    DIR *d = opendir(dir);
    if (!d) return 0;
    int hit = 0;
    for (struct dirent *e; !hit && (e = readdir(d));) if (!strcasecmp(e->d_name, name)) { snprintf(out, n, "%s/%s", dir, e->d_name); hit = 1; }
    closedir(d);
    return hit;
}
int win32_resolve(u32 w, char *out, size_t n, int create) {
    char p[512];
    win32_utf8(w, p, sizeof p);
    const char *b = p;
    for (const char *s = p; *s; s++) if (*s == '\\' || *s == '/' || *s == ':') b = s + 1;
    if (!*b || !strcmp(b, ".") || !strcmp(b, "..")) return 0;
    if (create) { if (!find_ci(plat_save_dir(), b, out, n)) snprintf(out, n, "%s/%s", plat_save_dir(), b); return 1; }
    return find_ci(plat_save_dir(), b, out, n) || find_ci(plat_data_dir(), b, out, n);
}
static u32 open_file(Cpu *c, u32 wname, u32 access_, u32 disp) {
    char path[600], shown[512];
    int wr = (access_ & 0x40000000u) != 0;
    win32_utf8(wname, shown, sizeof shown);
    int have = win32_resolve(wname, path, sizeof path, 0);
    if ((disp == 3 || disp == 5) && !have) { rt_log("open %s: not found", shown); c->last_error = 2; return 0xffffffffu; }
    if (disp == 1 && have) { c->last_error = 80; return 0xffffffffu; }
    if (wr && !win32_resolve(wname, path, sizeof path, 1)) { c->last_error = 3; return 0xffffffffu; }
    const char *mode = !wr ? "rb" : (disp == 2 || disp == 1 || disp == 5 || !have) ? "w+b" : "r+b";
    FILE *f = fopen(path, mode);
    if (!f) { rt_log("open %s (%s): %s", path, mode, strerror(errno)); c->last_error = 5; return 0xffffffffu; }
    u32 h = new_handle(K_FILE);
    Obj *o = obj(h, 0);
    if (!o) { fclose(f); c->last_error = 4; return 0xffffffffu; }
    size_t dl = strlen(plat_data_dir());
    if (!wr && !strncmp(path, plat_data_dir(), dl) && path[dl] == '/') { fclose(f); o->path = strdup(path); }
    else o->f = f;
    c->last_error = 0;
    return h;
}
F(CreateFileW) { return open_file(c, a[0], a[1], a[4]); }
F(CreateFileA) {
    u32 args[6] = {0, 0, a[0], 0xffffffffu, mem_alloc(1024), 512};
    h_MultiByteToWideChar(c, args);
    u32 r = open_file(c, args[4], a[1], a[4]);
    mem_free(args[4]);
    return r;
}
F(ReadFile) {
    UNUSED;
    Obj *o = obj(a[0], K_FILE);
    if (!o) { c->last_error = 6; return 0; }
    pthread_mutex_lock(&flk);
    FILE *f = file(o);
    u32 n = f ? (u32)fread(G8(a[1]), 1, a[2], f) : 0;
    pthread_mutex_unlock(&flk);
    if (!f) { c->last_error = 5; return 0; }
    if (a[3]) gw32(a[3], n);
    return 1;
}
F(WriteFile) {
    UNUSED;
    Obj *o = obj(a[0], K_FILE);
    if (!o) { c->last_error = 6; return 0; }
    u32 n = (u32)fwrite(G8(a[1]), 1, a[2], o->f);
    if (a[3]) gw32(a[3], n);
    if (n != a[2]) { c->last_error = 112; return 0; }
    return 1;
}
F(SetFilePointer) {
    UNUSED;
    Obj *o = obj(a[0], K_FILE);
    if (!o) { c->last_error = 6; return 0xffffffffu; }
    pthread_mutex_lock(&flk);
    FILE *f = file(o);
    long at = f && !fseek(f, (s32)a[1], a[3] == 0 ? SEEK_SET : a[3] == 1 ? SEEK_CUR : SEEK_END) ? ftell(f) : -1;
    pthread_mutex_unlock(&flk);
    if (at < 0) { c->last_error = 131; return 0xffffffffu; }
    if (a[2]) gw32(a[2], 0);
    c->last_error = 0;
    return (u32)at;
}
F(GetFileSize) {
    UNUSED;
    Obj *o = obj(a[0], K_FILE);
    if (!o) { c->last_error = 6; return 0xffffffffu; }
    pthread_mutex_lock(&flk);
    FILE *f = file(o);
    long p = f ? ftell(f) : 0, n = -1;
    if (f) { fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, p, SEEK_SET); }
    pthread_mutex_unlock(&flk);
    if (n < 0) { c->last_error = 5; return 0xffffffffu; }
    if (a[1]) gw32(a[1], 0);
    return (u32)n;
}
F(SetEndOfFile) { UNUSED; Obj *o = obj(a[0], K_FILE); if (!o) return 0; fflush(o->f); return ftruncate(fileno(o->f), ftell(o->f)) == 0; }
F(FlushFileBuffers) { UNUSED; Obj *o = obj(a[0], K_FILE); return o && fflush(o->f) == 0; }
F(LockFile) { UNUSED; return 1; }
F(DeleteFileW) { UNUSED; char p[600]; if (!win32_resolve(a[0], p, sizeof p, 1) || remove(p)) { c->last_error = 2; return 0; } return 1; }
F(GetFileAttributesW) { /* the only directories are the game's and the temporary one */
    UNUSED;
    char p[600];
    win32_utf8(a[0], p, sizeof p);
    size_t n = strlen(p);
    if (n && p[n - 1] == '\\') p[--n] = 0;
    if (!strcasecmp(p, "C:\\Temp") || !strcasecmp(p, "C:\\Bulanci") || !strcasecmp(p, "C:")) return 0x10;
    if (!win32_resolve(a[0], p, sizeof p, 0)) { c->last_error = 2; return 0xffffffffu; } return 0x20; }
F(GetTempPathW) { UNUSED; return put_wide(a[1], a[0], "C:\\Temp\\"); }
static void fill_find(u32 p, const char *n) {
    memset(G8(p), 0, 592);
    gw32(p, 0x20);
    for (u32 k = 0; n[k] && k < 259; k++) gw16(p + 44 + 2 * k, (u8)n[k]);
}
static int by_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }
F(FindFirstFileW) { /* "*.ext" or a plain name */
    UNUSED;
    char pat[512], one[600];
    win32_utf8(a[0], pat, sizeof pat);
    const char *star = strchr(pat, '*');
    if (!star) {
        if (!win32_resolve(a[0], one, sizeof one, 0)) { c->last_error = 2; return 0xffffffffu; }
        fill_find(a[1], strrchr(one, '/') + 1);
        return new_handle(K_FIND);
    }
    u32 h = new_handle(K_FIND);
    Obj *o = obj(h, 0);
    const char *dirs[2] = {plat_save_dir(), plat_data_dir()};
    for (int k = 0; k < 2; k++) {
        if (k && !strcmp(dirs[0], dirs[1])) break;
        DIR *d = opendir(dirs[k]);
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d));) {
            size_t ln = strlen(e->d_name), le = strlen(star + 1);
            if (e->d_name[0] == '.' || ln < le || strcasecmp(e->d_name + ln - le, star + 1)) continue;
            int dup = 0;
            for (u32 j = 0; j < o->count; j++) dup |= !strcasecmp(o->names[j], e->d_name);
            if (dup) continue;
            o->names = realloc(o->names, (o->count + 1) * sizeof *o->names);
            o->names[o->count++] = strdup(e->d_name);
        }
        closedir(d);
    }
    if (!o->count) { o->kind = K_FREE; c->last_error = 2; return 0xffffffffu; }
    qsort(o->names, o->count, sizeof *o->names, by_name); /* the game lists levels in this order, as NTFS returns them */
    fill_find(a[1], o->names[o->next++]);
    return h;
}
F(FindNextFileW) {
    UNUSED;
    Obj *o = obj(a[0], K_FIND);
    if (!o || o->next >= o->count) { c->last_error = 18; return 0; }
    fill_find(a[1], o->names[o->next++]);
    return 1;
}
F(FindClose) {
    UNUSED;
    Obj *o = obj(a[0], K_FIND);
    if (!o) return 0;
    for (u32 k = 0; k < o->count; k++) free(o->names[k]);
    free(o->names);
    o->kind = K_FREE;
    return 1;
}

/* ---- registry: one text file, "name type hex" per line ---- */
typedef struct { char name[96]; u32 type, n; u8 *data; } RegVal;
static RegVal reg[64];
static u32 nreg;
static void reg_path(char *p, size_t n, const char *suffix) { snprintf(p, n, "%s/settings.txt%s", plat_save_dir(), suffix); }
/* The game unpacks each level it plays into {GUID}.tmp and leaves some behind; space on the console is limited. */
static void remove_temporary(void) {
    DIR *d = opendir(plat_save_dir());
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        size_t n = strlen(e->d_name);
        char p[600];
        if (n != 40 || strcmp(e->d_name + 36, ".tmp")) continue;
        snprintf(p, sizeof p, "%s/%s", plat_save_dir(), e->d_name);
        remove(p);
    }
    closedir(d);
}
static void reg_load(void) {
    char p[600], line[70000];
    reg_path(p, sizeof p, "");
    FILE *f = fopen(p, "r");
    if (!f) return;
    while (nreg < 64 && fgets(line, sizeof line, f)) {
        RegVal *v = &reg[nreg];
        int off = 0;
        if (sscanf(line, "%95s %u %u %n", v->name, &v->type, &v->n, &off) < 3 || !off || v->n > 32768 || strlen(line + off) < 2 * v->n) continue;
        v->data = malloc(v->n + 1);
        for (u32 k = 0; k < v->n; k++) { unsigned x = 0; sscanf(line + off + 2 * k, "%2x", &x); v->data[k] = (u8)x; }
        nreg++;
    }
    fclose(f);
}
static void reg_save(void) { /* write aside, then rename: a crash cannot lose settings */
    char p[600], t[600];
    reg_path(p, sizeof p, ""); reg_path(t, sizeof t, ".new");
    FILE *f = fopen(t, "w");
    if (!f) { rt_log("cannot save settings: %s", strerror(errno)); return; }
    for (u32 k = 0; k < nreg; k++) {
        fprintf(f, "%s %u %u ", reg[k].name, reg[k].type, reg[k].n);
        for (u32 j = 0; j < reg[k].n; j++) fprintf(f, "%02x", reg[k].data[j]);
        fputc('\n', f);
    }
    if (fclose(f) == 0) rename(t, p);
}
static void reg_name(u32 w, char *out) { if (w && gr16(w)) win32_utf8(w, out, 96); else strcpy(out, "(default)"); for (char *s = out; *s; s++) if (*s == ' ') *s = '_'; }
F(RegOpenKeyExW) { UNUSED; char n[256]; win32_utf8(a[1], n, sizeof n); if (!nreg) return 2; gw32(a[4], 0x5000); return 0; }
F(RegCreateKeyExW) { UNUSED; gw32(a[7], 0x5000); if (a[8]) gw32(a[8], nreg ? 2 : 1); return 0; }
F(RegCloseKey) { UNUSED; return 0; }
F(RegQueryValueExW) { /* key, name, res, type, data, size */
    UNUSED;
    char n[96];
    reg_name(a[1], n);
    for (u32 k = 0; k < nreg; k++) if (!strcmp(reg[k].name, n)) {
        if (a[3]) gw32(a[3], reg[k].type);
        u32 cap = a[5] ? gr32(a[5]) : 0;
        if (a[5]) gw32(a[5], reg[k].n);
        if (!a[4]) return 0;
        if (cap < reg[k].n) return 234;
        memcpy(G8(a[4]), reg[k].data, reg[k].n);
        return 0;
    }
    return 2;
}
F(RegSetValueExW) { /* key, name, res, type, data, size */
    UNUSED;
    char n[96];
    reg_name(a[1], n);
    u32 k;
    for (k = 0; k < nreg && strcmp(reg[k].name, n); k++) {}
    if (k == 64 || a[5] > 32768) return 14;
    if (k == nreg) { nreg++; strcpy(reg[k].name, n); reg[k].data = NULL; }
    reg[k].type = a[3];
    reg[k].n = a[5];
    reg[k].data = realloc(reg[k].data, a[5] + 1);
    memcpy(reg[k].data, G8(a[4]), a[5]);
    reg_save();
    return 0;
}

/* ---- window and messages ---- */
int win32_client_w = 640, win32_client_h = 480;
static u32 wndproc, hwnd;
static struct { u32 m, w, l; } mq[256];
static u32 mq_r, mq_w;
static u32 mouse_x, mouse_y, mouse_buttons;
static int quit_posted;
static u32 quit_code;
static void post(u32 m, u32 w, u32 l) { if (mq_w - mq_r < 256) { mq[mq_w % 256].m = m; mq[mq_w % 256].w = w; mq[mq_w++ % 256].l = l; } }
static u32 scan_to_vk(int s) {
    static const u8 t[0x54] = {0,0x1b,'1','2','3','4','5','6','7','8','9','0',0xbd,0xbb,8,9,'Q','W','E','R','T','Y','U','I','O','P',0xdb,0xdd,13,0x11,
        'A','S','D','F','G','H','J','K','L',0xba,0xde,0xc0,0x10,0xdc,'Z','X','C','V','B','N','M',0xbc,0xbe,0xbf,0x10,0x6a,0x12,0x20,0x14,
        0x70,0x71,0x72,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x90,0x91,0x67,0x68,0x69,0x6d,0x64,0x65,0x66,0x6b,0x61,0x62,0x63,0x60,0x6e};
    if (s < 0x54) return t[s];
    switch (s) {
    case 0x57: return 0x7a; case 0x58: return 0x7b; case 0x9c: return 13; case 0x9d: return 0x11; case 0xb8: return 0x12;
    case 0xc7: return 0x24; case 0xc8: return 0x26; case 0xc9: return 0x21; case 0xcb: return 0x25; case 0xcd: return 0x27;
    case 0xcf: return 0x23; case 0xd0: return 0x28; case 0xd1: return 0x22; case 0xd2: return 0x2d; case 0xd3: return 0x2e; }
    return 0;
}
static int next_event(PlatEvent *e) {
    static u64 last;
    if (plat_poll(e) || pads_next(e)) return 1;
    u64 now = plat_time_us();
    if (now - last < 4000) return 0;
    last = now;
    PadState pads[MAX_PADS] = {0};
    u8 keys[4][6];
    plat_pads(pads);
    pads_update(pads, (const u8(*)[6])keys, game_local_keys(keys), dinput_polled(), now);
    return pads_next(e);
}
void win32_pump(void) {
    PlatEvent e;
    while (next_event(&e)) {
        switch (e.type) {
        case PE_KEY:
            dinput_key(e.a, e.b);
            post(e.b ? 0x100 : 0x101, scan_to_vk(e.a), 1u | (u32)(e.a & 0x7f) << 16 | (e.a & 0x80 ? 1u << 24 : 0) | (e.b ? 0 : 3u << 30));
            break;
        case PE_CHAR: post(0x102, (u32)e.a, 1); break;
        case PE_MOUSE_MOVE: mouse_x = (u32)e.a; mouse_y = (u32)e.b; post(0x200, mouse_buttons, mouse_y << 16 | (mouse_x & 0xffff)); break;
        case PE_MOUSE_BUTTON:
            if (e.b) mouse_buttons |= 1u << e.a; else mouse_buttons &= ~(1u << e.a);
            post((e.a ? 0x204u : 0x201u) + (e.b ? 0 : 1), mouse_buttons, mouse_y << 16 | (mouse_x & 0xffff));
            break;
        case PE_QUIT: post(0x10, 0, 0); break;
        }
    }
}
int win32_quitting(void) { return quit_posted; }
F(RegisterClassExW) { UNUSED; wndproc = gr32(a[0] + 8); return 0xc001; }
F(CreateWindowExW) {
    hwnd = 0x10010;
    u32 cs = mem_alloc(48);
    static const u8 order[12] = {11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0};
    for (u32 k = 0; k < 12; k++) gw32(cs + 4 * k, a[order[k]]);
    rt_log("window %ux%u style %08x", a[6], a[7], a[3]);
    if ((s32)a[6] > 0) { win32_client_w = (int)a[6]; win32_client_h = (int)a[7]; }
    u32 v[4] = {hwnd, 0x81, 0, cs};
    rt_guest_call(c, wndproc, 4, v);
    v[1] = 1;
    u32 r = rt_guest_call(c, wndproc, 4, v);
    mem_free(cs);
    if (r == 0xffffffffu) return 0;
    post(0x18, 1, 0);
    post(0x1c, 1, 0);
    post(0x6, 1, 0);
    post(0x7, 0, 0);
    post(0x5, 0, (u32)win32_client_h << 16 | (u32)win32_client_w);
    post(0xf, 0, 0);
    return hwnd;
}
F(DestroyWindow) { u32 v[4] = {a[0], 2, 0, 0}; rt_guest_call(c, wndproc, 4, v); v[1] = 0x82; rt_guest_call(c, wndproc, 4, v); return 1; }
F(DefWindowProcW) { if (a[1] == 0x10) return h_DestroyWindow(c, a); return a[1] == 0x81 ? 1 : 0; }
F(PeekMessageW) { /* msg, hwnd, min, max, remove */
    int drew = ddraw_frame_end();
    win32_pump();
    game_scroll(c);
    if (mq_r == mq_w) {
        if (!drew && !quit_posted) plat_sleep_us(500); /* the original spins at full speed */
        if (!quit_posted) return 0;
        memset(G8(a[0]), 0, 28);
        gw32(a[0] + 4, 0x12); gw32(a[0] + 8, quit_code);
        return 1;
    }
    gw32(a[0], hwnd); gw32(a[0] + 4, mq[mq_r % 256].m); gw32(a[0] + 8, mq[mq_r % 256].w); gw32(a[0] + 12, mq[mq_r % 256].l);
    gw32(a[0] + 16, h_GetTickCount(c, a)); gw32(a[0] + 20, mouse_x); gw32(a[0] + 24, mouse_y);
    if (a[4] & 1) mq_r++;
    return 1;
}
F(TranslateMessage) { UNUSED; return 0; } /* platforms send characters themselves */
F(DispatchMessageW) { if (!gr32(a[0]) || !wndproc) return 0; u32 v[4]; memcpy(v, G8(a[0]), 16); return rt_guest_call(c, wndproc, 4, v); }
F(PostQuitMessage) { UNUSED; quit_posted = 1; quit_code = a[0]; return 0; }
F(MessageBoxW) { UNUSED; char t[1024], k[256]; win32_utf8(a[1], t, sizeof t); win32_utf8(a[2], k, sizeof k); rt_log("message box [%s] %s", k, t); return 1; }
F(SetCursor) { UNUSED; return 0; }
F(SetFocus) { UNUSED; return hwnd; }
F(GetClientRect) { UNUSED; gw32(a[1], 0); gw32(a[1] + 4, 0); gw32(a[1] + 8, (u32)win32_client_w); gw32(a[1] + 12, (u32)win32_client_h); return 1; }
F(ClientToScreen) { UNUSED; return 1; }
F(SetWindowPos) { UNUSED; rt_log("SetWindowPos %d,%d %dx%d flags %x", (s32)a[2], (s32)a[3], (s32)a[4], (s32)a[5], a[6]); if (!(a[6] & 1) && (s32)a[4] > 0) { win32_client_w = (int)a[4]; win32_client_h = (int)a[5]; } return 1; }
F(GetSystemMetrics) { UNUSED; switch (a[0]) { case 0: return (u32)win32_client_w; case 1: return (u32)win32_client_h; default: return 0; } }
F(GetStockObject) { UNUSED; return 0x900 + a[0]; }

/* ---- COM ---- */
int win32_guid_eq(u32 p, const char *hex) {
    char b[33];
    for (int k = 0; k < 16; k++) snprintf(b + 2 * k, 3, "%02x", *G8(p + (u32)k));
    return !strcasecmp(b, hex);
}
u32 com_vtable(const char *prefix, const char *const *names, const HleFn *fns, const u8 *nargs, u32 n) {
    u32 v = mem_alloc(4 * n);
    for (u32 k = 0; k < n; k++) {
        char *full = malloc(strlen(prefix) + strlen(names[k]) + 3);
        sprintf(full, "%s::%s", prefix, names[k]);
        gw32(v + 4 * k, rt_hle(full, fns[k] ? fns[k] : com_unimplemented, nargs[k]));
    }
    return v;
}
F(CoInitialize) { UNUSED; return 0; }
F(CoCreateInstance) { /* clsid, outer, ctx, iid, out */
    UNUSED;
    gw32(a[4], 0);
    if (win32_guid_eq(a[0], "46d9d447e862cf1193bc444553540000")) { gw32(a[4], dsound_create()); return 0; }
    if (win32_guid_eq(a[0], "206debd12389d0119d9700a0c90a43cb")) { gw32(a[4], dplay_create()); return 0; }
    if (win32_guid_eq(a[0], "10f8e82fa5b2d011a7870000f803abfc")) { gw32(a[4], dplay_lobby_create()); return 0; }
    rt_log("CoCreateInstance {%08x-...}: class not registered", gr32(a[0]));
    return 0x80040154u;
}

void win32_init(void) {
#define A(n, k) win32_add(#n, h_##n, k)
    A(MultiByteToWideChar, 6); A(WideCharToMultiByte, 8); A(lstrlenA, 1); A(lstrlenW, 1);
    A(GetProcessHeap, 0); A(HeapCreate, 3); A(HeapDestroy, 1); A(HeapAlloc, 3); A(HeapFree, 3); A(HeapSize, 3); A(HeapReAlloc, 4);
    A(VirtualAlloc, 4); A(VirtualFree, 3); A(LocalFree, 1);
    A(CloseHandle, 1); A(CreateEventW, 4); A(SetEvent, 1); A(WaitForSingleObject, 2);
    A(InitializeCriticalSection, 1); A(InitializeCriticalSectionAndSpinCount, 2); A(DeleteCriticalSection, 1); A(EnterCriticalSection, 1); A(LeaveCriticalSection, 1);
    A(InterlockedIncrement, 1); A(InterlockedDecrement, 1); A(InterlockedExchange, 2);
    A(CreateThread, 6); A(ExitThread, 1); A(GetExitCodeThread, 2); A(GetCurrentThreadId, 0); A(GetCurrentProcessId, 0); A(GetCurrentProcess, 0); A(Sleep, 1);
    A(TlsAlloc, 0); A(TlsFree, 1); A(TlsGetValue, 1); A(TlsSetValue, 2); A(GetLastError, 0); A(SetLastError, 1);
    A(ExitProcess, 1); A(TerminateProcess, 2); A(GetVersionExA, 1); A(GetStartupInfoA, 1); A(GetCommandLineA, 0); A(GetCommandLineW, 0);
    A(GetEnvironmentStrings, 0); A(GetEnvironmentStringsW, 0); A(FreeEnvironmentStringsA, 1); A(FreeEnvironmentStringsW, 1);
    A(GetModuleFileNameA, 3); A(GetModuleFileNameW, 3); A(GetModuleHandleA, 1); A(LoadLibraryA, 1); A(GetProcAddress, 2);
    A(GetStdHandle, 1); A(GetFileType, 1); A(SetHandleCount, 1); A(SetStdHandle, 2); A(GetConsoleMode, 2);
    win32_add("GetConsoleCP", h_zero0, 0); win32_add("GetConsoleOutputCP", h_zero0, 0);
    win32_add("WriteConsoleA", h_WriteConsole, 5); win32_add("WriteConsoleW", h_WriteConsole, 5);
    A(IsDebuggerPresent, 0); A(SetUnhandledExceptionFilter, 1); A(UnhandledExceptionFilter, 1); A(GetComputerNameW, 2); A(FormatMessageW, 7);
    A(GetACP, 0); A(GetOEMCP, 0); A(GetThreadLocale, 0); A(GetCPInfo, 2); A(GetLocaleInfoA, 4); A(GetStringTypeW, 4); A(GetStringTypeA, 5); A(LCMapStringW, 6); A(LCMapStringA, 6);
    A(GetTickCount, 0); win32_add("timeGetTime", h_GetTickCount, 0); A(QueryPerformanceCounter, 1); A(GetSystemTimeAsFileTime, 1); A(GetLocalTime, 1);
    A(CreateFileW, 7); A(CreateFileA, 7); A(ReadFile, 5); A(WriteFile, 5); A(SetFilePointer, 4); A(GetFileSize, 2); A(SetEndOfFile, 1); A(FlushFileBuffers, 1);
    A(LockFile, 5); win32_add("UnlockFile", h_LockFile, 5); A(DeleteFileW, 1); A(GetFileAttributesW, 1); A(GetTempPathW, 2);
    A(FindFirstFileW, 2); A(FindNextFileW, 2); A(FindClose, 1);
    A(RegOpenKeyExW, 5); A(RegCreateKeyExW, 9); A(RegCloseKey, 1); A(RegQueryValueExW, 6); A(RegSetValueExW, 6);
    A(RegisterClassExW, 1); A(CreateWindowExW, 12); A(DestroyWindow, 1); A(DefWindowProcW, 4); A(PeekMessageW, 5); A(TranslateMessage, 1); A(DispatchMessageW, 1);
    A(PostQuitMessage, 1); A(MessageBoxW, 4); A(SetCursor, 1); A(SetFocus, 1); A(GetClientRect, 2); A(ClientToScreen, 2); A(SetWindowPos, 7); A(GetSystemMetrics, 1); A(GetStockObject, 1);
    A(CoInitialize, 1); win32_add("CoUninitialize", h_zero0, 0); A(CoCreateInstance, 5);
    cmd_a = static_a("\"" GAME_DIR "bulanci.exe\""); cmd_w = static_w("\"" GAME_DIR "bulanci.exe\"");
    env_a = static_a("PATH=C:\\"); env_w = static_w("PATH=C:\\");
    remove_temporary();
    reg_load();
    ddraw_init();
    dsound_init();
    dinput_init();
    dplay_init();
}
