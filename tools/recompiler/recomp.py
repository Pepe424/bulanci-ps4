#!/usr/bin/env python3
"""Static recompiler: 32-bit x86 PE executable -> C.

Every discovered guest function becomes one C function working on a Cpu struct and
a guest memory arena. See docs/ARCHITECTURE.md for the model.
"""
import argparse, collections, json, os, struct, sys
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
from capstone.x86 import *

CF, PF, AF, ZF, SF, OF = 1, 2, 4, 8, 16, 32
ALL = CF | PF | AF | ZF | SF | OF
FLAG_VARS = {CF: "cf", PF: "pf", ZF: "zf", SF: "sf", OF: "of"}

CC_USE = {"o": OF, "no": OF, "b": CF, "ae": CF, "e": ZF, "ne": ZF, "be": CF | ZF, "a": CF | ZF, "s": SF, "ns": SF,
          "p": PF, "np": PF, "l": SF | OF, "ge": SF | OF, "le": ZF | SF | OF, "g": ZF | SF | OF}
CC_FLAGS = {"o": "of", "no": "!of", "b": "cf", "ae": "!cf", "e": "zf", "ne": "!zf", "be": "(cf|zf)", "a": "!(cf|zf)",
            "s": "sf", "ns": "!sf", "p": "pf", "np": "!pf", "l": "(sf!=of)", "ge": "(sf==of)",
            "le": "(zf|(sf!=of))", "g": "(!zf&(sf==of))"}
R32 = ["eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"]
REG = {}
for _r in R32:
    REG[_r] = (_r, 4, 0)
for _r in ("ax", "cx", "dx", "bx", "sp", "bp", "si", "di"):
    REG[_r] = ("e" + _r, 2, 0)
for _r in "acdb":
    REG[_r + "l"] = (f"e{_r}x", 1, 0)
    REG[_r + "h"] = (f"e{_r}x", 1, 8)

UT = {1: "u8", 2: "u16", 4: "u32"}
ST = {1: "s8", 2: "s16", 4: "s32"}
CMPLIKE = {"cmp", "sub"}
LOGIC = {"test", "and", "or", "xor"}


class Unsupported(Exception):
    pass


def cc_of(mn):
    for p in ("set", "cmov", "j"):
        if mn.startswith(p) and mn[len(p):] in CC_USE:
            return mn[len(p):]
    return None


def flag_effect(i):
    """(used, defined and killed, may define) flag masks of an instruction."""
    m = i.mnemonic.split()[-1] if i.mnemonic.startswith(("rep", "lock")) else i.mnemonic
    cc = cc_of(m)
    if cc:
        return CC_USE[cc], 0, 0
    if m in ("add", "sub", "cmp", "neg", "test", "and", "or", "xor", "imul", "mul", "xadd", "cmpxchg",
             "comiss", "ucomiss", "comisd", "ucomisd", "fcomi", "fcomip", "fucomi", "fucomip", "fcompi", "fucompi"):
        return 0, ALL, 0
    if m in ("adc", "sbb"):
        return CF, ALL, 0
    if m in ("inc", "dec"):
        return 0, ALL & ~CF, 0
    if m in ("shl", "sal", "shr", "sar", "shld", "shrd"):
        if i.operands[-1].type == X86_OP_IMM or len(i.operands) == 1:
            n = 1 if len(i.operands) == 1 else i.operands[-1].imm & 31
            return (0, ALL, 0) if n else (0, 0, 0)
        return 0, 0, ALL
    if m in ("rol", "ror", "rcl", "rcr"):
        use = CF if m[1] == "c" else 0
        if len(i.operands) == 1 or (i.operands[-1].type == X86_OP_IMM and i.operands[-1].imm & 31):
            return use, CF | OF, 0
        return use, 0, CF | OF
    if m in ("cmpsb", "cmpsw", "scasb", "scasw", "scasd") or (m == "cmpsd" and is_string(i)):
        return 0, (0 if i.mnemonic.startswith("rep") else ALL), (ALL if i.mnemonic.startswith("rep") else 0)
    if m in ("bt", "bts", "btr", "btc", "clc", "stc"):
        return 0, CF, 0
    if m == "cmc":
        return CF, CF, 0
    if m in ("bsf", "bsr"):
        return 0, ZF, 0
    if m == "sahf":
        return 0, ALL & ~OF, 0
    if m == "lahf":
        return ALL & ~OF, 0, 0
    if m == "pushfd":
        return ALL, 0, 0
    if m == "popfd":
        return 0, ALL, 0
    if m in ("call", "ret"):
        return 0, ALL, 0
    return 0, 0, 0


def is_string(i):
    return all(o.type == X86_OP_MEM for o in i.operands)


class Image:
    def __init__(self, path):
        self.pe = pefile.PE(path)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        img = bytearray(self.pe.get_memory_mapped_image())
        self.size = self.pe.OPTIONAL_HEADER.SizeOfImage
        self.data = bytes(img.ljust(self.size, b"\0")[:self.size])
        self.entry = self.base + self.pe.OPTIONAL_HEADER.AddressOfEntryPoint
        self.sections = [(s.Name.rstrip(b"\0").decode(), self.base + s.VirtualAddress, s.Misc_VirtualSize, s.Characteristics)
                         for s in self.pe.sections]
        code = [s for s in self.sections if s[3] & 0x20000000]
        assert len(code) == 1, "expected one executable section"
        self.text = (code[0][1], code[0][1] + code[0][2])
        self.imports = []
        for d in self.pe.DIRECTORY_ENTRY_IMPORT:
            for f in d.imports:
                self.imports.append((f.address, d.dll.decode().lower(), f.name.decode() if f.name else f"ord{f.ordinal}"))

    def u32(self, a):
        o = a - self.base
        return struct.unpack_from("<I", self.data, o)[0] if 0 <= o <= self.size - 4 else None

    def in_text(self, a):
        return a is not None and self.text[0] <= a < self.text[1]


