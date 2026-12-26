"""Disassemble a range: dis.py START [LENGTH]. Also --xref ADDR to find references."""
import sys, struct, pefile, capstone
pe = pefile.PE('original/bulanci.exe'); b = 0x400000; img = pe.get_memory_mapped_image()
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); md.skipdata = True
if sys.argv[1] == '--xref':
    v = int(sys.argv[2], 16)
    for i in md.disasm(img[0x1000:0x7f000], b + 0x1000):
        if f"{v:#x}" in i.op_str: print(f"{i.address:08x} {i.mnemonic} {i.op_str}")
    p = struct.pack('<I', v); o = img.find(p)
    while o >= 0: print(f"dword at {b+o:#x}"); o = img.find(p, o + 1)
else:
    a = int(sys.argv[1], 16); n = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x80
    for i in md.disasm(img[a-b:a-b+n], a): print(f"{i.address:08x} {i.mnemonic} {i.op_str}")
