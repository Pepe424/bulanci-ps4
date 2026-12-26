"""Run original machine code in Unicorn (tests only, never shipped) and record what it did.
usage: vectors.py functions EXE GENERATED OUT        whole functions of the game, registers + memory + st0
       vectors.py instructions EXE GENERATED OUT CODE_C   every instruction form the game uses, with flags"""
import json, os, random, re, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../tools/recompiler"))
import recomp
from unicorn import *
from unicorn.x86_const import *
SCR, STK, SIZE, CODE, FLAGS = 0x02000000, 0x03000000, 0x20000, 0x04000000, 0x02000000 + 0x1fff0
TEB, RET = STK + SIZE - 0x1000, 0x05000000
DATA = (0x4ae000, 0xc200)
R = [UC_X86_REG_EAX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_EBX, UC_X86_REG_ESP, UC_X86_REG_EBP, UC_X86_REG_ESI, UC_X86_REG_EDI]
EDGE = [0, 1, 2, 7, 31, 32, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xfffffffe, 0xffffffff]
mode, exe, gen, out = sys.argv[1:5]
img = recomp.Image(exe)
rep = json.load(open(f"{gen}/report.json"))

def value(r, ptr):
    k = r.random()
    if k < ptr: return SCR + 0x4000 + (r.randrange(0x8000) & ~3)
    if k < ptr + .3: return r.choice(EDGE)
    if k < ptr + .5: return r.randrange(64)
    if k < ptr + .6: return struct.unpack("<I", struct.pack("<f", r.uniform(-1000, 1000)))[0]
    return r.getrandbits(32)
