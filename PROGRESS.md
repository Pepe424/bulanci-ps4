# Progress

State on 2026-12-26.

## Verified

- Translation: 5342 functions, 172,137 instructions. Differential tests: 6029 runs of 1507
  functions and 48,685 runs of 5833 instructions, 0 differences.
- Compatibility tests: 67 checks pass.
- Linux: all six levels with four random controllers, and training, 205 s each, no crash. Menus,
  pause, leaving a match, quitting, restarting with saved settings.
- Fan maps, on Linux (636 are packaged, see `scripts/skip-maps.txt`): a two-player match starts and runs for about 12 s on 759 of 760. 756 passed
  before the sound limit was raised, the other 3 after it. All 760 load in the level list together.
  The last one, 25c09f3d, is a damaged file and is left out.
- PS4 (base model, 1920x1080), from the console log of the package before the fan maps: 13 minutes of use
  without a crash, mostly at 59 to 60 fps, scaling 6.4 ms per frame. The sound port opens and two
  controllers were seen before, three now.
- PS4, package with 759 fan maps: installed and ran 8 minutes at 1920x1080, mostly 57 to 60 fps,
  three controllers, no error in the log. That session's log ends without an exit line, so it was
  closed from the PS4 menu or stopped without a message. The game started again afterwards.

## Untested

- On PS4: whether fan maps play; the log does not name the map.
- On PS4: how it looks and sounds, four controllers, quitting, 4K drawing on a Pro.
- 3835 functions could not be tested alone (they call Windows or need live objects).
- History screen. Fan maps beyond the first seconds of a match, or with more than two players.

## Known limitations

- No network play.
- The original writes player names as UTF-16 but reads them back as ANSI (0x409dc4, 0x40a575), so
  it rejects its saved settings and starts with defaults. The port keeps this behaviour.
- With four local players, colours and names last until exit.

## Fixed late, worth remembering

- Start after a clean quit crashed: a false function entry lost flags. Regression in `scripts/test`.
- Cancel in the level menu froze the game: a rethrow linked the exception frame to itself, because
  `call_handler` did not register a frame of its own like Windows does. Regression in `scripts/test`.
- Fan maps: empty sounds, and more than 511 sounds at once (now 8191).
- Clang miscompiled byte loads. Found by the instruction test.

## Next

1. On PS4: quit through the menu, start again, and try four controllers.
2. If saved settings are wanted, hook 0x40a575 and 0x42e2f0 to read names as UTF-16.
3. Updates from inside the game, with maps outside the package: [docs/UPDATER-PLAN.md](docs/UPDATER-PLAN.md).
