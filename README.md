# Phantom Tracks NX

Native Nintendo Switch port of the Phantom Tracks project: native
ports of the two Nintendo DS Zelda games, **The Legend of Zelda:
Phantom Hourglass** and **The Legend of Zelda: Spirit Tracks**, built
on one shared engine. Each game's ARM9 code is statically recompiled
to C and compiled ahead of time instead of emulated; the rest of the
DS comes from [melonDS](https://github.com/melonDS-emu/melonDS). This
repository is the Switch fork of the upstream project,
[dguillot-gh/phantom-tracks](https://github.com/dguillot-gh/phantom-tracks).

**What runs on Switch today:** Phantom Hourglass, at a full 60 fps at
1x and 2x internal resolution at stock clocks (v0.2.0). Spirit Tracks
is part of the upstream project and of this repo's scope, but there
is no Spirit Tracks build for Switch yet; it is not included in this
port today.

Phantom Tracks - Discord - https://discord.gg/DAjg98HDd

> **No game data is included.** Each game is built from your own
> dump. The downloads contain only the program. If you build a game
> yourself, please don't share what you make: that game folder
> contains the game.

## The games

| Game / App | Where | Switch |
|---|---|---|
| **Phantom Tracks** (Universal Suite) | upstream `suite/` (PC and Android) | Not on Switch: the Switch build has no launcher |
| Phantom Hourglass | upstream `games/ph/` (PC and Android) | **Yes: this repo, v0.2.0** |
| Spirit Tracks | upstream `games/st/` (PC and Android) | Not yet: upstream scope only, no Switch build |

Upstream, the **Phantom Tracks** suite runs both games from one
launcher while keeping each game optional, its saves/states isolated
under `games/ph/` and `games/st/`, and its runtime in a separate
process. Standalone per-game builds remain supported. None of that
launcher ships on Switch: this fork is a single-game homebrew build
you launch from a forwarder tile, described below.

## Status on Switch

It boots and plays on real hardware. The renderer is the deko3d GPU
renderer, at 2x internal resolution by default (1x to 4x selectable;
a 3x step is offered and was not measured), with the software
renderer kept as a fallback and a menu choice. A fresh install starts
on the GPU renderer. Finished frames are drawn by a Mesa GLES
presenter (OpenGL ES 3.2) running on its own presenter thread, which
is what holds the game at 60 fps at 1x and 2x. It runs at stock
clocks (1020/384/1331 MHz): the forwarder title
(`054918A52C8D1000`) is not in any sys-clk boost list, so no
overclock applies.

Playable, early, and not yet played from start to finish. The
furthest any test session has got is the opening through Mercay
Island; later areas are little tested, so expect bugs.

### Performance

Measured on a real Switch at stock clocks, as medians over long
captured sessions on the Mercay Island gameplay route. The frame
budget is 16.71 ms per frame at 59.83 Hz.

| Internal resolution | Mercay Island (median) | Notes |
|---|---|---|
| 1x | 59.7 fps | Before the presenter thread: 48.6 fps |
| 2x | 59.7 to 59.8 fps | The default |
| 4x | about 35 fps | GPU-bound; see Known limitations |

Presentation runs on a dedicated presenter thread with one frame in
flight, and the GPU fence wait lives on that thread: the emulation
thread's presentation cost is 0.04 ms per frame at 1x (it was about
3.7 ms per frame before the presenter thread). At 4x the frame time
is accounted for end to end: GPU render, dominated by the final
composite pass, plus the pipeline wait it causes. 60 fps at 4x is
not reached and not claimed. Treat Mercay Island as the measured
case, not a promise for the whole game.

## Installing on Switch

You need a modded Switch running Atmosphère, and your own clean USA
dump of Phantom Hourglass. Supported dumps are listed by SHA-1 in
the upstream documentation this README links below.

1. Copy the build into `sdmc:/switch/ph-recomp/` (layout below).
2. Put your dump at `sdmc:/switch/ph-recomp/rom/azee.nds`, that
   exact file name. The name is the game's own header code: AZEE is
   the USA release of Phantom Hourglass (AZEP is Europe). The loader
   keeps and looks up the ROM by that code, so the file name doubles
   as the region check. The code can fall back to `rom/azep.nds`
   when `azee.nds` is absent, but that path has never been booted on
   Switch and is not supported by this release.
3. Launch from the Phantom Hourglass forwarder tile (titleId
   `054918A52C8D1000`), not through hbmenu title takeover.
4. If the game closes straight back to the HOME menu, look at
   `sdmc:/switch/ph-recomp/stderr.log`: startup errors are written
   there, and the usual cause is a missing or unrecognised dump.

```
sdmc:/switch/ph-recomp/
  ph-recomp.nro          (the game)
  ph-recomp.nacp         (title metadata, staged alongside the NRO)
  rom/azee.nds           (your clean USA dump, exact name)
  data/settings.ini      (written when a setting changes, and on Quit)
  data/saves/azee.sav    (512 KB flash save)
  data/states/           (save states + resume state, created by the game)
  data/screenshots/      (screenshots, created by the game)
  stderr.log             (startup + probe log, overwritten every boot)
```

Updating: copy the new build over your existing
`sdmc:/switch/ph-recomp/` folder, merging (do not delete the folder
first). Your saves, save states and settings are preserved;
installing the NRO never touches `data/`. Your existing settings.ini
is respected; the defaults below apply to fresh installs, or if you
delete settings.ini.

The v0.2.0 release provides the Switch build as a downloadable
NRO. The NRO contains no game data: it still needs your own dump
at `rom/azee.nds`, as laid out above. Building it yourself from
your own dump is also supported (see Building in the current
README's Switch section, carried over unchanged when this draft
is applied).

## Playing on Switch

The gamepad is the controller, and touch play works as on the DS:
a finger on the touchscreen (handheld) or the gamepad cursor
(docked) is the stylus.

Button actions are on by default, and the face buttons are
contextual rather than single-purpose: A interacts (talk, look, pick
up, throw), attacks in front of Link, and turns the pages of a
message; A with the stick rolls; B swings the sword (B with Up a
long slash, Y with B, or X alone, a spin attack). Where Link cannot
move (the game's screens, a conversation, the map), the same buttons
drive a pointer on the touch screen instead: A touches there, B goes
back. The stick moves Link (hold Y to walk), and the D-pad keeps
the DS's own binds (Up is the map, Left the menu, Right the items,
Down the map).

Blowing into the microphone is synthetic on Switch: hold R3 for
generated noise, or push the right stick right for the bundled blow
sample.

The overlay menu opens with Select+Start together. Its **Buttons**
page holds the controls rows: Button actions (Off / On), Controls
(Auto / Controller / Touch), a Nintendo or Xbox layout preset,
per-button remapping, and a reset. The full input tables (touch
cursor, right stick and triggers, menu navigation, save states,
Trophies) are in the current README's Playing on Switch section and
carry over unchanged when this draft is applied.

## Settings and defaults

A fresh install (no settings.ini) starts with:

- Internal resolution **2x**
- The **GPU renderer** from first boot
- FPS counter **on**, in the top-left corner
- Picture **stretched** to fill the window
- **Smooth** 3D texture filtering
- Both 3D fixes on (fewer seams, stable textures)

Settings are written to settings.ini at the moment a change is
applied, from every place a setting can change (the menu, the pad
choices, the stick mode, the ZL/ZR screen toggles, the keyboard
hotkeys), and again when the game exits through its Quit option.
Closing the game from the HOME menu loses nothing: a HOME close
runs no shutdown code, so the game does not rely on an exit-time
save.

Key settings (the full table is in the current README's Settings and
logs section):

| Key | Default on Switch | What it does |
|---|---|---|
| `renderer` | `gpu` | The deko3d GPU renderer. `software` is the fallback; a saved `compute` line also lands on software on Switch. |
| `deko_scale` | `2` | Internal resolution, 1 to 4. 1x and 2x hold 60 fps on the measured route; 4x is about 35 fps. |
| `present_thread` | `1` | Present finished frames on the presenter thread. Set to `0` for the old serial path. |
| `fps` | `1` | Show the FPS counter. |
| `fps_corner` | `0` | The counter's corner: 0 top left, 1 top right, 2 bottom left, 3 bottom right. |
| `stretch` | `1` | Stretch the picture to fill the window (off: the DS's shape, with bars). |
| `textures` | `1` | 3D texture filtering: 0 the DS's pixels, 1 smooth, 2 sharp, 3 xBR. |
| `fixes` | `3` | 3D fixes bitmask: 1 fewer seams, 2 stable textures. 3 is both. |
| `gyro` | `1` | Aim the touch cursor with the controller's gyro while the cursor is on. No menu row; settings.ini only. |

The diagnostic keys (`frame_time`, `gx_probe` and friends) are off
by default and stay off; they are measurement toggles for
development sessions, not player settings.

Each boot writes `sdmc:/switch/ph-recomp/stderr.log`, truncated on
every boot. Found a bug? Open an issue and include where (Switch),
your settings.ini contents, your dump (USA clean, or what you used),
what happened, and stderr.log pulled off the card before you launch
the game again. Please don't attach your ROM or any game files.

## Known limitations

- **Phantom Hourglass only.** This Switch build plays Phantom
  Hourglass. Spirit Tracks is upstream's second game and this
  project's scope, but no Spirit Tracks Switch build exists yet.
- **4x runs at about 35 fps.** The frame time there is accounted for
  end to end (GPU render, dominated by the final composite pass,
  plus the pipeline wait it causes), but reducing it is a project of
  its own and has not been done. 1x and 2x are the 60 fps settings.
- **Later areas of the game remain little tested.** The opening
  through Mercay Island is the well-trodden route; expect bugs
  further in. The game has not been played from start to finish on
  this port.
- **No real blow puzzle has been played through yet** on the
  microphone fast path. Its code paths are verified, and it falls
  back safely when it does not match, but the puzzle itself is
  untested.
- **No launcher on Switch.** Upstream's universal launcher, its
  Controls tab, and the Android on-screen controls editor are
  PC/Android surfaces; the Switch build has no launcher. Remapping
  on Switch lives in the menu's Buttons page.
- **The upstream "Phantom Tracks" restructure is not merged.** This
  fork last synced with upstream before the suite restructure.
  Merging that restructure is a project of its own. One small
  upstream fix (a debug-overlay pause lock) was reviewed and is a
  candidate for a later manual port; there is no evidence it affects
  the Switch build.
- **ARM7 JIT: not shipped.** A JIT build exists experimentally; it
  is off by default, unflown, and no speedup factor is claimed for
  it.

## The repository

```
engine/        what both games share: the runtime, the recompiler, melonDS and the other third-party code,
               the shared frontend files, the build CLI, tools and tests
games/ph/      Phantom Hourglass: its game.json, recompiler configs, game code (ph_*), tests, docs;
               the Switch frontend lives in games/ph/frontend (the switch CMake preset)
games/st/      Spirit Tracks: the same for Spirit Tracks (st_*); no Switch target yet
docs/          the plan that brought the two projects together (ENGINE-PLAN.md)
```

This tree is at the fork's last upstream sync (before the suite
restructure), so there is no `suite/` folder here yet; upstream's
universal launcher lives in the upstream repository. The upstream
PC/Android documentation (features, download and play, the
launcher, building, controls, testing) is kept in this README below
this point when this draft is applied, unchanged except for the
combined-project framing.

## License

GPL-3.0 ([LICENSE](LICENSE)). Each game's NOTICE.md lists the third-party code and where its parts came from.
