"""Print headers, sections, imports, relocations, TLS and resources of a PE file."""
import sys, collections, pefile
pe = pefile.PE(sys.argv[1])
o = pe.OPTIONAL_HEADER
print(f"machine {pe.FILE_HEADER.Machine:#x} linker {o.MajorLinkerVersion}.{o.MinorLinkerVersion} time {pe.FILE_HEADER.TimeDateStamp}"
      f" base {o.ImageBase:#x} entry {o.AddressOfEntryPoint:#x} size {o.SizeOfImage:#x} subsystem {o.Subsystem}"
      f" stack {o.SizeOfStackReserve:#x} heap {o.SizeOfHeapReserve:#x} characteristics {pe.FILE_HEADER.Characteristics:#x}")
for s in pe.sections:
    print(f"section {s.Name.rstrip(bytes(1)).decode():8} va {s.VirtualAddress:#x} vsize {s.Misc_VirtualSize:#x} raw {s.SizeOfRawData:#x} flags {s.Characteristics:#x} entropy {s.get_entropy():.2f}")
print("dirs", [(d.name[22:], hex(d.VirtualAddress), hex(d.Size)) for d in o.DATA_DIRECTORY if d.Size])
for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
    print(f"import {d.dll.decode()} ({len(d.imports)}):", ", ".join(i.name.decode() if i.name else f"#{i.ordinal}" for i in d.imports))
for t in getattr(getattr(pe, "DIRECTORY_ENTRY_RESOURCE", None), "entries", []):
    print("resource type", t.name or t.id, "count", len(t.directory.entries), [str(e.name or e.id) for e in t.directory.entries][:30])
print("overlay", pe.get_overlay_data_start_offset(), "file", len(pe.__data__))