class Analyzer:
    def __init__(self, img):
        self.img = img
        self.md = Cs(CS_ARCH_X86, CS_MODE_32)
        self.md.detail = True
        self.cache = {}
        self.entries = {}
        self.funcs = {}
        self.warnings = []
        self.tables = {}

    def insn(self, a):
        if a not in self.cache:
            o = a - self.img.base
            r = None
            if self.img.in_text(a):
                r = next(self.md.disasm(self.img.data[o:o + 16], a, 1), None)
            self.cache[a] = r
        return self.cache[a]

    def add_entry(self, a, why):
        if self.img.in_text(a) and a not in self.entries:
            self.entries[a] = why
            self.queue.append(a)

    def jump_table(self, i):
        op = i.operands[0]
        if op.type != X86_OP_MEM or not op.mem.index or op.mem.scale != 4:
            return None
        t = op.mem.disp & 0xffffffff
        if i.address in self.tables:
            return self.tables[i.address]
        near = lambda v: self.img.in_text(v) and abs(v - i.address) < 0x10000
        out = []
        # The base may lie one slot before the first entry (index never 0).
        for step, start in ((4, t if near(self.img.u32(t)) else t + 4), (-4, t - 4)):
            a = start
            for _ in range(1024):
                v = self.img.u32(a)
                if not near(v):
                    break
                out.append((a, v))
                a += step
        self.tables[i.address] = out
        return out

    def discover(self, roots):
        self.queue = []
        self.add_entry(self.img.entry, "entry")
        for r in roots:
            self.add_entry(r, "manual")
        # Pointers into code from initialized data: vtables, callbacks, exception tables.
        for name, va, size, ch in self.img.sections:
            if ch & 0x20000000 or name == ".rsrc":
                continue
            for a in range(va, va + size - 3, 4):
                v = self.img.u32(a)
                if self.img.in_text(v) and self.plausible(v):
                    self.add_entry(v, f"data {a:#x}")
        while self.queue:
            self.scan(self.queue.pop())
        for a in sorted(self.entries):
            self.funcs[a] = self.build(a)

    def plausible(self, a):
        """Reject data that merely looks like a code address."""
        if self.img.data[a - self.img.base] in (0xcc, 0):
            return False
        for _ in range(6):
            i = self.insn(a)
            if i is None or i.mnemonic in ("arpl", "in", "out", "insb", "insd", "outsb", "outsd", "hlt", "lcall", "ljmp",
                                          "salc", "aaa", "aas", "daa", "das", "aam", "aad", "bound", "les", "lds", "iretd", "into"):
                return False
            if i.mnemonic in ("ret", "jmp"):
                return True
            a += i.size
        return True

    def successors(self, i):
        """(jump targets inside code, falls through)."""
        m = i.mnemonic
        if m == "ret" or m == "repz ret" or m == "int3":
            return [], False
        if m == "jmp":
            op = i.operands[0]
            if op.type == X86_OP_IMM:
                return [op.imm & 0xffffffff], False
            t = self.jump_table(i)
            return sorted({v for _, v in t}) if t else [], False
        if m.startswith("j") or m.startswith("loop"):
            return [i.operands[0].imm & 0xffffffff], True
        return [], True

    def scan(self, entry):
        """Follow code from an entry; register call targets and code-address immediates."""
        seen, todo = set(), [entry]
        while todo:
            a = todo.pop()
            while a not in seen:
                seen.add(a)
                i = self.insn(a)
                if i is None:
                    break
                if i.mnemonic == "call" and i.operands[0].type == X86_OP_IMM:
                    self.add_entry(i.operands[0].imm & 0xffffffff, f"call {a:#x}")
                elif not i.mnemonic.startswith(("j", "loop")):
                    for op in i.operands:
                        if op.type == X86_OP_IMM and self.img.in_text(op.imm & 0xffffffff) and self.plausible(op.imm & 0xffffffff):
                            self.add_entry(op.imm & 0xffffffff, f"imm {a:#x}")
                tgt, fall = self.successors(i)
                todo += [t for t in tgt if self.img.in_text(t)]
                if not fall:
                    break
                a += i.size

    def build(self, entry):
        """Collect the instructions of a function. Other entries end it (tail calls)."""
        ins, leaders, todo = {}, {entry}, [entry]
        while todo:
            a = todo.pop()
            while a not in ins:
                if a in self.entries and a != entry:
                    break
                i = self.insn(a)
                ins[a] = i
                if i is None:
                    break
                tgt, fall = self.successors(i)
                for t in tgt:
                    if t not in self.entries or t == entry:
                        leaders.add(t)
                        todo.append(t)
                if tgt or not fall:
                    leaders.add(a + i.size)
                if not fall:
                    break
                a += i.size
        return ins, leaders & set(ins)