def block(r, n, ptr): return b"".join(struct.pack("<I", value(r, ptr)) for _ in range(n // 4))

def image(k):
    r = random.Random(k)
    ptr = .97 if k % 2 else .3 + k / 20
    scr, stk = block(r, SIZE, ptr), bytearray(block(r, SIZE, ptr))
    scr = struct.pack("<6f", *(r.uniform(-900, 900) for _ in range(6))) + scr[24:] # x87 operands for single instructions
    stk[-0x1000:] = struct.pack("<3I", 0xffffffff, TEB, STK).ljust(0x1000, b"\0")
    stk[SIZE - 0x1400:SIZE - 0x13fc] = struct.pack("<I", RET)
    return scr, bytes(stk)
POOL = [image(k) for k in range(12)] # memory contents shared by all runs

class Machine:
    code = b""
    def fresh(self): # Unicorn keeps stale state after a fault or a stop inside a hook
        self.u = None
        self.__init__()
    def __init__(self):
        self.u = u = Uc(UC_ARCH_X86, UC_MODE_32)
        u.mem_map(0x400000, (img.size + 0xfff) & ~0xfff); u.mem_write(0x400000, img.data)
        for a in (SCR, STK): u.mem_map(a, SIZE)
        u.mem_map(CODE, 0x100000); u.mem_map(RET, 0x1000)
        u.mem_write(RET + 16, b"\xdb\x3d" + struct.pack("<I", FLAGS - 16)) # fstp tbyte ptr
        # A flat GDT with fs pointing at the thread block.
        u.mem_map(0x06000000, 0x1000)
        d = lambda b, l, acc: struct.pack("<Q", (l & 0xffff) | (b & 0xffffff) << 16 | acc << 40 | ((l >> 16) & 15) << 48 | 0xc << 52 | (b >> 24) << 56)
        u.mem_write(0x06000000, bytes(8) + d(0, 0xfffff, 0x9b) + d(0, 0xfffff, 0x93) + d(TEB, 0xfffff, 0x93))
        u.reg_write(UC_X86_REG_GDTR, (0, 0x06000000, 31, 0))
        for s in (UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS): u.reg_write(s, 0x10)
        u.reg_write(UC_X86_REG_FS, 0x18)
        u.mem_write(CODE, self.code)
        self.ctx = u.context_save()
        self.data = bytes(img.data[DATA[0] - img.base:DATA[0] - img.base + DATA[1]])
        self.w, self.bad = [], False
        u.hook_add(UC_HOOK_MEM_WRITE, self.on_write)
        u.hook_add(UC_HOOK_MEM_READ, self.on_read)
        u.hook_add(UC_HOOK_INSN, self.on_odd, None, 1, 0, UC_X86_INS_CPUID)
    def on_write(self, u, acc, a, n, v, _):
        self.w.append((a, n))
        if not any(b <= a and a + n <= b + s for b, s in ((SCR, SIZE), (STK, SIZE), DATA)): self.bad = True; u.emu_stop()
    def on_read(self, u, acc, a, n, v, _):
        # Only memory that the replay has too. The start of .rdata is the import table.
        if not (SCR <= a <= SCR + SIZE - n or STK <= a <= STK + SIZE - n or 0x401000 <= a <= 0x47f000 - n or 0x47f400 <= a <= DATA[0] + DATA[1] - n): self.bad = True; u.emu_stop()
    def on_odd(self, u, *_): self.bad = True; u.emu_stop(); return 1
    def run(self, entry, seed, ptr, limit):
        r, u = random.Random(seed), self.u
        scr, stk = POOL[seed % 12]
        u.context_restore(self.ctx)
        u.mem_write(DATA[0], self.data)
        sp = TEB - 0x400
        regs = [value(r, ptr) for _ in R]; regs[4] = sp
        u.mem_write(SCR, scr); u.mem_write(STK, stk)
        for k, v in zip(R, regs): u.reg_write(k, v)
        u.reg_write(UC_X86_REG_EFLAGS, 2); u.reg_write(UC_X86_REG_FPCW, 0x27f); u.reg_write(UC_X86_REG_FPTAG, 0xffff); u.reg_write(UC_X86_REG_FPSW, 0); u.reg_write(UC_X86_REG_MXCSR, 0x1f80)
        self.w, self.bad = [], False
        try: u.emu_start(entry, RET, count=limit)
        except UcError: self.bad = True
        if self.bad or u.reg_read(UC_X86_REG_EIP) != RET: self.fresh(); return None
        # Return values are only comparable when the function kept its own stack frame in order.
        end = [u.reg_read(k) for k in R]
        top = (u.reg_read(UC_X86_REG_FPSW) >> 11) & 7
        m = e = 0
        if top == 7: # the binding loses the exponent of st0, so let the machine store it
            keep, self.w = self.w, []
            old = bytes(u.mem_read(FLAGS - 16, 12))
            u.emu_start(RET + 16, 0, count=1)
            m, e = struct.unpack("<QH", u.mem_read(FLAGS - 16, 10))
            u.mem_write(FLAGS - 16, old); self.w = keep
        writes = {}
        for a, n in self.w:
            for x in range(a & ~3, a + n, 4): writes[x] = struct.unpack("<I", u.mem_read(x, 4))[0]
        return struct.pack("<II8I", entry, seed % 12, *regs) + struct.pack("<8IIQII", *end, top, m, e, len(writes)) + b"".join(struct.pack("<II", *x) for x in sorted(writes.items()))

m = Machine()
n = 0
with open(out, "wb") as f:
    for x in POOL: f.write(x[0] + x[1])
    if mode == "functions":
        done = set()
        misread = {int(x[0], 16) for x in rep["unsupported"]} # data taken for code
        for a in sorted({int(x, 16) for x in rep["entries"]} - misread):
            for seed in range(6):
                v = m.run(a, a * 12 + seed, [.75, .5, .9, .3, .6, .95][seed], 20000)
                if v: f.write(v); n += 1; done.add(a)
        print(f"{n} runs of {len(done)} functions out of {len(rep['entries'])} recorded")
    else:
        an = recomp.Analyzer(img)
        forms = {}
        an.discover([])
        for fn, (ins, _) in an.funcs.items():
            for i in ins.values():
                if i is None or i.mnemonic.startswith(("j", "call", "ret", "loop", "int", "cpuid", "rdtsc", "hlt", "std", "pushfd", "popfd", "leave", "fldcw", "fldenv", "fnstenv")): continue
                if re.search(r"\b[cdefgs]s$|^[cdefgs]s\b", i.op_str): continue # selector values differ on purpose
                shape = re.sub(r"0x[0-9a-f]+|\b\d+\b", "N", i.op_str)
                forms.setdefault((i.mnemonic, shape), {})[bytes(i.bytes)] = 1
        code, items = bytearray(), []
        for (mn, shape), enc in sorted(forms.items()):
            for b in list(enc)[:3]:
                if "esp" in shape and not re.search(r"\[esp|push|pop", mn + shape): continue
                items.append((CODE + len(code), mn, b)); 
                at = lambda op, a: op + struct.pack("<I", a)
                if mn[0] == "f": # with six values loaded; two are stored afterwards, then the status word
                    b = b"".join(at(b"\xd9\x05", SCR + 4 * k) for k in range(6)) + b + at(b"\xdd\x3d", FLAGS + 4) + at(b"\xdb\x3d", FLAGS - 32) + at(b"\xdb\x3d", FLAGS - 48)
                code += b + at(b"\x9c\x8f\x05", FLAGS) + b"\xc3"
                code += b"\xcc" * (-len(code) % 16)
        m.code = bytes(code); m.fresh()
        class Synth(recomp.Image):
            def __init__(self): self.base, self.data, self.size, self.text, self.imports = CODE, bytes(code), len(code), (CODE, CODE + len(code)), []
            entry = CODE
        sa = recomp.Analyzer(Synth()); sa.hooks, sa.hooked = {}, set()
        for a, _, _ in items: sa.funcs[a] = None
        for a, _, _ in items: sa.entries[a] = "test"
        for a, _, _ in items: sa.funcs[a] = sa.build(a)
        src, tab, skipped = ['#include "recomp.h"'], [], {}
        for a, mn, b in items:
            e = recomp.Emitter(sa, a, set()); body = e.emit()
            if e.unsupported: skipped[mn] = skipped.get(mn, 0) + 1; continue
            src.append(body); tab.append(a)
        src += ["typedef struct{u32 a;RtFn f;const char*n;}T; const T test_funcs[]={"] + [f'{{{a:#x}u,f_{a:08x},"{mn} {b.hex()}"}},' for a, mn, b in items if a in set(tab)] + ["{0,0,0}};"]
        open(sys.argv[5], "w").write("\n".join(src))
        seen = set()
        for a in tab:
            for seed in range(12):
                v = m.run(a, a * 12 + seed, .97 if seed % 2 else .2, 5000)
                if v: f.write(v); n += 1; seen.add(a)
        print(f"{n} runs of {len(seen)} instructions ({len(forms)} forms) recorded; not translatable: {skipped or 'none'}")
