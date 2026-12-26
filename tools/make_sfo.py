"""Write a PS4 param.sfo. usage: make_sfo.py OUT TITLE=.. TITLE_ID=.. CONTENT_ID=.."""
import struct, sys
arg = dict(x.split("=", 1) for x in sys.argv[2:])
vals = {"APP_TYPE": 1, "APP_VER": "01.00", "ATTRIBUTE": 0, "CATEGORY": "gd", "DOWNLOAD_DATA_SIZE": 1024, "FORMAT": "obs", "PARENTAL_LEVEL": 1,
        "SYSTEM_VER": 0, "VERSION": "01.00", **arg}
room = {"TITLE": 128, "CONTENT_ID": 48, "TITLE_ID": 12, "APP_VER": 8, "VERSION": 8}
index = keys = data = b""
for k in sorted(vals):
    v = vals[k]
    raw = struct.pack("<I", v) if isinstance(v, int) else v.encode() + b"\0"
    size = max(len(raw), room.get(k, 0)) + 3 & ~3
    index += struct.pack("<HHIII", len(keys), 0x404 if isinstance(v, int) else 0x204, len(raw), size, len(data))
    keys += k.encode() + b"\0"
    data += raw.ljust(size, b"\0")
keys = keys.ljust(len(keys) + 3 & ~3, b"\0")
at = 20 + len(index)
open(sys.argv[1], "wb").write(struct.pack("<5I", 0x46535000, 0x101, at, at + len(keys), len(vals)) + index + keys + data)
