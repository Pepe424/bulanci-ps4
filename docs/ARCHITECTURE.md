# Architecture

    original/bulanci.exe -> tools/recompiler -> generated/*.c -+
    runtime/        guest memory, threads, exceptions ---------+-> bulanci
    compatibility/  Windows, DirectDraw, DirectSound, ... -----+
    platform/       linux (headless) or ps4 -------------------+

## Why an own recompiler

| Tool | Verdict |
|---|---|
| McSema | archived, needs IDA, weak 32-bit Windows support |
| Remill | lifts single instructions; discovery, SEH and imports would still be ours, with LLVM on top |
| rev.ng | aimed at Linux binaries and analysis |
| N64Recomp, XenonRecomp | the right design (one C function per original function), but for MIPS and PowerPC |

`tools/recompiler/recomp.py` applies the N64Recomp design to x86, with Capstone as the decoder.

## Recompiler

- Functions are found from the entry point, call targets, code addresses in instructions and code
  addresses in data (vtables, exception tables). Data that merely looks like an address is
  filtered: a real function never takes flags from its caller, so an entry that does is dropped.
  This is not cosmetic. UTF-16 "IC" reads as 0x430049, between a `test` and its `je`.
- Registers live in C locals and are written back around calls. Flags are computed only where a
  later instruction reads them.
- x87 uses `long double` with the real control word, so rounding matches the original.
- Indirect calls go through a table from original address to C function.
- C++ exceptions and SEH run the original handlers, each inside a dispatcher frame like on Windows. Functions that can catch hold a `setjmp` frame.
- `tools/recompiler/bulanci.json` lists hooks: C functions called before given instructions.
- Clang 18 miscompiles `mov al, [eax]` at `-O2` (it clears the upper bits). Both builds turn off
  the pass: `-mllvm -fixup-byte-word-insts=0`.

## Memory

The 32-bit address space is one 256 MB mapping.

| Address | Content |
|---|---|
| 0x00400000 | the exe image; data at 0x4ae000 |
| 0x00600000 | numbers standing for native functions, never mapped |
| 0x01000000 | heap and guest stacks |

## Compatibility layer

Implements only what the game imports; anything else stops with a message. The registry is
`settings.txt`. DirectDraw keeps surfaces in guest memory and shows one picture per message loop
pass. DirectPlay is a local session only: no network play.

## Four local players

The game supports four players but its menu lets only three share a computer. `compatibility/game`
adds the fourth entry, with the game's own fourth key set, colours and names. Controllers press the
keys of the player they belong to.

Structures (offsets in bytes): application `[0x4b3b88]`; game = application + 0x284; settings =
game + 0x31; first local player +0x36, local count +0x37; key sets: pointer at +0xaa to pointers to
6 scan codes (left, right, up, down, fire, change weapon); players from +0xdc, stride 0x23: colour,
key set, name. Defaults: key sets 0x4ae5ec, then triangular tables for 1 to 3 local players:
colours 0x4ae604, key sets 0x4ae60c, names 0x4ae614.

## PS4

CPU-drawn sceVideoOut buffers: 3840x2160 on a Pro with a 4K screen, otherwise 1920x1080, which the
console scales. The 4:3 picture keeps its shape with black bars. Drawing has its own thread. Sound
is 48 kHz sceAudioOut. Built with OpenOrbis v0.5.4, pinned by checksum in `scripts/ps4-toolchain`.

## Tests

- `tests/vectors.py` runs original code in Unicorn with random state, records the result, and
  `tests/diff.c` replays it through the translation: whole functions and single instructions.
  Unicorn is used only here.
- `tests/compat.c`: Windows functions, controllers, scaler.
- `scripts/test` also quits the game through its menu and starts it again with the saved settings.
