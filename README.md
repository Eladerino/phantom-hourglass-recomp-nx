# Phantom Hourglass Recomp

A native port of **The Legend of Zelda: Phantom Hourglass** (Nintendo DS) to Windows, Linux and Android, with a
Nintendo Switch fork below. The game's ARM9 code is statically recompiled to C and compiled ahead of time instead of
emulated; the rest of the DS comes from [melonDS](https://github.com/melonDS-emu/melonDS).

> **This project is about one game.** It is not a DS emulator and it will not run other DS titles. Everything here
> is aimed at getting *Phantom Hourglass* right. (The Switch fork is Phantom Hourglass only; a Spirit Tracks port
> is not started.)

https://discord.gg/P3nqgTarW - discord link here

For anyone who wants to join. 

> **No game data is included.** The game is built from your own dump, on your own PC or phone. The downloads
> (`PhantomHourglass.exe`, `PhantomHourglass.apk`) contain only the program. If you build it yourself (below), please
> don't share what you make: that game folder and APK contain the game.

## What you need: your own dump

Supported dumps, checked by SHA-1, are listed in the upstream table below (in the 'Upstream: what you need' section).

With a clean dump the D-pad doesn't move Link in the upstream build (the patch adds that); turn on **Analog stick** in the menu instead. On Switch the controls are different: the stick moves Link and the D-pad is the game's own binds (see [Playing on Switch](#playing-on-switch)).
On Switch, the clean USA dump (`azee.nds`, SHA-1 in the table below) is the one used: it goes at
`sdmc:/switch/ph-recomp/rom/azee.nds`. See [Installing on Switch](#installing-on-switch).

- For Switch: a modded Switch running Atmosphère (see Installing on Switch below). Only the clean USA dump is
  used on Switch — every Switch build and flight to date was built from it. The D-pad and Button-controls
  patches are in the table below because the recompiler accepts them, but no Switch build has ever been made from a
  patched dump; a Europe dump (`azep.nds`) is the code fallback only if `azee.nds` is absent, and no Europe
  Switch build has been staged or booted.

## Nintendo Switch (this fork)

This fork adds a Nintendo Switch target to the upstream project,
[dguillot-gh/phantom-hourglass-recomp](https://github.com/dguillot-gh/phantom-hourglass-recomp):
a homebrew `.nro` for a console running Atmosphère, launched from a Sphaira forwarder tile (not title
takeover, not the homebrew menu). The fork lives at
[Eladerino/phantom-hourglass-recomp-nx](https://github.com/Eladerino/phantom-hourglass-recomp-nx),
branch `switch-skeleton`. The Switch section below describes the current state as of the v0.2.0 release (2026-12-07). Everything
below the Switch section describes the upstream project and its PC/Android builds.

### Status on Switch

It boots and plays on real hardware. The renderer is the deko3d GPU renderer, at 2x internal resolution by
default (1x to 4x selectable), with the OpenGL and Compute renderers not built for Switch. Finished frames are
drawn by a real Mesa GLES presenter (OpenGL ES 3.2, Mesa 20.1.0-rc3 NV120) running on its own presenter
thread, which is what holds the game at 60 fps at 1x and 2x (see Performance below). It runs at stock clocks
(1020/384/1331 MHz): the forwarder title (`054918A52C8D1000`) is not in the sys-clk boosted list. It has not
been played from start to finish, so later areas should be expected to have bugs. The gamepad is the
controller: Button actions are on by default (the face buttons are contextual, not single-purpose: A talks,
interacts and attacks in front of Link, B swings the sword, and A with the stick rolls; where Link cannot
move, the same buttons drive a touch pointer instead) and the D-pad is the game's own binds. Stick direction
(cursor and movement) is partly disputed — see Known issues below.

Playable, early, and not yet played from start to finish. The furthest any test session has got is the opening
through Mercay Island; later areas are little tested — expect bugs. What follows is what the Switch port does
today, measured on hardware at stock clocks (see Performance below). Nothing in this section is taken from the
PC/Android version.

| | |
|---|---|
| Title screen, file select, dialogue | works — title reached on every boot; file select reachable by pad alone via the touch cursor (Phase M); dialogue advances by cursor tap and by A-tap (Phase N) |
| Opening through Mercay Island | works — first live gameplay on hardware in Phase K (Mercay Island, Link walking); Phases M and N played the opening (Niko, Tetra, Ghost Ship, Bellum) through to free gameplay on Mercay beach |
| Saving and loading | works, with a caveat — Phase K verified the save fix: zero "save: cannot write" lines in a 4,808-line log, `azee.sav` rewritten and the leftover `azee.sav.tmp` gone. The save loads at boot (524,288 B). Caveat: the save on the card is still the Phase L opening state — the Mercay progress from Phases M and N was never saved, because those sessions were closed from HOME instead of with the game's Save and Quit |
| Screenshots | works — right-stick down writes a 256×384 PNG to `data/screenshots/` as `shot-<n>.png` (Phase K: 4 files; Phase L: 1) |
| ZL/ZR layout swap, menu, save states | works — ZL/ZR toggles verified in Phase K (13 ZL + 22 ZR notes, all legal single toggles); the menu opens with Select+Start (the chord; MINUS+PLUS retired); States saves and loads (Phase L: slot 12 saved with thumbnail, loaded back to the title) |
| Touch cursor (L3) | works — the virtual-pad polarity is capture-proven (up is up); the real-pad inversion report is still open — see Known issues |
| Gamepad (Button actions, D-pad) | works — the chord fix flew and passed 2026-11-30 (Button actions live, the chord opens/closes the menu, no Collection leak). The face buttons are contextual, not single-purpose: A talks, interacts and attacks in front of Link, B swings the sword, and A with the stick rolls; where Link cannot move, the same buttons drive a touch pointer instead. The D-pad is the game's own binds: Up opens the map, Left the Menu, Right the items, Down the map |
| Interpolation: 3D scenes blended to 60 fps | works — Phase N: `gx-interp` logged 1,816 lines (one per 60-frame window); interpolation active in 1,334/1,816 windows (73%), and in 1,334/1,393 (96%) of the 3D windows (opening cutscenes + Mercay gameplay). It smooths motion; it does not fix speed |
| Later areas (Temple of the Ocean King onwards) | little tested — expect bugs |
| Spirit Tracks | not started |

#### Performance

Measured on the Switch at stock clocks (1020/384/1331 MHz — the forwarder title `054918A52C8D1000` is not
among sys-clk's boosted IDs, so no overclock applies). The frame budget is 16.71 ms per frame at 59.83 Hz.
Numbers are medians over long captured sessions on the Mercay Island gameplay route, from the v0.2.0
optimization campaign (December 2026).

| Internal resolution | Mercay Island (median) | Notes |
|---|---|---|
| 1x | 59.7 fps | Before the presenter thread: 48.6 fps |
| 2x | 59.7 to 59.8 fps | The default in v0.2.0 |
| 4x | about 35 fps | GPU-bound; see below |

The presenter thread is the big change: presentation used to run on the emulation thread and cost it about
3.7 ms per frame at 1x; it now runs on its own thread with one frame in flight, and the emulation thread's
presentation cost is 0.04 ms per frame. At 4x the frame time is fully accounted for: the GPU render
(dominated by the final composite pass) is the cost, and the wait it creates shows up on the CPU side as a
pipeline wait, not as emulation work. 60 fps at 4x is not reached and not claimed. Later areas are little
tested, so treat Mercay as the measured case, not a promise for the whole game.

#### Known issues

- **Cursor Y direction — partly settled.** The virtual-pad polarity is now capture-proven: up is up, down is
  down (~153 DS px/s at full tilt, guards flight 2026-11-30). The live hands-on report from 2026-11-27 that
  stick-up moves the cursor DOWN on the real pad, title and in-game, is still open — the two disagree, and the
  difference is the real pad versus the injected virtual pad. Do not call this fixed until a flight settles the
  real-pad direction with viewed captures.
- **Stick movement Y — DISPUTED, same story.** Phase N: stick-up walks Link SOUTH (proven twice: pond to
  beach/sea, facing south). Phase M: stick-up walked Link NORTH (camera panned up). Virtual-pad evidence from
  the guards flight (2026-11-30) says a down deflection walks Link south, which agrees with Phase M — Phase N's
  south finding is the outlier. Still an open dispute, not fixed.
- **A is the interact hook now.** Pressing A taps in front of Link, talks to NPCs and advances dialogue — the
  chord-fix flight (2026-11-30) logged A taken at the touch check 13 times onto actors. The old A-tap mechanism
  (a stylus tap 24 px in front of Link, latched on the first stick movement) is superseded by the hook. The
  game's own rule still stands underneath: dialogue advances on a stylus tap, not on a raw KeyA press.
- **Title touch — needs a sustained touch, probably.** Phase N: 50 ms taps failed twice, a 500 ms held-A
  advanced to file select. Phase O saw a 50 ms tap advance on its second attempt — but that segment is
  unreliable (hands-on overlap), so treat "hold the touch" as the safe way, not a proven rule.
- **50 ms click — mixed.** Title: fails (Phase N). File select: passes (slot/Start/Adventure, 3/3). Dialogue:
  passes (41 batches × 3 taps advanced Niko/Tetra/Ciela/Oshus dialogue, Phase N).
- **Trophies Reset — touch-tap only.** The Reset confirm has no gamepad or key binding (source-checked,
  Phase L); it needs a physical finger tap, which the test driver cannot inject. Untested, not broken.
- **Trophies — the viewer works; no achievement has yet been observed unlocking on Switch.**
- **HD text — in the menu, but in-game dialogue text was never compared on Switch hardware.** Phase L tested
  the wrong surface: the menu's own glyphs are identical with HD text on and off at 3× zoom.
- **Continue — row enabled, activation untested.** The menu footer read "Continue from 11-27 08:43" in
  Phase M (matching the `resume.state` written by Phase L's Quit), but nobody has selected it; Phase N
  found the row visible but not selectable from the Settings tab, and the States tab was not tried.
- **Flickering shadows — UNDER INVESTIGATION.** Reported live 2026-11-27: flickering shadows "anywhere in the
  overworld", in sustained play. The interpolate-guards flight (2026-11-30) narrowed it for Mercay walking: the
  guarded paths essentially did not occur during overworld walking (0 held, 1 cut in ~9,000 frames), so the
  interpolate hypothesis is weakened, not refuted. A 575-frame burst capture the same night caught no artifact
  frame. The best source-level explanation is now the upstream matcher rewrite (Vizpok `1917620`, draw-order
  pairing losing shadow identity on camera reloads) — watch-only, unproven. The distinguishing test (same walk
  with `interpolate=0`) has not been run yet.
- **Intro cutscene does not skip on A.** The storybook panels are timer-driven (~30–150 s each); a held A
  during the intro did not skip (Phase N). This is the game's own pacing, not a stuck input.
- **Menu quirks (Phase L, minor).** The Settings list does not scroll — the Quit row (row 14, last) sits
  below the visible area and the cursor bar disappears off the bottom. The Continue row overlaps the
  "Software renderer only (Switch)" footer at 720p. Long D-pad batches lose presses on this menu (use
  short batches with a capture between).
- **ZL/ZR held across the menu closing fires one spurious layout toggle** (desk-found from the Phase K log
  and source, minor). Fixed in code (`61f3490`: the menu-close re-arm now polls the live axis state instead
  of clearing it); not flight-proven.
- **Gamepad layout — shipped in the release build.** The layout documented in Playing on Switch (analog
  moves Link; the D-pad is the game's own binds: Up opens the map, Left the Menu, Right the items, Down the
  map; long slash on B+Up only, roll on A+stick, D-pad gated on the overworld) is the one the release build
  ships (`5fd8897` + `47f432b`). Earlier text here described the pre-release binds (Left the map, Right the
  Collection) and a redesign flight as still owed; that description is superseded.

#### JIT (ARM7): the gate passed, the speedup does not exist yet

The sys-split probe (Phase N) says an ARM7 JIT is worth building: overhead-corrected ARM7 medians are
12.16 ms/f on the title (42.7% of `sys`) and 11.71 ms/f in game (41.0% of `sys`), against a gate of
≥ 5 ms/f AND ≥ 25% of `sys` — passed by more than 2× on both legs. A JIT NRO has since been built
(`d3cd1fd4`), but it has not been staged or flown, and its survival after a workspace cleanup is unverified.
The JIT is OFF by default. Quote no speedup factor and no fps claim for it.

#### GPU renderer: deko3d

The Switch build renders with a deko3d GPU renderer (internal resolution 1x to 4x, `deko_scale`; a 3x step
is offered as well and was not measured), with the software renderer kept as a fallback and a menu choice. A
fresh install starts on the GPU renderer: the compiled defaults combine to the deko3d choice (an earlier
default pair silently landed fresh installs on the software renderer; fixed in v0.2.0). Finished frames are
presented through the Mesa GLES presenter on the presenter thread (see Performance). Texture filtering
(`textures`) and the two 3D fixes (`fixes`: fewer seams, stable textures) are on by default at the settings
chosen for v0.2.0.

### Installing on Switch

1. Dump your own Phantom Hourglass cartridge (see "What you need" above). The Switch build uses the
   **clean USA dump** only.
2. On the SD card, copy the staged build into `sdmc:/switch/ph-recomp/` (see the layout below).
3. Put your clean USA dump at `sdmc:/switch/ph-recomp/rom/azee.nds` — that exact file name. The game
   looks for `azee.nds` first and only falls back to `azep.nds` if it is absent.
4. Launch from the HOME Menu: tap the **Phantom Hourglass** forwarder tile
   (titleId `054918A52C8D1000`). Do not launch through hbmenu title takeover.
5. First boot defaults to the GPU renderer at 2x internal resolution, with the Analog stick on and the
   FPS counter shown. `settings.ini` is written the first time a setting changes (and again on Quit).

```
sdmc:/switch/ph-recomp/
  ph-recomp.nro          (the game)
  ph-recomp.nacp         (title metadata, staged alongside the NRO)
  rom/azee.nds           (your clean USA dump, exact name)
  data/settings.ini      (written when a setting changes, and on Quit)
  data/saves/azee.sav    (512 KB flash save)
  data/states/           (save states + resume state, created by the game)
  data/screenshots/      (screenshots, created by the game)
  data/temple_floors.txt (Temple of the Ocean King floors reached)
  stderr.log             (startup + probe log, overwritten every boot)
```

Re-staging the NRO never touches `data/saves/`: your save is left alone.

Last verified staged build before v0.2.0 (gamepad chord fix, 2026-11-30): NRO 42,149,957 bytes, sha256
`d2d59086ad807bcd88595a8f464c2033304f716577e2fd44afeacf04fc60aa68`, built from `4881a34`, flight-passed
the same night (Button actions, chord, Collection). The v0.2.0 build (NRO 44,042,309 bytes, sha256
`7dbaa0466a045364f01f25d106465542afaad118117d6664285374cc97b413e9`, built from `1cc3b8b`) is built and
verified on the PC; staging it and its verification flight are the next step.

### Building the Switch version

The v0.2.0 release provides the Switch build as a downloadable NRO from the Releases page. The NRO contains
no game data: it still needs your own dump at `sdmc:/switch/ph-recomp/rom/azee.nds` (see Installing on Switch).
You can also build it yourself, from your own dump, as described below. There is no one-click Switch builder yet.
The build that actually works is a two-stage cross-compile, driven from the LOQ so far:

1. **Host build first** (Windows PowerShell, from the fork clone). This runs `ntr-recomp` on your
   clean USA dump and generates the recompiled C:
   ```powershell
   git clone --recurse-submodules https://github.com/Eladerino/phantom-hourglass-recomp-nx.git ph-recomp-nx
   cd ph-recomp-nx
   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\RUN-ALL.ps1 -NoTest -Rom <path to your clean USA dump>
   ```
   `-NoTest` skips the PC launch/smoke test. This leaves `build/release/recomp_generated/`
   (`func_table.c` + 64 `funcs_*.c` shards). melonDS is pinned at `906e9eb`
   (`git submodule update --init --depth 1` if it is missing).
2. **Switch configure + build** (devkitPro devkitA64: `switch-dev`, `switch-cmake`, `switch-mesa`,
   `switch-libdrm_nouveau`; `DEVKITPRO` set — the `switch` preset requires it):
   ```sh
   cmake --preset switch -DPH_ROM=<path to your clean USA dump> -DPH_GENERATED_DIR=<build/release/recomp_generated>
   cmake --build --preset switch
   ```
   453 steps; configure ~5 min, build ~6 min on the LOQ (Phase O). SDL3 comes from
   devkitPro/SDL @ `c329016c` (`switch-sdl-3.4`), fetched at configure time.
3. **Output:** `build/switch/frontend/ph-recomp.nro` (+ `ph-recomp.nacp`), packaged automatically
   by `elf2nro` + `nacptool` from `$DEVKITPRO/tools/bin`. Stage both files to
   `sdmc:/switch/ph-recomp/` and your dump to `sdmc:/switch/ph-recomp/rom/azee.nds`.

> **Re-run the host generation step after any hook change.** The Switch build statically links the
generated module (`recomp_generated/`: `func_table.c` + 64 shards) — it does not run the recompiler.
After a change to the hook sites (`frontend/config/azee/hooks.txt`, `functions.txt`, `regions.txt`),
re-run step 1 before the Switch build, or the Switch build will silently keep the old generated code.
(This bit the project on 2026-11-30: a six-day-old generated module shipped with none of the new pad
hooks.) Hook-body-only changes need no re-generation (frontend-only rebuild).

### Playing on Switch

The gamepad is the controller; the touchscreen (handheld) or the gamepad cursor (docked) is the stylus.
Analog-stick movement is on by default (change it in the menu, or `stick=` in `settings.ini`). The default
layout is Bottom (touch screen only); ZL swaps the shown screen and ZR toggles Both screens stacked.

#### In game

| Switch | DS |
|---|---|
| A | Talk / interact: taps in front of Link, talks to NPCs, advances dialogue |
| B | Sword: slash (wide, or long with D-pad Up / stick up) |
| X | Spin (also Y+B) |
| Y | Walk (hold with the stick for a slow walk) |
| L | L — hold an item out (pointer on: center the pointer on Link); except in the Temple of the Ocean King lobby, where it steps the floor picker (see below) |
| R | R — hold an item out (pointer on: center the pointer on Link) |
| PLUS | Start |
| MINUS | Select (tap opens the Collection) |
| D-pad | The game's own binds: Up (in the overworld) opens the map, Left the Menu, Right the items, Down the map. Where Link cannot move, the D-pad moves the touch pointer instead. With Select held, the D-pad opens its own screens (menu, items, map) |
| Left stick, D-pad mode (setting off) | D-pad, 8-way, dead zone 0.35 |
| Left stick, Analog mode (default) | Moves Link: a virtual stylus held 22–80 px from him (22 px, just past the game's 20 px dead zone, is a slow walk; 80 px is a run), dead zone 0.22. With the pointer on, it moves the pointer instead |
| L3 (menu closed) | Toggle the touch cursor on/off |
| R3 | Recenter the cursor (cursor on) / mic blow (cursor off, menu closed) |

A on its own (KeyA) does not advance dialogue — the game advances dialogue on a stylus tap only. What makes A work
is the interact hook: pressing A taps in front of Link (24 px, one tile and a half), onto the nearest actor, so it
talks to people and advances dialogue one line per tap. A+stick direction rolls instead of talking, and A+D-pad
rolls too (the D-pad direction also reaches the game, so that screen opens as well).

#### Touch and the gamepad cursor

| Input | Stylus |
|---|---|
| Finger on the touchscreen (handheld) | Stylus at that spot, bottom screen only. Lifting clears within one frame — the frontend polls the touch state directly, because the Switch driver never delivers a finger-up event |
| L3 (menu closed) | Toggles the touch cursor on/off. Crosshair overlay; the left stick moves it and A taps at it |
| Left stick, cursor on | Moves the cursor: dead zone 0.15, 60 px/s just past the dead zone, 480 px/s at full tilt — it crosses the 256 px-wide screen in about half a second |
| A, cursor on | Taps at the cursor. The tap is a 100 ms time hold, not a frame count: while A is held the stylus stays down, and on release it stays asserted for 100 ms |

Priority when more than one wants the stylus: finger beats cursor tap beats A-tap beats analog stick. While the
cursor is on, the pad is a mouse, not a controller: DS buttons are swallowed (A is the tap, not KeyA), the
right-stick functions, R3 mic and the analog stick are gated off, and ZL/ZR stay live. Opening the menu suspends
the cursor (its position is kept) and it resumes where it was when the menu closes. With the Top-only screen
layout the bottom screen is not shown, so the cursor cannot tap.

> **Stick directions — partly settled.** The virtual-pad polarity is capture-proven (up is up, down is down).
> A live hands-on report on 2026-11-27 said stick-up moved the cursor down on the real pad, title and in-game;
> that report is still open. If up feels backwards on the real pad, that is this known dispute, not the
> controller.

#### Right stick and triggers (menu closed, cursor off)

| Input | Does |
|---|---|
| Right stick up, held | Fast-forward (the game runs unpaced, audio dropped) |
| Right stick down, edge | Screenshot, to `data/screenshots/` |
| Right stick left, held | Close the DS lid (both screens black; release reopens) |
| Right stick right, held | Blow sample (the bundled mic sample) |
| R3 | Recenter the cursor (cursor on). Held: mic blow (generated noise) — menu-gated and cursor-gated, so it does not blow with the menu open or the cursor on |
| ZL, past halfway (>16383) | Swap the shown screen: Touch ↔ Top (from Both it goes to Touch) |
| ZR, past halfway (>16383) | Toggle Both screens stacked ↔ the single Touch screen |

The right stick reads its dominant axis only, past 0.6 deflection, so a diagonal picks one function and a light
bump picks none. ZL/ZR are trigger axes, not buttons: they fire on the edge past halfway, and a trigger held
through the menu opening does not fire when the menu closes.

#### Overlay menu — Select+Start together

Press Select and Start together, in either order; the menu opens on the chord. A half-chord waits 150 ms for the
other half — while it waits, neither button reaches the game, so the chord never pauses the game or opens the
Collection by accident; a lone press is delivered once the wait expires.

| Input | Menu |
|---|---|
| D-pad up/down | Move between rows (Settings), slots (States), or trophies (Trophies, ±1) |
| D-pad left/right | Change the row's choice (Settings); move the slot (States); cycle the filter All / Done / Left (Trophies) |
| A | Confirm: steps the row's choice (Settings); loads the selected slot, if it has a save (States); nothing (Trophies) |
| B | Close the menu |
| L3 | Next page: Settings → States → Trophies → Settings |
| R3 | Save a state to the selected slot — States page only |
| Finger tap | Taps the row, chip, tab, slot card, or button under it. This is the only way to use the click-only controls: the Trophies Reset and Prev/Next buttons, and the States Save/Load buttons |

**Settings** — the Switch values in the release build:

| Row | Switch choices |
|---|---|
| Screen | Touch / Top / Both |
| Renderer | Software / GPU (the deko3d renderer; Compute is not offered on Switch) |
| Resolution | 1x / 2x / 3x / 4x (GPU only; software is 1x) |
| 3D textures | Pixels / Smooth / Sharp / xBR (GPU only) |
| 3D fixes | Off / Seams / Warp / Both — Seams and Both need the GPU renderer; Warp works with software |
| 3D frame rate (test) | 30 fps / 60 fps (interpolation; off by default) |
| Picture | Sharp / Smooth |
| HD text | Off / On |
| Top text on touch | Off / On (subtitles) |
| Picture size | Fit / Stretch |
| Widescreen | 4:3 only on Switch |
| FPS counter | Off / Top L / Top R / Bot L / Bot R |
| Fullscreen | Off / On |
| Gamepad's left stick | D-pad / Analog |
| Language (restart) | Auto / EN / FR / ES — Europe dumps add DE / IT |
| Continue | Continue from where you quit (greyed out until there is a resume point) |
| Quit | Quit the game |

The **Buttons** category holds the controls rows: **Button actions** (Off / On), **Controls** (Auto /
Controller / Touch), **Gamepad layout** (Nintendo / Xbox presets), a per-button remapping row ("Change a
button, then press the new one", for the face buttons, L/R, Start, Select and the D-pad) and **Reset all
buttons and keys**. The Dev category only appears with `dev=1` set by hand.

**States:** 12 slots in a 4-column grid. Arrows move the slot (left/right ±1, up/down ±4, wrapping around). A loads
the selected slot if it has a save; R3 saves to it. Tapping a card selects it; the Save and Load buttons below the
grid do the same by tap. There is no pad shortcut for save/load outside the menu — F5/F8 are keyboard-only.

**Trophies:** 67 achievements. D-pad up/down scrolls ±1, left/right cycles the filter (All / Done / Left).
PgUp/PgDn (±6) have no gamepad bind. Reset is touch-tap only, with a two-tap confirm: the first tap arms it, the
second tap resets. The Prev/Next buttons scroll ±5 by tap.

### Settings and logs

Settings live in `data/settings.ini` beside the saves. A few `key=value` lines. Edit the file by hand or change
the matching menu row where one exists. The file is written with all keys whenever a setting changes in the
game (menu rows, pad choices, stick mode, the ZL/ZR screen toggles, keyboard hotkeys), and again when you Quit
from the menu. Closing the game from the HOME menu no longer loses changes: a HOME close runs no shutdown
code, so the game does not rely on an exit-time save. An existing `settings.ini` is always respected; the
defaults below are what a fresh install (no `settings.ini`) starts with.

| Key | Default on Switch | What it does |
|---|---|---|
| `renderer` | `gpu` | The deko3d GPU renderer. `software` is the fallback; a saved `compute` line also lands on software on Switch. |
| `deko_scale` | `2` | The GPU renderer's internal resolution, 1 to 4. 1x and 2x hold 60 fps on the measured route; 4x is about 35 fps. |
| `present_thread` | `1` | Present finished frames on the presenter thread. The v0.2.0 performance change; set to `0` for the old serial path. |
| `fps` | `1` | Show the FPS counter. |
| `fps_corner` | `0` | The counter's corner: 0 top left, 1 top right, 2 bottom left, 3 bottom right. |
| `stretch` | `1` | Stretch the picture to fill the window (off: the DS's shape, with bars). |
| `textures` | `1` | 3D texture filtering with the GPU renderer: 0 the DS's pixels, 1 smooth, 2 sharp, 3 xBR. |
| `fixes` | `3` | 3D fixes bitmask: 1 fewer seams, 2 stable textures. 3 is both. |
| `gyro` | `1` | Aim the touch cursor with the controller's gyro while the cursor is on. No menu row; settings.ini only (0 forces stick-only aiming). |
| `stick` | `1` | Left stick moves Link (Analog). Menu row "Gamepad's left stick: D-pad / Analog". |
| `interpolate` | `0` | Blend the game's 30 Hz 3D scenes to 60 fps, one frame of latency. Smooths motion, does not fix speed. No menu row; also `--interpolate`. Proven on hardware in Phase N. |
| `gx_probe` | `0` | Log the gx-probe scene-match stats and the gx-interp counts every 60 frames to `stderr.log`. The gx-interp line needs `interpolate` on too. No menu row; also `--gx-probe`. |
| `frame_time` | `0` | Log a per-frame time split every 60 frames to `stderr.log`. No menu row; also `--frame-time`. |

The diagnostic keys (`frame_time`, `gx_probe` and friends) are off by default and stay off in v0.2.0; they are
measurement toggles for development sessions, not player settings. Note: a saved `renderer=compute` line (a
hand edit, or a settings file carried over from a PC build) also lands on the software renderer on Switch,
because Compute has no Switch backend; the menu's Software row itself saves as `renderer=software`. The GPU
renderer is `renderer=gpu`.

Each boot writes `sdmc:/switch/ph-recomp/stderr.log`, truncated on every boot. Found a bug?
[Open an issue](../../issues) and include:

- **Where:** Switch (this fork)
- **Settings:** the contents of `settings.ini`
- **Dump:** USA clean (or what you used)
- **What happened:** the steps to get there, plus a screenshot or a save state if you can
- **Logs:** `stderr.log` at `sdmc:/switch/ph-recomp/stderr.log` — pull it off the card **before you launch
  the game again**, because it is truncated on every boot

Please don't attach your ROM or any game files.

### Switch code layout

The Switch build is the `switch` CMake preset (`PH_SWITCH=ON`). The Switch-only code is in `frontend/src/`:

- `main.cpp` — the frontend loop, gamepad/touch input, the touch cursor, A-tap, the overlay-menu chord and
  nav, the right-stick functions, settings load/save
- `switch_present.cpp` — the Mesa GLES presenter: the software renderer's two 256×192 frames are uploaded
  each frame as a 2-layer array texture and drawn as quads, through SDL3-nx's EGL context
- `menu.cpp` / `menu.hpp` — the overlay menu (Settings / States / Trophies pages)
- `ph_stick.cpp` / `ph_stick.hpp` — the analog-stick virtual stylus, which moves Link from his tracked position
- `ph_actions.cpp` / `ph_actions.hpp` — the gamepad Layout: button stripping, the Select+Start chord holdback, the D-pad binds (map synthesis on Left, Collection on Select)
- `ph_pad_hooks.cpp` / `ph_pad_hooks.hpp` — the six pad hooks (move, slash, spin, roll, interact, dialog) that drive Link from the gamepad
- `ph_temple.cpp` — the Temple of the Ocean King floor picker (L only)
- `game_module.cpp`, `ph_hooks.cpp`, `ph_text.cpp`, `achievements.cpp` — the game module, runtime hooks,
  HD text, and Trophies; shared with PC/Android

### What is not here yet

- **ARM7 JIT:** gated, default off. A JIT NRO has been built (`d3cd1fd4`) but not staged or flown, and its
  survival after a workspace cleanup is unverified. No measured JIT speedup exists — no factor is quoted.
- **4x at 60 fps:** the deko3d renderer exists and ships in v0.2.0, but 4x internal resolution runs at about
  35 fps. The cost is measured (GPU render, dominated by the final composite pass); reducing it is future
  work. 1x and 2x are the 60 fps settings.
- **Updater:** decided, not implemented. The updater will ship the NRO (the SPM precedent); the design is
  recorded, the pipeline has to prove itself first.
- **Spirit Tracks:** not started.
- **Upstream rebase:** the Switch line last synced with upstream at `021b128` (merged 2026-12-05). Upstream
  has since reorganized into the "Phantom Tracks" suite layout with a universal launcher (33 commits, none
  of them Switch work). Merging that restructure is a project of its own and is deliberately not part of
  v0.2.0. One small upstream fix (a debug-overlay pause lock, `94d08b9`) is noted as a possible later
  manual port; there is no evidence it affects the Switch build.

## Upstream project (PC and Android)

Everything below is the upstream project's own documentation, kept for reference. It describes Windows, Linux and
Android only; Switch differences are in the section above.

<details>
<summary>Upstream: screenshots (PC and Android)</summary>

<p>
  <img src="docs/images/pc-16x9-gpu.jpg" width="100%" alt="PC: a temple room in 16:9 with the GPU renderer at 8x">
</p>
<p>
  <img src="docs/images/phone-16x9-compute-4x.png" width="49%" alt="Phone: 16:9 rendering with Compute at 4x">
  <img src="docs/images/pc-menu.jpg" width="49%" alt="PC: the side menu (F1) over the game">
</p>
<p>
  <img src="docs/images/phone-minimap-temple.jpg" width="100%" alt="Phone: 21:9 in the Temple of the Ocean King, with the minimap of the floor map and sand timer in the corner">
</p>

</details>

<details>
<summary>Upstream: features</summary>

## Features

- Software, OpenGL and Compute renderers, up to 8x on PC and 4x on Android
- Widescreen (16:9 and 21:9) with Compute
- HD dialogue text (vector font at screen resolution)
- 67 offline achievements with a Trophies viewer (matching RetroAchievements set #14323)
- 12 save-state slots, plus Continue from where you quit
- Language selector: English, French and Spanish, plus German and Italian on Europe dumps
- Touch, keyboard and gamepad; analog-stick movement; mic and blow buttons
- Android: movable on-screen controls, portrait mode with both screens stacked
- Android: dual-screen handhelds (AYN Thor, Ayaneo Pocket DS, a dual-screen add-on) or a TV: one DS screen on each
  display (on by default when a second display exists; ≡ menu → Display or the start screen's Settings: *Dual screen*,
  *Second display shows*, *Touch screen* for the AYN Thor). Phones with one screen are unchanged. Not yet tried on such a device.
- Android: a minimap of the other screen in the bottom-left corner (landscape), like a game's corner map: tap it to
  swap the screens, hold it to move it, pinch it to resize it, or hide it with the MAP button. It moves above dialogue
  boxes and hides in cutscenes.
- Temple of the Ocean King floor checkpoints: every floor Link reaches is remembered, and 1F's stairs down can take
  him straight to any of them (see below)

Tested devices and fps measurements: [docs/TESTED.md](docs/TESTED.md).

Ideas and features being considered next: [docs/WISHLIST.md](docs/WISHLIST.md).

</details>

<details>
<summary>Upstream: download and play (PC and Android)</summary>

## Download and play

No building needed: download the program from the [Releases](../../releases) page and bring your own dump (any one
from the table below).

- **Windows:** download `PhantomHourglass.exe`, run it and select your ROM. The game is built on your PC from it, once
  (about a minute); nothing from the game is downloaded.
- **Android (8+, arm64):** install `PhantomHourglass.apk`, open it, choose your ROM, and the game is built on the phone
  (about a minute). Later versions install over it and keep your saves.

**D-pad:** with a clean dump the D-pad doesn't move Link yet; turn on **Analog stick** in the menu and move with a
gamepad's stick (on Android it turns the on-screen D-pad into a stick). With the USA or Europe **D-pad patch** dump, the D-pad works. D-pad movement
on clean dumps is in progress (Spirit Tracks Recomp already has it).

## The launcher, changing the ROM, starting over (Windows)

After the first build, `PhantomHourglass.exe` opens a launcher before the game. The game page has **CONTINUE** (where you last quit) or
**PLAY**, and **Start game** (from the title screen). The cog opens Settings, which has two tabs. **Display** holds the
main settings: screen, renderer, resolution, 3D textures, widescreen, fullscreen and HD text. The in-game menu (F1 or
Esc) has the rest. **Game files** has **Change ROM...** (pick another dump: the game is built again from it, saves
kept), **Rebuild game** (from the kept ROM) and **Open folder** (the data folder). The X quits. Mouse, keyboard
(arrows, Enter, Esc) and gamepad (D-pad, A, B, shoulder buttons) all work. `--no-launcher` starts the game straight away; `--setup` builds again from the command line.

Everything lives in the data folder (the launcher's Settings, **Game files**, **Open folder** opens it):

- `%APPDATA%\PH-Recomp\PhantomHourglass` (paste it into Explorer's address bar), or
- `data\` next to the exe when a file named `portable.txt` is next to it (a portable copy, e.g. on a USB stick).

| Folder / file | What it is | Starting over |
|---|---|---|
| `game\` | the game built from your ROM (`ph_game.dll`, `ph_game.id`) | delete: it is built again at the next start |
| `rom\` | the copy of your ROM it was built from (`azee.nds` or `azep.nds`) | delete to be asked for a ROM again |
| `saves\` | your in-game save (`azee.sav` / `azep.sav`) | **keep** |
| `states\` | save states and the Continue state | keep (delete only to drop them) |
| `settings.ini` | settings | delete to go back to the defaults |

To start over with a different ROM by hand: close the game, delete `game\` and `rom\`, start `PhantomHourglass.exe` and select
the new dump. Your saves stay.

</details>

<details>
<summary>Upstream: what you need (PC and Android)</summary>

## What you need

- Your own dump. Supported (checked by SHA-1):

  | Dump | SHA-1 |
  |---|---|
  | USA | `4c8f52dd719918bbcd46e73a8bae8628139c1b85` |
  | USA, D-pad patch | `7e0d26d143992f1eee182b24f1abb9e7f038eacf` |
  | USA, D-pad patch (PT-BR) | `2e61c66d449c64e4d79a4b8694712803f45878c1` |
  | USA, Button controls patch | `8915d99da2dd99bd2c05bc7a79fd2660a5e8ce5e` |
  | Europe | `02be55db55cf254bd064d2b3eb368b92a5b4156d` |
  | Europe, D-pad patch | `8e3bbda6056c47f06fecf1a06d9f144a19283d88` |

  With a clean dump the D-pad doesn't move Link (the patch adds that); turn on **Analog stick** in the menu instead.
- Windows 10/11 64-bit or Linux, about 10 GB of disk, and an OpenGL 3.3 GPU for the GPU renderer.
- For Android: an Android 8+ arm64 phone (OpenGL ES 3.2 for the GPU renderer) and a USB cable.

</details>

<details>
<summary>Upstream: quick start (Windows PC and Android)</summary>

## Quick start (new to this?)

You build the game on a Windows PC from your own copy of the game. It takes about an hour the first time, mostly
waiting. Step by step:

1. **Install Git** (to download this project): open the Start menu, type `PowerShell`, open it, and paste this line
   (right-click pastes), then press Enter:
   ```powershell
   winget install --id Git.Git -e
   ```
   Close PowerShell and open it again afterwards.
2. **Make a folder for everything**, for example `C:\Games\ph-workspace`, and inside it a folder named `roms`. Put
   your Phantom Hourglass dump in `roms` (any file name).
3. **Download the project** into that folder. In PowerShell, paste these two lines (change the path if you used another
   folder):
   ```powershell
   cd C:\Games\ph-workspace
   git clone --recurse-submodules https://github.com/dguillot-gh/phantom-hourglass-recomp.git ph-recomp
   ```
   Don't use GitHub's green "Download ZIP" button: the ZIP leaves out melonDS, and the build then fails.
   The folder should now look like this:
   ```
   C:\Games\ph-workspace\
     ph-recomp\           (the project)
     roms\your-dump.nds   (your game)
   ```
4. **Build it** (installs the build tools the first time; Windows asks for admin once):
   ```powershell
   powershell -NoProfile -ExecutionPolicy Bypass -File ph-recomp\scripts\RUN-ALL.ps1
   ```
   When it says it's done, open `C:\Games\ph-workspace\games\PhantomHourglass\` and double-click
   `PhantomHourglass.exe` (`PLAY.cmd` does the same). That folder is the whole game: move it anywhere you like.
5. **For an Android phone:**
   - Turn on USB debugging once: Settings → About phone → tap **Build number** seven times; then Settings → System →
     Developer options → **USB debugging** on.
   - Plug the phone into the PC with a USB cable and tap **Allow** on the phone when it asks.
   - In the same PowerShell window:
     ```powershell
     powershell -NoProfile -ExecutionPolicy Bypass -File ph-recomp\scripts\RUN-ANDROID.ps1
     ```
     It builds the app, installs it and copies your game in. Without a cable, add `-NoPhone`: it only makes the app (in
     `apks\`); copy that file to the phone, tap it to install, and pick your ROM on the app's start screen.

**If something goes wrong:** the script stops with a `FAIL` line that says what's missing. Every step's full output is
in the `logs\` folder; attach the newest log when you [open an issue](../../issues). Don't attach your ROM.

</details>

<details>
<summary>Upstream: building (Windows and Linux)</summary>

## Building

The short version, for people who already use Git and PowerShell.


Put the repository and your ROM side by side:

```
workspace/
  ph-recomp/          (this repository)
  roms/your-dump.nds  (any name)
```

**Windows**

```powershell
git clone --recurse-submodules <this repository> ph-recomp
powershell -NoProfile -ExecutionPolicy Bypass -File ph-recomp\scripts\RUN-ALL.ps1
```

This installs the build tools, builds the game and makes a `PhantomHourglass\` folder; run its `PLAY.cmd`. For the phone,
run `scripts\RUN-ANDROID.ps1` next. Every script takes `-DryRun`. Details and what each script changes on your PC:
[scripts/README.md](scripts/README.md).

**Linux**

```sh
nix develop --command ./scripts/build-linux.sh
nix develop --command games/PhantomHourglass/play.sh
```

Without Nix, install CMake 3.28+, Ninja, GCC and SDL3's build dependencies, then run `./scripts/build-linux.sh --rom
<path>`. Details: [scripts/README-LINUX.md](scripts/README-LINUX.md).

**Switch**

The Switch build is a two-stage cross-compile; see "Building the Switch version" under "Nintendo Switch" above.
In short: host-build with the `release` preset to generate the recompiled C, then `cmake --preset switch`
under devkitA64. There is no in-tree one-click Switch builder.

</details>

<details>
<summary>Upstream: controls (PC and Android)</summary>

## Controls

**PC:** mouse is the stylus. Arrows = D-pad, X/Z/S/A = A/B/X/Y, Q/W = L/R, Enter = Start, Right Shift or Backspace = Select.
M = mic (shout), N = blow, C = close the lid. F1 or Esc opens the menu. F5/F8 save/load a state, F9 continues.
Tab/F2 switch screens, F11 fullscreen, \` (hold) fast-forward. Gamepads work too.

**Gamepad (PC):** Start taps the game's Menu button (on the touch screen), Select + Start opens the menu, L3 swaps the screen shown, R3 blows into the microphone. In the menu: D-pad, A to choose, B to close, L / R for the settings' categories (Display, Graphics, Game, Dev), Select for the next page.

**Android:** touch is the stylus. The small buttons are the menu (≡), TOP (top screen), ⟳ (portrait), MAP (the minimap), MIC, BLOW and
LID.
The menu has the renderer, save states and "Move and resize controls".

**Temple of the Ocean King checkpoints:** every floor Link walks down to is remembered (in `temple_floors.txt`, in
the data folder). Once he has been past B1, the Entry Hall (before 1F) shows *1F Stairs Down: B1 (L)* at the top of
the screen: press L to step through the floors reached (B1, then the deeper ones). Then go down to 1F as usual, where
the sand timer starts, and 1F's stairs down lead to the floor picked instead of B1. Link arrives as if he had come
down that floor's own stairs: the floor starts fresh, and keys from floors above are not carried down. L is used only
while the picker is shown; R and everything else go to the game. The floors are kept for every save file alike.

</details>

<details>
<summary>Upstream: testing and reporting issues</summary>

## Testing and reporting issues

Known issues and the devices it's been tested on are in [docs/TESTED.md](docs/TESTED.md).

Found a bug? The quickest way is **Report a bug**: in the PC launcher's settings (Game files) or the in-game menu
(F1 / Esc), on the phone in the launcher or the game's ≡ menu. It writes one text file with the app version, the ROM's
release and SHA-1 (never the ROM itself), your system and GPU, your settings, the game build's logs and the end of the
program's log.

- **PC:** the file (`bug-report-<date>.txt`) is saved in the data folder (`%APPDATA%\PH-Recomp\PhantomHourglass`, or `data\` beside the
  program with `portable.txt`), the folder opens, and so does a GitHub "new issue" page with a short summary filled in:
  describe what happened and drag the file into it. The program's own log is `log.txt` in the same folder.
- **Phone:** the share sheet opens with the file attached: send it by email, Discord, Drive, or post it on GitHub.

Or [open an issue](../../issues) yourself and include:

- **Where:** PC (Windows or Linux) or phone, with the phone model
- **Settings:** renderer (Software, OpenGL or Compute), resolution, widescreen on or off
- **Dump:** USA or Europe, clean or D-pad patch
- **What happened:** the steps to get there, plus a screenshot or a save state if you can
- **Logs:** `log.txt` in the data folder (above), or for build problems the log in the workspace's `logs/` folder.

Please don't attach your ROM or any game files.

**For contributors:** the unit tests need no ROM. After building, run `ctest --preset release` (Windows) or
`ctest --preset linux-release` (Linux). On Windows, `scripts\4-TEST.ps1` also plays the game for a minute as a smoke
test. Before a PR that touches settings or menus, check both the PC menu and the Android menu and settings.

</details>

<details>
<summary>Upstream: how it works</summary>

## How it works

`ntr-recomp` turns the ROM's functions into C, which compiles into a game module that `ntr-runtime` runs natively,
with melonDS providing the rest of the DS hardware. Porting notes: [PH-PORT.md](PH-PORT.md).

</details>

## Credits and licence

Recompiler and runtime from [FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp) by JonathanDC64; DS
hardware from [melonDS](https://github.com/melonDS-emu/melonDS); function boundaries from the
[zeldaret/ph](https://github.com/zeldaret/ph) decompilation. Switch port in this fork (2026). Details in
[NOTICE.md](NOTICE.md).

GPL-3.0 ([LICENSE](LICENSE)). *The Legend of Zelda: Phantom Hourglass* is © Nintendo; this is an unofficial fan
project, not affiliated with or endorsed by Nintendo.
