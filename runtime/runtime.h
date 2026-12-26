/* Services shared by the runtime, the compatibility layer and the platforms. */
#ifndef RUNTIME_H
#define RUNTIME_H
#include "recomp.h"
#include <stdio.h>
#define ARENA_SIZE 0x10000000u /* 256 MB of guest address space */
#define HLE_BASE 0x00600000u   /* guest addresses standing for native functions; never mapped */
#define HEAP_BASE 0x01000000u
typedef u32 (*HleFn)(Cpu *c, const u32 *a);

void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int rt_init(const char *exe_path);
void rt_run(void);
/* Register a native function taking n stdcall arguments; returns its guest address. */
u32 rt_hle(const char *name, HleFn fn, u32 nargs);
u32 rt_guest_call(Cpu *c, u32 fn, u32 nargs, const u32 *args);
Cpu *rt_new_cpu(u32 stack_size);
void rt_free_cpu(Cpu *c);
Cpu *rt_current(void);
void rt_raise(Cpu *c, u32 code, u32 flags, u32 nargs, u32 args);

u32 mem_alloc(u32 size);           /* 16-byte aligned, 0 when full */
void mem_free(u32 p);
u32 mem_size(u32 p);
void mem_stats(u32 *used, u32 *peak);

#define G8(a) (g_mem + (u32)(a))
static inline u32 gr32(u32 a) { u32 v; __builtin_memcpy(&v, g_mem + a, 4); return v; }
static inline void gw32(u32 a, u32 v) { __builtin_memcpy(g_mem + a, &v, 4); }
static inline u16 gr16(u32 a) { u16 v; __builtin_memcpy(&v, g_mem + a, 2); return v; }
static inline void gw16(u32 a, u16 v) { __builtin_memcpy(g_mem + a, &v, 2); }
#endif