class Emitter:
    def __init__(self, an, entry, eh_setjmp):
        self.an, self.entry = an, entry
        self.ins, self.leaders = an.funcs[entry]
        self.eh = entry in eh_setjmp
        self.out = []
        self.unsupported = []
        self.order = sorted(self.ins)
        self.calls = False
        self.extra, self.at = set(), {}
        self.flow()

    # ---- flags -------------------------------------------------------------
    def flow(self):
        blocks, cur = [], None
        for a in self.order:
            i = self.ins[a]
            if cur is None or a in self.leaders or cur[-1] + self.ins[cur[-1]].size != a:
                cur = []
                blocks.append(cur)
            cur.append(a)
            if i is None:
                cur = None
                continue
            tgt, fall = self.an.successors(i)
            if tgt or not fall:
                cur = None
        self.blocks = {b[0]: b for b in blocks}
        self.fused, self.fuse_defs, eff = {}, set(), {}
        for b in blocks:
            last = None
            for a in b:
                i = self.ins[a]
                if i is None:
                    eff[a] = (0, 0, 0)
                    continue
                use, kill, may = flag_effect(i)
                cc = cc_of(i.mnemonic)
                if cc and last is not None:
                    d = self.ins[last]
                    if self.fusable(d, cc):
                        self.fused[a] = last
                        self.fuse_defs.add(last)
                        use = 0
                eff[a] = (use, kill, may)
                if kill or may:
                    last = a
        # Backward liveness.
        live_in = {b: 0 for b in self.blocks}
        self.live_after = {}
        changed = True
        while changed:
            changed = False
            for s in sorted(self.blocks, reverse=True):
                b = self.blocks[s]
                i = self.ins[b[-1]]
                live = 0
                if i is not None:
                    tgt, fall = self.an.successors(i)
                    for t in list(tgt) + ([b[-1] + i.size] if fall else []):
                        live |= live_in.get(t, 0)
                for a in reversed(b):
                    self.live_after[a] = live
                    use, kill, may = eff[a]
                    live = (live & ~kill) | use
                if live != live_in[s]:
                    live_in[s] = live
                    changed = True
        self.flags_in = live_in[self.entry]
        if self.flags_in:
            self.an.warnings.append(f"{self.entry:#x}: flags {live_in[self.entry]:#x} live at function entry")
        for a in self.order:
            i = self.ins[a]
            if i is not None and i.mnemonic == "call" and self.live_after[a]:
                self.an.warnings.append(f"{a:#x}: flags {self.live_after[a]:#x} live after call")

    @staticmethod
    def fusable(d, cc):
        m = d.mnemonic
        if m in CMPLIKE or m in LOGIC:
            return True
        if m in ("add", "inc", "dec"):
            return cc in ("e", "ne", "s", "ns") or (m == "add" and cc in ("b", "ae"))
        return False

    def cond(self, a, cc):
        if a not in self.fused:
            return CC_FLAGS[cc]
        d = self.ins[self.fused[a]]
        w = d.operands[0].size
        s = ST[w]
        if d.mnemonic in CMPLIKE:
            return {"b": "(fa<fb)", "ae": "(fa>=fb)", "e": "(fa==fb)", "ne": "(fa!=fb)", "be": "(fa<=fb)", "a": "(fa>fb)",
                    "l": f"(({s})fa<({s})fb)", "ge": f"(({s})fa>=({s})fb)", "le": f"(({s})fa<=({s})fb)", "g": f"(({s})fa>({s})fb)",
                    "s": f"(({s})fr<0)", "ns": f"(({s})fr>=0)", "p": "PARITY(fr)", "np": "!PARITY(fr)",
                    "o": f"((((fa^fb)&(fa^fr))>>{w*8-1})&1)", "no": f"!((((fa^fb)&(fa^fr))>>{w*8-1})&1)"}[cc]
        if d.mnemonic in LOGIC:
            return {"b": "0", "ae": "1", "e": "(fr==0)", "ne": "(fr!=0)", "be": "(fr==0)", "a": "(fr!=0)",
                    "l": f"(({s})fr<0)", "ge": f"(({s})fr>=0)", "le": f"(({s})fr<=0)", "g": f"(({s})fr>0)",
                    "s": f"(({s})fr<0)", "ns": f"(({s})fr>=0)", "p": "PARITY(fr)", "np": "!PARITY(fr)", "o": "0", "no": "1"}[cc]
        return {"e": "(fr==0)", "ne": "(fr!=0)", "s": f"(({s})fr<0)", "ns": f"(({s})fr>=0)", "b": "(fr<fa)", "ae": "(fr>=fa)"}[cc]

    def zsp(self, a, r, w, need):
        t = []
        if need & ZF: t.append(f"zf={r}==0;")
        if need & SF: t.append(f"sf=({r}>>{w*8-1})&1;")
        if need & PF: t.append(f"pf=PARITY({r});")
        return " ".join(t)

    # ---- operands ----------------------------------------------------------
    def ea(self, i, op):
        m = op.mem
        p = []
        if m.segment in (X86_REG_FS,):
            p.append("c->fs")
        elif m.segment == X86_REG_GS:
            raise Unsupported("gs")
        if m.base: p.append(self.rd_reg(i.reg_name(m.base)))
        if m.index: p.append(self.rd_reg(i.reg_name(m.index)) + (f"*{m.scale}u" if m.scale > 1 else ""))
        if m.disp or not p: p.append(f"{m.disp & 0xffffffff:#x}u")
        return "(u32)(" + "+".join(p) + ")"

    @staticmethod
    def rd_reg(n):
        if n not in REG:
            raise Unsupported("register " + n)
        r, w, sh = REG[n]
        if w == 4: return r
        return f"({UT[w]})({r}>>8)" if sh else f"({UT[w]}){r}"

    @staticmethod
    def wr_reg(n, v):
        if n not in REG:
            raise Unsupported("register " + n)
        r, w, sh = REG[n]
        if w == 4: return f"{r}={v};"
        if w == 2: return f"{r}=({r}&0xffff0000u)|(u16)({v});"
        if sh: return f"{r}=({r}&0xffff00ffu)|((u32)(u8)({v})<<8);"
        return f"{r}=({r}&0xffffff00u)|(u8)({v});"

    def rd(self, i, op, w=None):
        w = w or op.size
        if op.type == X86_OP_REG: return self.rd_reg(i.reg_name(op.reg))
        if op.type == X86_OP_IMM: return f"{op.imm & ((1 << (8 * w)) - 1):#x}u"
        return f"L{w*8}({self.ea(i, op)})"

    def wr(self, i, op, v):
        if op.type == X86_OP_REG: return self.wr_reg(i.reg_name(op.reg), v)
        return f"S{op.size*8}({self.ea(i, op)},{v});"

    # ---- control flow --------------------------------------------------------
    def goto(self, t):
        if t in self.ins and (t not in self.an.entries or t == self.entry):
            self.extra.add(t)
            return f"goto L_{t:08x};"
        if t in self.an.funcs:
            self.calls = True
            return f"{{SAVE(); f_{t:08x}(c); return;}}"
        return f"{{SAVE(); rt_trap(c,{t:#x}u,\"jump outside code\"); return;}}"

    def emit(self):
        o = self.out
        prev_end = None
        for a in self.order:
            i = self.ins[a]
            if prev_end is not None and prev_end != a:
                o.append("  " + self.goto(prev_end))
            if a in self.leaders:
                o.append(f"L_{a:08x}:;")
            self.at[len(o)] = a
            if a in self.an.hooks:
                self.an.hooked.add(a)
                o.append(f"  SAVE(); {self.an.hooks[a]}(c); LOAD();")
            if i is None:
                o.append(f"  SAVE(); rt_trap(c,{a:#x}u,\"undecodable\"); return;")
                prev_end = None
                continue
            try:
                body = self.one(i)
            except Unsupported as e:
                self.unsupported.append((a, f"{i.mnemonic} {i.op_str}", str(e)))
                body = f"SAVE(); rt_trap(c,{a:#x}u,\"unsupported {i.mnemonic}\"); return;"
            o.append(f"  {body} /* {a:x} {i.mnemonic} {i.op_str} */")
            prev_end = a + i.size if self.an.successors(i)[1] else None
        if prev_end is not None:
            o.append("  " + self.goto(prev_end))
        # Overlapping decodes can continue at an address that is not a jump target.
        missing = {t for t in self.extra if t not in self.leaders}
        if missing:
            o[:] = [f"L_{x:08x}:;\n{l}" if (x := self.at.get(k)) in missing else l for k, l in enumerate(o)]
        head = [f"void f_{self.entry:08x}(Cpu*c){{ENTER();"]
        if self.eh:
            head.append("  EHFRAME();")
        if self.order[0] != self.entry:
            head.append(f"  goto L_{self.entry:08x};")
        body = "\n".join(head + o) + "\n}\n"
        if self.eh:
            body = body.replace("return;", "{EHLEAVE(); return;}")
        return body

    # ---- one instruction -------------------------------------------------------
    def one(self, i):
        a, m, ops = i.address, i.mnemonic, i.operands
        need = self.live_after[a]
        fuse = a in self.fuse_defs
        rep = None
        if m.startswith(("rep ", "repe ", "repz ", "repne ", "repnz ")):
            rep, m = m.split()
            if m == "ret": rep = None
        lock = m.startswith("lock ")
        if lock: m = m[5:]
        nxt = a + i.size

        if m in ("nop", "wait", "fnop", "prefetchw", "prefetchnta", "prefetcht0", "sti", "emms"): return ";"
        if m == "int3": return f"SAVE(); rt_trap(c,{a:#x}u,\"int3\"); return;"
        if m == "mov":
            if ops[0].type == X86_OP_REG and i.reg_name(ops[0].reg) not in REG or \
               ops[1].type == X86_OP_REG and i.reg_name(ops[1].reg) not in REG:
                if ops[1].type == X86_OP_REG and i.reg_name(ops[1].reg) in ("cs", "ds", "es", "ss", "fs", "gs"):
                    return self.wr(i, ops[0], {"cs": "0x1bu", "fs": "0x3bu"}.get(i.reg_name(ops[1].reg), "0x23u"))
            return self.wr(i, ops[0], self.rd(i, ops[1], ops[0].size))
        if m == "movzx": return self.wr(i, ops[0], f"(u32){self.rd(i, ops[1])}")
        if m == "movsx": return self.wr(i, ops[0], f"(u32)(s32)({ST[ops[1].size]}){self.rd(i, ops[1])}")
        if m == "lea": return self.wr(i, ops[0], self.ea(i, ops[1]))
        if m == "push":
            if ops[0].type == X86_OP_REG and i.reg_name(ops[0].reg) not in REG: raise Unsupported("push seg")
            if ops[0].size == 2 and ops[0].type != X86_OP_IMM:
                return f"{{u32 t={self.rd(i, ops[0])}; esp-=2; S16(esp,t);}}"
            v = f"{ops[0].imm & 0xffffffff:#x}u" if ops[0].type == X86_OP_IMM else self.rd(i, ops[0])
            return f"{{u32 t={v}; esp-=4; S32(esp,t);}}"
        if m == "pop":
            w = ops[0].size
            if ops[0].type == X86_OP_REG and i.reg_name(ops[0].reg) not in REG: raise Unsupported("pop seg")
            return f"{{u32 t=L{w*8}(esp); esp+={w}; {self.wr(i, ops[0], 't')}}}"
        if m == "pushal": return "{u32 t=esp; S32(t-4,eax);S32(t-8,ecx);S32(t-12,edx);S32(t-16,ebx);S32(t-20,t);S32(t-24,ebp);S32(t-28,esi);S32(t-32,edi); esp=t-32;}"
        if m == "popal": return "{u32 t=esp; edi=L32(t);esi=L32(t+4);ebp=L32(t+8);ebx=L32(t+16);edx=L32(t+20);ecx=L32(t+24);eax=L32(t+28);esp=t+32;}"
        if m == "leave": return "esp=ebp; ebp=L32(esp); esp+=4;"
        if m == "xchg":
            if ops[0].type == X86_OP_MEM or ops[1].type == X86_OP_MEM:
                mo, ro = (ops[0], ops[1]) if ops[0].type == X86_OP_MEM else (ops[1], ops[0])
                if mo.size == 4:
                    return f"{{u32 t=XCHG32({self.ea(i, mo)},{self.rd(i, ro)}); {self.wr(i, ro, 't')}}}"
            return f"{{u32 t={self.rd(i, ops[0])},t2={self.rd(i, ops[1])}; {self.wr(i, ops[0], 't2')} {self.wr(i, ops[1], 't')}}}"
        if m == "bswap": return self.wr(i, ops[0], f"__builtin_bswap32({self.rd(i, ops[0])})")
        if m == "cdq": return "edx=(u32)((s32)eax>>31);"
        if m == "cwde": return "eax=(u32)(s32)(s16)eax;"
        if m == "cbw": return self.wr_reg("ax", "(u32)(s32)(s8)eax")
        if m == "cwd": return self.wr_reg("dx", "(u32)((s32)(s16)eax>>31)")
        if m == "cld": return "c->df=0;"
        if m == "std": return "c->df=1;"
        if m == "clc": return "cf=0;"
        if m == "stc": return "cf=1;"
        if m == "cmc": return "cf=!cf;"
        if m == "cpuid": return "rt_cpuid(&eax,&ebx,&ecx,&edx);"
        if m == "rdtsc": return "{u64 t=rt_rdtsc(); eax=(u32)t; edx=(u32)(t>>32);}"
        if m == "pushfd": return "esp-=4; S32(esp,0x202u|cf|(pf<<2)|(zf<<6)|(sf<<7)|(c->df<<10)|(of<<11)|c->eflags_id);"
        if m == "popfd": return "{u32 t=L32(esp); esp+=4; cf=t&1; pf=(t>>2)&1; zf=(t>>6)&1; sf=(t>>7)&1; of=(t>>11)&1; c->df=(t>>10)&1; c->eflags_id=t&0x200000u;}"
        if m == "sahf": return "{u32 t=(eax>>8); cf=t&1; pf=(t>>2)&1; zf=(t>>6)&1; sf=(t>>7)&1;}"
        if m == "lahf": return self.wr_reg("ah", "2u|cf|(pf<<2)|(zf<<6)|(sf<<7)")

        cc = cc_of(m)
        if cc:
            k = self.cond(a, cc)
            if m.startswith("set"): return self.wr(i, ops[0], k)
            if m.startswith("cmov"): return f"if({k}) {{{self.wr(i, ops[0], self.rd(i, ops[1]))}}}"
            return f"if({k}) {self.goto(ops[0].imm & 0xffffffff)}"
        if m in ("jecxz", "jcxz"):
            return f"if({'ecx' if m == 'jecxz' else '(u16)ecx'}==0) {self.goto(ops[0].imm & 0xffffffff)}"
        if m == "loop": return f"if(--ecx!=0) {self.goto(ops[0].imm & 0xffffffff)}"
        if m == "jmp":
            if ops[0].type == X86_OP_IMM: return self.goto(ops[0].imm & 0xffffffff)
            t = self.an.jump_table(i)
            if t:
                cases = "".join(f" case {v:#x}u: {self.goto(v)}" for v in sorted({v for _, v in t}))
                return f"{{u32 t={self.rd(i, ops[0])}; switch(t){{{cases} default: SAVE(); rt_trap(c,{a:#x}u,\"jump table\"); return;}}}}"
            return f"{{u32 t={self.rd(i, ops[0])}; SAVE(); rt_jump(c,t); return;}}"
        if m == "call":
            self.calls = True
            if ops[0].type == X86_OP_IMM:
                t = ops[0].imm & 0xffffffff
                if t in self.an.funcs:
                    return f"esp-=4; S32(esp,{nxt:#x}u); SAVE(); f_{t:08x}(c); LOAD(); CHECKRET({nxt:#x}u);"
                return f"SAVE(); rt_trap(c,{a:#x}u,\"call outside code\"); return;"
            return f"{{u32 t={self.rd(i, ops[0])}; esp-=4; S32(esp,{nxt:#x}u); SAVE(); rt_call(c,t); LOAD(); CHECKRET({nxt:#x}u);}}"
        if m == "ret":
            n = ops[0].imm if ops else 0
            return f"NOTERET(); esp+={4 + n}; SAVE(); return;"

        # ---- integer arithmetic
        if m in ("add", "sub", "cmp", "and", "or", "xor", "test", "adc", "sbb"):
            w = ops[0].size
            T = UT[w]
            x, y = self.rd(i, ops[0]), self.rd(i, ops[1], w)
            same = ops[0].type == ops[1].type == X86_OP_REG and ops[0].reg == ops[1].reg
            if m == "xor" and same and not need and not fuse: return self.wr(i, ops[0], "0")
            if lock:
                if w != 4: raise Unsupported("lock width")
                f = {"add": "ADD", "sub": "SUB", "and": "AND", "or": "OR", "xor": "XOR"}[m]
                pre = f"{{u32 b={y},a=LOCK_{f}({self.ea(i, ops[0])},b),"
            else:
                pre = f"{{{'u32'} a={x},b={y},"
            sym = {"add": "a+b", "sub": "a-b", "cmp": "a-b", "and": "a&b", "test": "a&b", "or": "a|b", "xor": "a^b",
                   "adc": "a+b+cf", "sbb": "a-b-cf"}[m]
            s = pre + f"r=({T})({sym}); (void)r;"
            if m in ("add", "sub", "cmp", "adc", "sbb") and need & CF:
                s += {"add": " cf=r<a;", "sub": " cf=a<b;", "cmp": " cf=a<b;",
                      "adc": f" cf=(((u64)a+b+cf)>>{w*8})&1;", "sbb": " cf=(u64)a<(u64)b+cf;"}[m]
            if need & OF:
                if m in ("add", "adc"): s += f" of=(((a^r)&(b^r))>>{w*8-1})&1;"
                elif m in ("sub", "cmp", "sbb"): s += f" of=(((a^b)&(a^r))>>{w*8-1})&1;"
                else: s += " of=0;"
            if m in LOGIC and need & CF: s += " cf=0;"
            s += " " + self.zsp(a, "r", w, need)
            if fuse: s += " fa=a; fb=b; fr=r;"
            if m not in ("cmp", "test") and not lock: s += " " + self.wr(i, ops[0], "r")
            return s + "}"
        if m in ("inc", "dec"):
            w = ops[0].size
            r = "a+1" if m == "inc" else "a-1"
            if lock:
                s = f"{{u32 a=LOCK_ADD({self.ea(i, ops[0])},{'1u' if m == 'inc' else '0xffffffffu'}),r={r};"
            else:
                s = f"{{u32 a={self.rd(i, ops[0])},r=({UT[w]})({r});"
            if need & OF: s += f" of=r=={(1 << (w*8-1)) if m == 'inc' else (1 << (w*8-1)) - 1:#x}u;"
            s += self.zsp(a, "r", w, need)
            if fuse: s += " fa=a; fb=1; fr=r;"
            if not lock: s += " " + self.wr(i, ops[0], "r")
            return s + "}"
        if m == "neg":
            w = ops[0].size
            s = f"{{u32 a={self.rd(i, ops[0])},r=({UT[w]})(0-a);"
            if need & CF: s += " cf=a!=0;"
            if need & OF: s += f" of=a=={1 << (w*8-1):#x}u;"
            return s + self.zsp(a, "r", w, need) + " " + self.wr(i, ops[0], "r") + "}"
        if m == "not": return self.wr(i, ops[0], f"~{self.rd(i, ops[0])}")
        if m in ("shl", "sal", "shr", "sar", "rol", "ror", "rcl", "rcr"):
            w = ops[0].size
            B = w * 8
            var = len(ops) > 1 and ops[1].type != X86_OP_IMM
            n = "ecx&31" if var else f"{(ops[1].imm & 31) if len(ops) > 1 else 1}"
            s = f"{{u32 a={self.rd(i, ops[0])},n={n},r; (void)n;"
            if m in ("shl", "sal"):
                s += f" r=({UT[w]})(a<<n);"
                f = (f" cf=({B}-n<32)?(a>>({B}-n))&1:0;" if need & (CF | OF) else "") + (f" of=((r>>{B-1})&1)^cf;" if need & OF else "")
            elif m == "shr":
                s += " r=a>>n;"
                f = (" cf=(a>>(n-1))&1;" if need & CF else "") + (f" of=(a>>{B-1})&1;" if need & OF else "")
            elif m == "sar":
                s += f" r=({UT[w]})((s32)({ST[w]})a>>n);"
                f = (f" cf=((s32)({ST[w]})a>>(n-1))&1;" if need & CF else "") + (" of=0;" if need & OF else "")
            elif m in ("rol", "ror"):
                k = f"(n&{B-1})"
                L, R = ("<<", ">>") if m == "rol" else (">>", "<<")
                s += f" r=({UT[w]})((a{L}{k})|(a{R}(({B}-{k})&{B-1})));"
                f = ((" cf=r&1;" if m == "rol" else f" cf=(r>>{B-1})&1;") if need & (CF | OF) else "")
                if need & OF: f += f" of=((r>>{B-1})&1)^cf;" if m == "rol" else f" of=((r>>{B-1})^(r>>{B-2}))&1;"
            else:
                s = f"{{u32 a={self.rd(i, ops[0])},n={n},r=a; for(u32 k=n%{B+1};k;k--){{u32 h="
                s += f"(r>>{B-1})&1; r=({UT[w]})((r<<1)|cf); cf=h;}}" if m == "rcl" else f"r&1; r=(r>>1)|(cf<<{B-1}); cf=h;}}"
                if need & OF: s += f" of=((r>>{B-1})&1)^cf;" if m == "rcl" else f" of=((r>>{B-1})^(r>>{B-2}))&1;"
                return s + " " + self.wr(i, ops[0], "r") + "}"
            if m not in ("rol", "ror"): f += " " + self.zsp(a, "r", w, need)
            if f.strip(): s += f" if(n){{{f}}}"
            return s + " " + self.wr(i, ops[0], "r") + "}"
        if m in ("shld", "shrd"):
            w = ops[0].size
            if w != 4: raise Unsupported("16-bit double shift")
            n = "ecx&31" if ops[2].type != X86_OP_IMM else f"{ops[2].imm & 31}"
            s = f"{{u32 a={self.rd(i, ops[0])},b={self.rd(i, ops[1])},n={n},r=a; if(n){{"
            if m == "shld": s += "r=(a<<n)|(b>>(32-n));" + (" cf=(a>>(32-n))&1;" if need & CF else "")
            else: s += "r=(a>>n)|(b<<(32-n));" + (" cf=(a>>(n-1))&1;" if need & CF else "")
            if need & OF: s += " of=((a^r)>>31)&1;"
            return s + self.zsp(a, "r", 4, need) + "} " + self.wr(i, ops[0], "r") + "}"
        if m in ("imul", "mul"):
            w = ops[0].size
            if len(ops) == 1:
                if w == 4:
                    s = f"{{u64 r=" + (f"(u64)((s64)(s32)eax*(s32){self.rd(i, ops[0])})" if m == "imul" else f"(u64)eax*{self.rd(i, ops[0])}") + "; eax=(u32)r; edx=(u32)(r>>32);"
                    if need & (CF | OF): s += " cf=of=" + ("(s64)r!=(s32)r;" if m == "imul" else "edx!=0;")
                elif w == 1:
                    s = f"{{u32 r=" + (f"(u16)((s32)(s8)eax*(s8){self.rd(i, ops[0])})" if m == "imul" else f"(u32)(u8)eax*{self.rd(i, ops[0])}") + "; " + self.wr_reg("ax", "r")
                    if need & (CF | OF): s += " cf=of=" + ("(s16)r!=(s8)r;" if m == "imul" else "(r>>8)!=0;")
                else:
                    s = f"{{u32 r=" + (f"(u32)((s32)(s16)eax*(s16){self.rd(i, ops[0])})" if m == "imul" else f"(u32)(u16)eax*{self.rd(i, ops[0])}") + "; " + self.wr_reg("ax", "r") + self.wr_reg("dx", "r>>16")
                    if need & (CF | OF): s += " cf=of=" + ("(s32)r!=(s16)r;" if m == "imul" else "(r>>16)!=0;")
                return s + "}"
            x, y = (ops[0], ops[1]) if len(ops) == 2 else (ops[1], ops[2])
            t = ST[w]
            s = f"{{s64 r=(s64)({t}){self.rd(i, x)}*({t}){self.rd(i, y, w)};"
            if need & (CF | OF): s += f" cf=of=r!=({t})r;"
            return s + " " + self.wr(i, ops[0], "(u32)r") + "}"
        if m in ("div", "idiv"):
            w = ops[0].size
            d = self.rd(i, ops[0])
            if w == 4:
                if m == "div":
                    return f"{{u64 n=((u64)edx<<32)|eax; u32 d={d}; if(!d||edx>=d){{SAVE(); rt_divide_error(c,{a:#x}u); return;}} eax=(u32)(n/d); edx=(u32)(n%d);}}"
                return (f"{{s64 n=(s64)(((u64)edx<<32)|eax); s32 d=(s32){d}; if(!d||(d==-1&&n==INT64_MIN)||n/d!=(s32)(n/d))"
                        f"{{SAVE(); rt_divide_error(c,{a:#x}u); return;}} eax=(u32)(n/d); edx=(u32)(n%d);}}")
            if w == 2:
                if m == "div": return f"{{u32 n=(edx<<16)|(u16)eax,d={d}; if(!d||n/d>0xffff){{SAVE(); rt_divide_error(c,{a:#x}u); return;}} {self.wr_reg('ax','n/d')} {self.wr_reg('dx','n%d')}}}"
                return f"{{s32 n=(s32)((edx<<16)|(u16)eax),d=(s16){d}; if(!d||n/d!=(s16)(n/d)){{SAVE(); rt_divide_error(c,{a:#x}u); return;}} {self.wr_reg('ax','n/d')} {self.wr_reg('dx','n%d')}}}"
            if m == "div": return f"{{u32 n=(u16)eax,d={d}; if(!d||n/d>0xff){{SAVE(); rt_divide_error(c,{a:#x}u); return;}} {self.wr_reg('ax','(n/d)|((n%d)<<8)')}}}"
            raise Unsupported("8-bit idiv")
        if m in ("bt", "bts", "btr"):
            if ops[0].type != X86_OP_REG and ops[1].type == X86_OP_REG:
                s = f"{{u32 n={self.rd(i, ops[1])},p={self.ea(i, ops[0])}+(u32)(((s32)n>>5)*4),a=L32(p); n&=31; cf=(a>>n)&1;"
                return s + {"bt": "", "bts": " S32(p,a|(1u<<n));", "btr": " S32(p,a&~(1u<<n));"}[m] + "}"
            s = f"{{u32 a={self.rd(i, ops[0])},n={self.rd(i, ops[1], 4)}&31; cf=(a>>n)&1;"
            return s + {"bt": "", "bts": self.wr(i, ops[0], "a|(1u<<n)"), "btr": self.wr(i, ops[0], "a&~(1u<<n)")}[m] + "}"
        if m in ("bsf", "bsr"):
            f = "__builtin_ctz(a)" if m == "bsf" else "(31-__builtin_clz(a))"
            return f"{{u32 a={self.rd(i, ops[1])}; zf=a==0; if(a){{{self.wr(i, ops[0], f)}}}}}"
        if m == "xadd":
            s = f"{{u32 b={self.rd(i, ops[1])},a=LOCK_ADD({self.ea(i, ops[0])},b),r=a+b; (void)r;"
            if need & (CF | OF): s += " cf=r<a; of=(((a^r)&(b^r))>>31)&1;"
            return s + self.zsp(a, "r", 4, need) + self.wr(i, ops[1], "a") + "}"
        if m == "cmpxchg":
            if ops[0].type != X86_OP_MEM or ops[0].size != 4: raise Unsupported("cmpxchg form")
            return f"{{u32 a=CAS32({self.ea(i, ops[0])},eax,{self.rd(i, ops[1])}); zf=a==eax; cf=eax<a; eax=a;}}"

        # ---- strings
        base = m.rstrip("bwd") if m[-1] in "bwd" else m
        if m[-1] in "bwd" and m[:-1] in ("movs", "stos", "lods", "cmps", "scas") and (m != "movsd" and m != "cmpsd" or is_string(i)):
            w = {"b": 1, "w": 2, "d": 4}[m[-1]]
            op = m[:-1]
            B = w * 8
            if op == "movs" and rep: return f"rt_rep_movs(c,edi,esi,ecx,{w}); {{u32 n=ecx*{w}; if(c->df){{esi-=n; edi-=n;}} else {{esi+=n; edi+=n;}} ecx=0;}}"
            if op == "stos" and rep: return f"rt_rep_stos(c,edi,eax,ecx,{w}); {{u32 n=ecx*{w}; if(c->df) edi-=n; else edi+=n; ecx=0;}}"
            st = f"u32 d=c->df?{(-w) & 0xffffffff:#x}u:{w}u;"
            if op == "movs": return f"{{{st} S{B}(edi,L{B}(esi)); esi+=d; edi+=d;}}"
            if op == "stos": return f"{{{st} S{B}(edi,eax); edi+=d;}}"
            if op == "lods": return f"{{{st} {self.wr_reg({1: 'al', 2: 'ax', 4: 'eax'}[w], f'L{B}(esi)')} esi+=d;}}"
            x = f"L{B}(esi)" if op == "cmps" else f"({UT[w]})eax"
            step = f"u32 a={x},b=L{B}(edi),r=({UT[w]})(a-b); {'esi+=d; ' if op == 'cmps' else ''}edi+=d; cf=a<b; zf=a==b; sf=(r>>{B-1})&1; of=(((a^b)&(a^r))>>{B-1})&1; pf=PARITY(r);"
            if not rep: return f"{{{st} {step}}}"
            brk = "!zf" if rep in ("rep", "repe", "repz") else "zf"
            return f"{{{st} while(ecx){{ecx--; {step} if({brk}) break;}}}}"
        if m == "xlatb": return self.wr_reg("al", "L8(ebx+(u8)eax)")
        if m[0] == "f": return self.x87(i, m, ops, need)
        return self.sse(i, m, ops, need)

    # ---- x87 -------------------------------------------------------------------
    def x87(self, i, m, ops, need):
        def st(op):
            n = i.reg_name(op.reg)
            return "ST(0)" if n == "st" else f"ST({n[3]})"
        mem = ops and ops[0].type == X86_OP_MEM
        def fl(op): return f"LF{op.size*8}({self.ea(i, op)})"
        def il(op): return f"(f80)({'s' + str(op.size*8)})L{op.size*8}({self.ea(i, op)})"
        if m == "fld": return f"{{f80 t={fl(ops[0]) if mem else st(ops[0])}; FPUSH(t);}}"
        if m == "fild": return f"{{f80 t={il(ops[0])}; FPUSH(t);}}"
        if m in ("fst", "fstp"):
            s = f"SF{ops[0].size*8}({self.ea(i, ops[0])},ST(0));" if mem else f"{st(ops[0])}=ST(0);"
            return s + (" FPOP();" if m == "fstp" else "")
        if m in ("fist", "fistp"): return f"S{ops[0].size*8}({self.ea(i, ops[0])},rt_fist{ops[0].size*8}(ST(0)));" + (" FPOP();" if m == "fistp" else "")
        if m == "fisttp": return f"S{ops[0].size*8}({self.ea(i, ops[0])},(s{ops[0].size*8})ST(0)); FPOP();"
        const = {"fld1": "1.0L", "fldz": "0.0L", "fldpi": "RT_PI", "fldl2e": "RT_L2E", "fldl2t": "RT_L2T", "fldlg2": "RT_LG2", "fldln2": "RT_LN2"}
        if m in const: return f"FPUSH({const[m]});"
        arith = {"fadd": "{0}+{1}", "fmul": "{0}*{1}", "fsub": "{0}-{1}", "fsubr": "{1}-{0}", "fdiv": "{0}/{1}", "fdivr": "{1}/{0}"}
        b = m
        if m[:2] == "fi" and "f" + m[2:] in arith:
            return f"ST(0)={arith['f' + m[2:]].format('ST(0)', il(ops[0]))};"
        pop = b.endswith("p") and b[:-1] in arith
        if pop: b = b[:-1]
        if b in arith:
            if mem: return f"ST(0)={arith[b].format('ST(0)', fl(ops[0]))};"
            op = i.bytes[-2] if len(i.bytes) >= 2 else 0
            n = i.bytes[-1] & 7
            k = (i.bytes[-1] >> 3) & 7
            # Decode from the opcode; assembler syntaxes disagree on the reversed forms.
            if op == 0xd8:
                return f"ST(0)={['ST(0)+X', 'ST(0)*X', '', '', 'ST(0)-X', 'X-ST(0)', 'ST(0)/X', 'X/ST(0)'][k].replace('X', f'ST({n})')};"
            if op not in (0xdc, 0xde): raise Unsupported("x87 form")
            s = f"ST({n})={['X+ST(0)', 'X*ST(0)', '', '', 'ST(0)-X', 'X-ST(0)', 'ST(0)/X', 'X/ST(0)'][k].replace('X', f'ST({n})')};"
            return s + (" FPOP();" if op == 0xde else "")
        if m == "fxch": return f"{{f80 t=ST(0); ST(0)={st(ops[-1]) if ops else 'ST(1)'}; {st(ops[-1]) if ops else 'ST(1)'}=t;}}"
        if m == "fchs": return "ST(0)=-ST(0);"
        if m == "fabs": return "ST(0)=__builtin_fabsl(ST(0));"
        if m in ("fsqrt", "frndint", "fsin", "fcos"): return f"ST(0)=rt_{m}(ST(0));"
        if m == "fptan": return "ST(0)=rt_fptan(ST(0)); FPUSH(1.0L);"
        if m == "fsincos": return "{f80 t=ST(0); ST(0)=rt_fsin(t); FPUSH(rt_fcos(t));}"
        if m in ("fpatan", "fyl2x"): return f"ST(1)=rt_{m}(ST(0),ST(1)); FPOP();"
        if m in ("fprem", "fprem1"): return f"ST(0)=rt_{m}(ST(0),ST(1),&c->sw);"
        if m == "f2xm1": return "ST(0)=rt_f2xm1(ST(0));"
        if m == "fscale": return "ST(0)=rt_fscale(ST(0),ST(1));"
        if m == "fxtract": return "{f80 t=ST(0); ST(0)=rt_fxtract_exp(t); FPUSH(rt_fxtract_sig(t));}"
        if m == "fxam": return "c->sw=(c->sw&~0x4700u)|rt_fxam(ST(0));"
        if m == "ftst": return "FCMP(ST(0),0.0L);"
        if m in ("fcom", "fcomp", "fucom", "fucomp"):
            y = fl(ops[0]) if mem else (st(ops[-1]) if ops else "ST(1)")
            return f"FCMP(ST(0),{y});" + (" FPOP();" if m.endswith("p") else "")
        if m in ("fcompp", "fucompp"): return "FCMP(ST(0),ST(1)); FPOP(); FPOP();"
        if m in ("ficom", "ficomp"): return f"FCMP(ST(0),{il(ops[0])});" + (" FPOP();" if m.endswith("p") else "")
        if m in ("fcomi", "fucomi", "fcomip", "fucomip", "fcompi", "fucompi"):
            return f"{{f80 x=ST(0),y={st(ops[-1])}; int u=x!=x||y!=y; zf=u||x==y; pf=u; cf=u||x<y; of=0; sf=0;}}" + (" FPOP();" if m.endswith(("p", "pi")) else "")
        if m == "fnstsw": return self.wr(i, ops[0], "FSW()") if ops[0].type == X86_OP_MEM else self.wr_reg("ax", "FSW()")
        if m == "fnstcw": return f"S16({self.ea(i, ops[0])},c->cw);"
        if m == "fldcw": return f"rt_fldcw(c,L16({self.ea(i, ops[0])}));"
        if m == "fnclex": return "c->sw&=0x7f00u;"
        if m == "fninit": return "c->top=0; c->sw=0; rt_fldcw(c,0x37f);"
        if m == "ffree": return ";"
        if m == "fincstp": return "c->top=(c->top+1)&7;"
        if m == "fdecstp": return "c->top=(c->top-1)&7;"
        raise Unsupported("x87")

    # ---- SSE subset --------------------------------------------------------------
    def sse(self, i, m, ops, need):
        def x(op): return f"c->xmm[{i.reg_name(op.reg)[3:]}]"
        isx = [o.type == X86_OP_REG and i.reg_name(o.reg).startswith("xmm") for o in ops]
        if not any(isx):
            if m == "ldmxcsr": return f"c->mxcsr=L32({self.ea(i, ops[0])});"
            if m == "cvttsd2si": return self.wr(i, ops[0], f"rt_cvttsd2si(LFD({self.ea(i, ops[1])}))")
            if m == "cvttss2si": return self.wr(i, ops[0], f"rt_cvttsd2si(LFS({self.ea(i, ops[1])}))")
            if m == "stmxcsr": return f"S32({self.ea(i, ops[0])},c->mxcsr);"
            raise Unsupported("instruction")
        s1 = len(ops) > 1 and ops[1].type == X86_OP_MEM
        if m == "movss":
            if isx[0] and isx[1]: return f"{x(ops[0])}.u[0]={x(ops[1])}.u[0];"
            if isx[0]: return f"{{u32 t=L32({self.ea(i, ops[1])}); {x(ops[0])}=(Xmm){{.u={{t,0,0,0}}}};}}"
            return f"S32({self.ea(i, ops[0])},{x(ops[1])}.u[0]);"
        if m in ("movsd", "movlpd", "movq"):
            if isx[0] and isx[1]:
                return f"{x(ops[0])}.q[0]={x(ops[1])}.q[0];" + (f" {x(ops[0])}.q[1]=0;" if m == "movq" else "")
            if isx[0]:
                return f"{x(ops[0])}.q[0]=L64({self.ea(i, ops[1])});" + ("" if m == "movlpd" else f" {x(ops[0])}.q[1]=0;")
            return f"S64({self.ea(i, ops[0])},{x(ops[1])}.q[0]);"
        if m == "movd":
            if isx[0]: return f"{{u32 t={self.rd(i, ops[1])}; {x(ops[0])}=(Xmm){{.u={{t,0,0,0}}}};}}"
            return self.wr(i, ops[0], f"{x(ops[1])}.u[0]")
        if m in ("movdqa", "movdqu", "movaps", "movups", "movapd", "movupd"):
            if isx[0] and isx[1]: return f"{x(ops[0])}={x(ops[1])};"
            if isx[0]: return f"{x(ops[0])}=LX({self.ea(i, ops[1])});"
            return f"SX({self.ea(i, ops[0])},{x(ops[1])});"
        if m in ("pxor", "xorps", "xorpd"):
            y = f"LX({self.ea(i, ops[1])})" if s1 else x(ops[1])
            return f"{{Xmm t={y}; {x(ops[0])}.q[0]^=t.q[0]; {x(ops[0])}.q[1]^=t.q[1];}}"
        if m == "cvtsi2ss": return f"{x(ops[0])}.f[0]=(float)(s32){self.rd(i, ops[1])};"
        if m == "cvtsi2sd": return f"{x(ops[0])}.d[0]=(double)(s32){self.rd(i, ops[1])};"
        ss = lambda op: f"LFS({self.ea(i, op)})" if op.type == X86_OP_MEM else x(op) + ".f[0]"
        sd = lambda op: f"LFD({self.ea(i, op)})" if op.type == X86_OP_MEM else x(op) + ".d[0]"
        ar = {"add": "+", "sub": "-", "mul": "*", "div": "/"}
        if m[:3] in ar and m[3:] == "ss": return f"{x(ops[0])}.f[0]{ar[m[:3]]}={ss(ops[1])};"
        if m[:3] in ar and m[3:] == "sd": return f"{x(ops[0])}.d[0]{ar[m[:3]]}={sd(ops[1])};"
        if m == "cvttss2si": return self.wr(i, ops[0], f"rt_cvttsd2si({ss(ops[1])})")
        if m == "cvttsd2si": return self.wr(i, ops[0], f"rt_cvttsd2si({sd(ops[1])})")
        if m == "cvtss2sd": return f"{x(ops[0])}.d[0]={ss(ops[1])};"
        if m == "cvtsd2ss": return f"{x(ops[0])}.f[0]=(float){sd(ops[1])};"
        if m in ("comiss", "ucomiss", "comisd", "ucomisd"):
            g = ss if m.endswith("ss") else sd
            return f"{{double x={g(ops[0])},y={g(ops[1])}; int u=x!=x||y!=y; zf=u||x==y; pf=u; cf=u||x<y; of=0; sf=0;}}"
        raise Unsupported("sse")


