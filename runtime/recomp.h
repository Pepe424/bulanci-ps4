/* Contract between generated code and the runtime. See docs/ARCHITECTURE.md. */
#ifndef RECOMP_H
#define RECOMP_H
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef long double f80; /* x87 extended on every supported target */
_Static_assert(sizeof(f80) == 16 && __LDBL_MANT_DIG__ == 64, "target needs x87 long double");
typedef union { u32 u[4]; u64 q[2]; float f[4]; double d[2]; } Xmm;
typedef struct EhFrame { jmp_buf jb; struct EhFrame *prev; u32 esp, top; } EhFrame;
typedef struct Cpu {
    u32 eax, ecx, edx, ebx, esp, ebp, esi, edi;
    u32 fs, df, eflags_id, top, sw, cw, mxcsr;
    u32 retaddr, resume, last_error, thread_id;
    f80 st[8];
    Xmm xmm[8];
    EhFrame *eh;
} Cpu;
typedef void (*RtFn)(Cpu *);
typedef struct { u32 addr; RtFn fn; } RtFunc;
typedef struct { u32 slot; const char *dll, *name; } RtImport;
typedef struct { u32 va, file, size; } RtSection;
extern const RtFunc rt_funcs[]; extern const RtImport rt_imports[]; extern const RtSection rt_sections[];
extern const u32 rt_nfuncs, rt_nimports, rt_nsections, rt_ncontinuations, rt_continuations[], rt_nseh_blocks, rt_seh_blocks[];
extern const u32 rt_text_lo, rt_text_hi, rt_entry, rt_image_base, rt_image_size;
extern const char rt_exe_sha256[];
extern u8 *g_mem;

/* Guest memory: unaligned, aliasing accesses relative to the arena. */
#define RT_T(n, t) typedef struct { t v; } __attribute__((packed, may_alias)) n
RT_T(RtU8, u8); RT_T(RtU16, u16); RT_T(RtU32, u32); RT_T(RtU64, u64); RT_T(RtF, float); RT_T(RtD, double); RT_T(RtX, Xmm);
#define RT_M(t, a) (((t *)(m + (u32)(a)))->v)
#define L8(a) RT_M(RtU8, a)
#define L16(a) RT_M(RtU16, a)
#define L32(a) RT_M(RtU32, a)
#define L64(a) RT_M(RtU64, a)
#define LX(a) RT_M(RtX, a)
#define LFS(a) RT_M(RtF, a)
#define LFD(a) RT_M(RtD, a)
#define LF32(a) ((f80)RT_M(RtF, a))
#define LF64(a) ((f80)RT_M(RtD, a))
#define LF80(a) rt_ld80(m + (u32)(a))
#define S8(a, x) (RT_M(RtU8, a) = (u8)(x))
#define S16(a, x) (RT_M(RtU16, a) = (u16)(x))
#define S32(a, x) (RT_M(RtU32, a) = (u32)(x))
#define S64(a, x) (RT_M(RtU64, a) = (u64)(x))
#define SX(a, x) (RT_M(RtX, a) = (x))
#define SF32(a, x) (RT_M(RtF, a) = (float)(x))
#define SF64(a, x) (RT_M(RtD, a) = (double)(x))
#define SF80(a, x) rt_st80(m + (u32)(a), (x))
static inline f80 rt_ld80(const u8 *p) { f80 r = 0; __builtin_memcpy(&r, p, 10); return r; }
static inline void rt_st80(u8 *p, f80 v) { __builtin_memcpy(p, &v, 10); }
#define RT_P(a) ((u32 *)(m + (u32)(a)))
#define XCHG32(a, x) __atomic_exchange_n(RT_P(a), (x), __ATOMIC_SEQ_CST)
#define LOCK_ADD(a, x) __atomic_fetch_add(RT_P(a), (x), __ATOMIC_SEQ_CST)
#define LOCK_SUB(a, x) __atomic_fetch_sub(RT_P(a), (x), __ATOMIC_SEQ_CST)
#define LOCK_AND(a, x) __atomic_fetch_and(RT_P(a), (x), __ATOMIC_SEQ_CST)
#define LOCK_OR(a, x) __atomic_fetch_or(RT_P(a), (x), __ATOMIC_SEQ_CST)
#define LOCK_XOR(a, x) __atomic_fetch_xor(RT_P(a), (x), __ATOMIC_SEQ_CST)
#define CAS32(a, old, new_) ({ u32 o_ = (old); __atomic_compare_exchange_n(RT_P(a), &o_, (new_), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); o_; })

#define PARITY(x) ((u32)!__builtin_parity((u8)(x)))
#define ENTER() u8 *const m = g_mem; u32 cf = 0, zf = 0, sf = 0, of = 0, pf = 0, fa = 0, fb = 0, fr = 0; \
    u32 eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, esi = c->esi, edi = c->edi; \
    (void)m; (void)cf; (void)zf; (void)sf; (void)of; (void)pf; (void)fa; (void)fb; (void)fr
