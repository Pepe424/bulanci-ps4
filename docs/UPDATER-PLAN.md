# Plan: updates from inside the game

State: planned, nothing built. Written 2026-12-26.

## Goal

The game tells the player about a new release and downloads it. The player installs it from
GoldHEN's Package Installer, as Apollo Save Tool does. Maps are installed once and stay through
updates, so an update is about 27 MB instead of 2.14 GB.

Not in this plan: installing without the player. Replacing a game while it runs is the riskiest
part, and remote installs have failed on the test console. See "Later".

## Step 0: test on the PS4 first

The rest depends on these answers. Build one small test version that writes them to `log.txt`.

- [ ] Can the game read and write `/data`? Today it uses only `/app0` and `/download0`. If not, it
      must leave its sandbox through GoldHEN first, as Apollo does with its own jailbreak code.
- [ ] Does an HTTPS request to `api.github.com` work, with the certificate checked? Try the
      system's `libSceHttp` and `libSceSsl` before adding a library such as curl.
- [ ] Does Package Installer replace an installed Bulánci with a newer one, and keep `/download0`?

## Step 1: maps outside the package

- [ ] The game lists `*.eap` from `/app0` and from `/data/bulanci/maps`.
- [ ] `scripts/install-maps PS4_IP` copies the maps there by FTP, skips files that are already
      complete, and checks sizes. Names come from `tools/link_maps.py`, so the list stays sorted.
- [ ] With no 2 GiB limit, the maps left out only for being large could return. Near-copies and poor
      maps stay out (owner's decision, 2026-12-26).
- [ ] The release has one package, without fan maps. The release `maps-1` stays as the source.
- [ ] Tests: maps from both folders appear, a missing `/data/bulanci/maps` is not an error.

## Step 2: check for a new version

- [ ] A background thread asks GitHub for the latest release once per start, after the menu shows.
      No network, a timeout or a bad answer: one line in the log, the game goes on.
- [ ] Compare all three numbers of MAJOR.FEAT.FIX as numbers: 1.10.0 is newer than 1.9.9.
- [ ] No key: the repository is public since 2026-12-26. If it becomes private again, the check gets
      "not found" and the game must simply go on.
- [ ] Tests on Linux with a local fake server: newer, same, older, broken answer, no network.

## Step 3: ask and download

- [ ] In the menu, never in a match: "Version X is available. Download it?" with yes and no.
- [ ] Check free space. Download to `/data/pkg/bulanci-X.pkg.part`, compare with `SHA256SUMS` from
      the release, then rename. A broken or wrong download is deleted.
- [ ] Then show: "Install it from Settings > GoldHEN > Package Installer."
- [ ] Tests: interrupted download, wrong checksum, full disk.

## Step 4: release

- [ ] README: maps, updating. Pipeline: one package.
- [ ] Release as `feat:`. This version is installed by hand; install the maps before removing the
      old package.
- [ ] Prove it on the PS4: publish a small `fix:` release, and update to it from the game.

## Risks

- The checksum comes from the same release as the package. It catches broken downloads, not a
  stolen GitHub account.
- The PS4 shows only MAJOR.FEAT. A `fix:` update looks the same there; `log.txt` has the full version.

## Later

Install without the player, through the PS4's own installer, as Itemzflow and Orbit Store do. Only
if a test on the PS4 shows that it can replace the running game.