def eh_functions(an):
    """Functions that can be re-entered by a C++ catch or longjmp: they need a host landing frame.

    MSVC registers `push offset stub`; stub: `mov eax, FuncInfo; jmp __CxxFrameHandler`.
    """
    img, res, conts = an.img, set(), set()
    for f, (ins, _) in an.funcs.items():
        for a, i in ins.items():
            if i is None:
                continue
            for op in i.operands:
                if op.type != X86_OP_IMM or i.mnemonic not in ("push", "mov"):
                    continue
                s = op.imm & 0xffffffff
                if s not in an.funcs:
                    continue
                for off in range(0, 40):
                    # The stub may first verify the stack cookie.
                    if img.data[s + off - img.base] == 0xb8 and img.data[s + off + 5 - img.base] == 0xe9:
                        info = img.u32(s + off + 1 - 0)
                        magic = img.u32(info) if info else None
                        if magic is not None and magic & 0x1fffffff in (0x19930520, 0x19930521, 0x19930522) and img.u32(info + 12):
                            res.add(f)
                            nt, tb = img.u32(info + 12), img.u32(info + 16)
                            for k in range(nt):
                                nc, ha = img.u32(tb + 20 * k + 12), img.u32(tb + 20 * k + 16)
                                for j in range(nc):
                                    h = img.u32(ha + 16 * j + 12)
                                    for ci in an.funcs.get(h, ({}, 0))[0].values():
                                        if ci is not None and ci.mnemonic == "mov" and ci.op_str.startswith("eax, 0x") and img.in_text(ci.operands[1].imm):
                                            conts.add(ci.operands[1].imm)
                        break
    return res, conts