#define SAVE() (c->eax = eax, c->ecx = ecx, c->edx = edx, c->ebx = ebx, c->esp = esp, c->ebp = ebp, c->esi = esi, c->edi = edi)
#define LOAD() (eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esp = c->esp, ebp = c->ebp, esi = c->esi, edi = c->edi)
#ifdef RT_CHECKS /* every guest return must go back to its caller */
#define NOTERET() (c->retaddr = L32(esp))
#define CHECKRET(a) do { if (c->retaddr != (a)) rt_bad_return(c, a); } while (0)
#else
#define NOTERET() ((void)0)
#define CHECKRET(a) ((void)0)
#endif

/* A function a C++ catch or longjmp can resume in. The resumed code is a separate
 * generated function running on the same guest frame; it returns for this one. */
#define EHFRAME() EhFrame eh_; eh_.prev = c->eh; eh_.esp = esp; eh_.top = c->top; c->eh = &eh_; \
    if (setjmp(eh_.jb)) { rt_resume(c); c->eh = eh_.prev; return; }
#define EHLEAVE() (c->eh = eh_.prev)

#define ST(i) c->st[(c->top + (i)) & 7]
#define FPUSH(x) do { f80 v_ = (x); c->top = (c->top - 1) & 7; c->st[c->top] = v_; } while (0)
#define FPOP() (c->top = (c->top + 1) & 7)
#define FSW() ((c->sw & ~0x3800u) | (c->top << 11))
#define FCMP(a, b) do { f80 x_ = (a), y_ = (b); c->sw = (c->sw & ~0x4700u) | (x_ > y_ ? 0 : x_ < y_ ? 0x100u : x_ == y_ ? 0x4000u : 0x4500u); } while (0)
#define RT_PI 3.14159265358979323846264338327950288L
#define RT_L2E 1.44269504088896340735992468100189214L
#define RT_L2T 3.32192809488736234787031942948939018L
#define RT_LG2 0.301029995663981195213738894724493027L
#define RT_LN2 0.693147180559945309417232121458176568L
/* Real x87 instructions: same results as the original hardware path. */
#define RT_X1(n, s) static inline f80 rt_##n(f80 x) { __asm__(s : "+t"(x)); return x; }
RT_X1(fsqrt, "fsqrt") RT_X1(frndint, "frndint") RT_X1(fsin, "fsin") RT_X1(fcos, "fcos") RT_X1(f2xm1, "f2xm1")
static inline f80 rt_fptan(f80 x) { f80 one, r; __asm__("fptan" : "=t"(one), "=u"(r) : "0"(x)); return r; }
static inline f80 rt_fpatan(f80 x, f80 y) { f80 r; __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
static inline f80 rt_fyl2x(f80 x, f80 y) { f80 r; __asm__("fyl2x" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
static inline f80 rt_fscale(f80 x, f80 y) { __asm__("fscale" : "+t"(x) : "u"(y)); return x; }
static inline f80 rt_fprem(f80 x, f80 y, u32 *sw) { u16 s; __asm__("fprem; fnstsw %1" : "+t"(x), "=a"(s) : "u"(y)); *sw = (*sw & ~0x4700u) | (s & 0x4700); return x; }
static inline f80 rt_fprem1(f80 x, f80 y, u32 *sw) { u16 s; __asm__("fprem1; fnstsw %1" : "+t"(x), "=a"(s) : "u"(y)); *sw = (*sw & ~0x4700u) | (s & 0x4700); return x; }
static inline f80 rt_fxtract_sig(f80 x) { f80 e, s; __asm__("fxtract" : "=t"(s), "=u"(e) : "0"(x)); return s; }
static inline f80 rt_fxtract_exp(f80 x) { f80 e, s; __asm__("fxtract" : "=t"(s), "=u"(e) : "0"(x)); return e; }
static inline u32 rt_fxam(f80 x) { u16 s; __asm__("fxam; fnstsw %0" : "=a"(s) : "t"(x)); return s & 0x4700; }
static inline u16 rt_fist16(f80 x) { s16 r; __asm__("fistps %0" : "=m"(r) : "t"(x) : "st"); return (u16)r; }
static inline u32 rt_fist32(f80 x) { s32 r; __asm__("fistpl %0" : "=m"(r) : "t"(x) : "st"); return (u32)r; }
static inline u64 rt_fist64(f80 x) { s64 r; __asm__("fistpll %0" : "=m"(r) : "t"(x) : "st"); return (u64)r; }
static inline u32 rt_cvttsd2si(double x) { return x > -2147483649.0 && x < 2147483648.0 ? (u32)(s32)x : 0x80000000u; }
static inline void rt_fldcw(Cpu *c, u32 v) { u16 w = (u16)(v | 0x3f); c->cw = v & 0xffff; __asm__("fldcw %0" : : "m"(w)); }

void rt_call(Cpu *c, u32 target);
void rt_jump(Cpu *c, u32 target);
void rt_resume(Cpu *c);
_Noreturn void rt_trap(Cpu *c, u32 at, const char *why);
_Noreturn void rt_bad_return(Cpu *c, u32 expected);
void rt_divide_error(Cpu *c, u32 at);
void rt_cpuid(u32 *a, u32 *b, u32 *c, u32 *d);
u64 rt_rdtsc(void);
void rt_rep_movs(Cpu *c, u32 di, u32 si, u32 n, u32 w);
void rt_rep_stos(Cpu *c, u32 di, u32 v, u32 n, u32 w);
#endif
