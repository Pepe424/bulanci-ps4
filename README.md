# Bulánci for PS4

A native port of Bulánci (SleepTeam, version 1.80) made by static recompilation: the original
Windows x86 program is translated to C ahead of time and compiled for x86-64. No Windows, Wine or
CPU emulator runs on the console. For consoles that run homebrew (GoldHEN).

The game itself is not in this repository. `scripts/get-game` fetches the official free download of
version 1.80 (22,445,318 bytes, SHA-256
`2992cca12ec9ff452894045729ebf776a335e1dfcd9281260be6d8d9f6648e39`) into `original/`. Packages
contain it, and releases contain packages: keep this repository private.

## Build

Needs Docker. `scripts/dev` runs a command inside the image.

    scripts/get-game                 # the original game, into original/
    docker build -t bulanci-recomp:dev .
    scripts/dev scripts/analyze      # binary analysis, into analysis/
    scripts/dev scripts/recompile    # x86 to C, into generated/
    scripts/dev scripts/test         # all automated tests, about 3 minutes; also builds for Linux
    scripts/dev scripts/soak         # seven whole matches with random controllers, 4 minutes
    scripts/dev scripts/pkg          # build/UP0000-BULA00001_00-BULANCIPS4PORT01.pkg

### Fan maps

Optional. `python3 -I tools/get_maps.py original/maps` downloads 760 maps (2.3 GB) from
[Herní archiv](https://herniarchiv.cz/projects/bulanci/maps/) and checks their SHA-256. `scripts/pkg`
then includes all of them except those listed in `scripts/skip-maps.txt` (2.5 GB package).
`scripts/dev scripts/check-maps [JOBS] [ID...]` starts a match on every map, about 35 minutes with
10 jobs. Do not edit the script while it runs.

The Linux build is headless: it plays a script and writes screenshots and sound to files, see
`platform/linux/headless.c`. `scripts/dev scripts/check-run SCRIPT SECONDS` runs one script.

## Releases

GitHub Actions tests every push to `main` and every pull request. A push to `main` also builds the
packages and publishes them as a release, with the version MAJOR.FEAT.FIX taken from the commit
messages:

| Commit message | Version |
|---|---|
| `feat!: ...`, or a line `BREAKING CHANGE: ...` | 1.2.3 to 2.0.0 |
| `feat: ...` | 1.2.3 to 1.3.0 |
| `fix: ...` | 1.2.3 to 1.2.4 |
| anything else, such as `docs: ...` | no release |

The PS4 shows only MAJOR.FEAT, as `01.02`. The full version is in `log.txt`.

## Controls

Every player needs a controller and a logged-in PS4 user (guests work). Player 1 to 4 follow the
order of login.

| | In a match | In menus |
|---|---|---|
| D-pad, left stick | walk | move the cursor |
| Cross | fire | click |
| R1, R2 | fire | level list: page down |
| Square, Triangle | change weapon | |
| L1, L2 | change weapon | level list: page up |
| Options | pause | back (also Circle) |

Settings and the log (`log.txt`) are in `/download0/bulanci`. Extra levels (`*.eap`) can be placed
there too, but this is untested.

How it works: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). What is proven: [PROGRESS.md](PROGRESS.md).