def seh_functions(an):
    """Owners of __try/__except (via __SEH_prolog4: push size; push scope table) and their __except blocks."""
    img, res, blocks = an.img, set(), set()
    for f in an.funcs:
        i = an.insn(f)
        j = i and an.insn(f + i.size)
        k = j and an.insn(f + i.size + j.size)
        if not k or [x.mnemonic for x in (i, j, k)] != ["push", "push", "call"] or i.operands[0].type != X86_OP_IMM or j.operands[0].type != X86_OP_IMM:
            continue
        t = j.operands[0].imm & 0xffffffff
        if img.u32(t) is None or img.in_text(t):
            continue
        n, a = 0, t + 16  # skip the four cookie fields
        while n < 32:
            level, flt, hnd = img.u32(a), img.u32(a + 4), img.u32(a + 8)
            if level is None or (level != 0xfffffffe and level >= n) or not img.in_text(hnd) or (flt and not img.in_text(flt)):
                break
            if flt:
                res.add(f)
                blocks.add(hnd)
            n, a = n + 1, a + 12
    return res, blocks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe"); ap.add_argument("out"); ap.add_argument("--config")
    ap.add_argument("--per-file", type=int, default=120)
    a = ap.parse_args()
    cfg = json.load(open(a.config)) if a.config else {}
    img = Image(a.exe)
    an = Analyzer(img)
    num = lambda s: int(s, 16)
    an.hooks, an.hooked = {num(k): v for k, v in cfg.get("hooks", {}).items()}, set()
    an.discover([num(x) for x in cfg.get("entries", [])])
    # Text such as "IC" in UTF-16 reads as the code address 0x430049. No real function takes flags from
    # its caller, so an entry that does is such a misreading; keeping it would lose flags at the split.
    while True:
        false = [f for f in an.funcs if an.entries[f].startswith(("data", "imm")) and Emitter(an, f, set()).flags_in]
        if not false: break
        for f in false: del an.entries[f]
        an.funcs = {f: an.build(f) for f in sorted(an.entries)}
    an.warnings, an.hooked = [], set()
    landing, conts = eh_functions(an)
    seh, seh_blocks = seh_functions(an)
    landing |= seh | {num(x) for x in cfg.get("landing", [])}
    os.makedirs(a.out, exist_ok=True)
    for f in os.listdir(a.out):
        if f.endswith((".c", ".h", ".json")): os.remove(os.path.join(a.out, f))
    names, bad = sorted(an.funcs), []
    chunk, nfile, n = [], 0, 0
    def flush():
        nonlocal chunk, nfile
        if chunk:
            open(f"{a.out}/code_{nfile:03}.c", "w").write('#include "recomp.h"\n#include "funcs.h"\n' + "\n".join(chunk))
            nfile += 1
            chunk = []
    for f in names:
        e = Emitter(an, f, landing)
        chunk.append(e.emit())
        bad += [(f, *u) for u in e.unsupported]
        n += len(e.order)
        if len(chunk) >= a.per_file: flush()
    flush()
    open(f"{a.out}/funcs.h", "w").write("\n".join(f"void f_{f:08x}(Cpu*c);" for f in names) + "\n" + "".join(f"void {h}(Cpu*c);\n" for h in an.hooks.values()))
    if an.hooked != set(an.hooks): sys.exit(f"hooks at addresses that are not code: {[hex(x) for x in set(an.hooks) - an.hooked]}")
    t = ['#include "recomp.h"', '#include "funcs.h"', f"const u32 rt_text_lo={img.text[0]:#x}u,rt_text_hi={img.text[1]:#x}u,rt_entry={img.entry:#x}u,rt_image_base={img.base:#x}u,rt_image_size={img.size:#x}u;",
         "const RtFunc rt_funcs[]={"] + [f"{{{f:#x}u,f_{f:08x}}}," for f in names] + ["};", f"const u32 rt_nfuncs={len(names)};",
         "const RtImport rt_imports[]={"] + [f'{{{x:#x}u,"{d}","{s}"}},' for x, d, s in img.imports] + ["};", f"const u32 rt_nimports={len(img.imports)};",
         "const u32 rt_continuations[]={" + ",".join(f"{x:#x}u" for x in sorted(conts)) + ",0};", f"const u32 rt_ncontinuations={len(conts)};",
         "const u32 rt_seh_blocks[]={" + ",".join(f"{x:#x}u" for x in sorted(seh_blocks)) + ",0};", f"const u32 rt_nseh_blocks={len(seh_blocks)};",
         "const RtSection rt_sections[]={"] + [f"{{{img.base + s.VirtualAddress:#x}u,{s.PointerToRawData:#x}u,{min(s.SizeOfRawData, s.Misc_VirtualSize):#x}u}}," for s in img.pe.sections] + ["};", f"const u32 rt_nsections={len(img.pe.sections)};"]
    import hashlib
    h = hashlib.sha256(open(a.exe, "rb").read()).hexdigest()
    t.append(f'const char rt_exe_sha256[]="{h}";')
    open(f"{a.out}/tables.c", "w").write("\n".join(t) + "\n")
    rep = {"sha256": h, "functions": len(names), "instructions": n, "files": nfile, "landing": [hex(x) for x in sorted(landing)],
           "continuations": [hex(x) for x in sorted(conts)], "seh_blocks": [hex(x) for x in sorted(seh_blocks)], "jump_tables": {hex(k): len(v) for k, v in an.tables.items() if v},
           "unsupported": [(hex(f), hex(x), s, why) for f, x, s, why in bad], "warnings": sorted(set(an.warnings)),
           "entries": {hex(k): v for k, v in sorted(an.entries.items())}}
    json.dump(rep, open(f"{a.out}/report.json", "w"), indent=1)
    print(f"{len(names)} functions, {n} instructions, {nfile} files, {len(landing)} landing functions, "
          f"{len(conts)} continuations, {len(bad)} unsupported, {len(set(an.warnings))} warnings")


if __name__ == "__main__":
    main()
