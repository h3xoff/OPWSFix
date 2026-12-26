# OPWSFix

High frame rate, ultrawide and higher resolutions with a full-width HUD, and a smooth mouse camera for
**ONE PIECE WORLD SEEKER** on PC.

![ONE PIECE WORLD SEEKER at 3440x1440 with OPWSFix](docs/images/hero.jpg)

OPWSFix is an in-memory mod: it never changes the game's files on disk, and it works on its own.

## Features

| | |
|---|---|
| **Frame rate above 60 FPS** | The game's "60 FPS" option becomes a cap that follows your monitor (for example 162 FPS on a 165 Hz FreeSync/VRR monitor), or any value from 30 to 500. |
| **Precise frame limiter** | Smoother frame pacing than the game's own limiter, with little CPU cost. |
| **Normal game speed below the cap** | The original game runs in slow motion whenever it cannot hold its frame rate. The optional variable timestep (**F7**) keeps the game at real-time speed instead. |
| **Resolutions above 1080p** | The resolution list no longer stops at 1080p when Windows display scaling is above 100%. |
| **Ultrawide (21:9) and other monitor shapes** | Your monitor's own aspect ratio and resolution (for example 3440x1440) appear in the game's menu. The view is Hor+, in-engine cutscenes included. |
| **Full-width HUD and menus** | On screens wider than 16:9 the HUD, menus and title screen use the whole width: elements the game anchors to the screen edges (map, health, button prompts) sit at the real edges instead of in a centred 16:9 block. The framed sea-chart backgrounds of the title, menus and map keep their wheel, emblem and other ornaments in shape at the screen edges, and the map shows markers up to its wider edge. Story videos can optionally fill the width. |
| **Direct mouse camera** | The same mouse movement turns the camera by the same amount at any frame rate (the original camera turns less and less above 60 FPS). **F4** switches back to the original camera. |
| **Clean audio** | No crackling sound at high frame rates. |
| **Controller crash fix** | Fixes the crash at startup with some controllers (for example GameSir), which also happens without the mod. |
| **Log and crash report** | `scripts\OPWSFix.log` lists what is active, warns about settings that conflict with the mod, and records crashes. |

## Comparison

Original 60 FPS cap vs OPWSFix:

![Original game at its 60 FPS cap and 1920x1080 vs OPWSFix at ~157 FPS and 3440x1440](docs/images/fps-compare.jpg)

Resolution menu with Windows display scaling above 100%: the original list stops at 1080p; with OPWSFix it offers
3440x1440 (21:9):

![Original resolution list vs 3440x1440 21:9 with OPWSFix](docs/images/resolution-compare.jpg)

## Performance

Measured on the test system: Radeon RX 9070 XT, Ryzen 9 7900, 3440x1440 165 Hz monitor, game at full settings.

| Scene | Original game | With OPWSFix |
|---|---|---|
| Town (screenshots above), 3440x1440 | 60 FPS (cap), 1920x1080 at most | ~155-160 FPS (automatic cap 162 = 165 Hz - 3) |
| Busiest city view, 3440x1440 | 60 FPS (cap), 1920x1080 at most | ~100-135 FPS (the GPU is the limit) |

Below the cap the original game runs in slow motion, because every frame advances a fixed 1/FPS step. With
`VariableTimestep=1` (or **F7**) the game keeps real-time speed at any frame rate.

## Requirements

- ONE PIECE WORLD SEEKER, **Steam version**.
- Windows 10 or 11, 64-bit.
- Nothing else: the Ultimate ASI Loader (`winmm.dll`), which loads the mod into the game, is included in the release
  zip.

## Installation

1. Close the game.
2. Download `OPWSFix-<version>.zip` from [Releases](https://github.com/h3xoff/OPWSFix/releases).
3. Extract it into a folder of its own, for example in Downloads or as `<game folder>\OPWSFix-package`. Do not extract
   it into the game folder itself or into its `scripts\` or `plugins\` folders.
4. Double-click `install.cmd`. It finds the game in the default Steam library, or in the folder above the package. If
   your game is somewhere else, drag the game folder onto `install.cmd`, or run:
   ```
   install.cmd "D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER"
   ```
5. Start the game and set:
   - Frame rate **60 FPS** (this option becomes the mod's cap);
   - your monitor's resolution, with render scale **100%**;
   - **Borderless** window mode.

   Then restart the game: it applies the frame rate and the resolution only at startup.

`install.cmd` adds `winmm.dll` (only when the game folder has none), `scripts\OPWSFix.asi` and `scripts\OPWSFix.ini`.
When you upgrade, your `OPWSFix.ini` is kept and the new defaults are written next to it as `OPWSFix.ini.new`. A
key missing from your file uses its default (so after an upgrade from 1.0.0 the full-width UI is on).

**Manual install:** copy `winmm.dll` into the game folder (the folder with `OPWS.exe`), and `OPWSFix.asi` and
`OPWSFix.ini` into a `scripts` folder inside it (create it if needed). If the game folder already has a `winmm.dll`,
keep it only if it is the Ultimate ASI Loader.

## Uninstall

Run `uninstall.cmd` from the package the same way (double-click, or drag the game folder onto it). It removes
`scripts\OPWSFix.asi` and its logs, and `winmm.dll` when no other ASI mod still needs it and it is the copy this
package installed (a loader you installed yourself is kept). Your `scripts\OPWSFix.ini` is kept; delete it by hand if
you want.

If you also use OPWSUpscale, uninstall OPWSUpscale first, then OPWSFix.

## Hotkeys

The keys work while the game window has the focus.

| Key | What it does | Setting in `OPWSFix.ini` |
|---|---|---|
| **F7** | Variable timestep on/off: normal game speed when the PC cannot hold the frame cap | `[Framerate] ToggleKey` |
| **F4** | Direct mouse camera <-> the game's original mouse camera | `[Mouse] ToggleKey` |
| (unbound) | Writes every UI layer and element on screen to the log, for bug reports about the wide UI | `[Diagnostics] UIDumpKey` |

OPWSFix draws nothing on screen; the log records every toggle. With the companion mod
[OPWSUpscale](https://github.com/h3xoff/OPWSUpscale) installed, its on-screen panel (**Home**) also lists the
OPWSFix keys with their current state, and a short notice appears when you press them.

![The hotkey panel drawn by OPWSUpscale, with the OPWSFix keys](docs/images/hud-panel.jpg)

## Configuration

The settings are in `<game folder>\scripts\OPWSFix.ini`. Changes apply the next time the game starts. The most useful
ones:

| Section | Key | Default | What it does |
|---|---|---|---|
| `[Framerate]` | `TargetFPS` | `0` | Frame cap. `0` = automatic from the primary monitor: refresh rate - 3 when FreeSync/VRR can work, the refresh rate itself when it cannot, 60 on 60 Hz monitors. Or a value from 30 to 500. |
| `[Framerate]` | `VariableTimestep` | `0` | `1` = start with the variable timestep on (F7 switches it in game either way). |
| `[Framerate]` | `ToggleKey` | `F7` | Key for the variable timestep. `none` turns the key off. |
| `[Display]` | `MonitorAspect` | `1` | `0` = keep the game's original 16:9 resolution list. |
| `[Display]` | `AspectFrom` | `auto` | Resolution used for the aspect ratio: `auto` (primary monitor) or, for example, `3440x1440` if the game runs on another monitor. |
| `[Display]` | `WideUI` | `1` | HUD and menus use the full width of a screen wider than 16:9. `0` = the game's centred 16:9 UI. |
| `[Display]` | `UIMaxAspect` | `0` | Widest UI aspect ratio, for example `2.39` keeps the UI of a 32:9 screen at 21:9 width. `0` = the screen's own. |
| `[Display]` | `BackgroundFill` | `slice` | Full-screen menu backgrounds: `slice` (framed sea-chart backgrounds keep their edges in shape, only the middle is stretched; others are stretched), `stretch`, `cover` (no distortion, top and bottom cut off) or `off` (centred 16:9 picture). |
| `[Display]` | `MovieFill` | `0` | `1` = story and title videos fill the width, with the top and bottom cut off. `0` = black bars at the sides. |
| `[Mouse]` | `DirectCamera` | `1` | `0` = the game's original mouse camera. |
| `[Mouse]` | `Sensitivity` | `1.0` | Mouse camera speed: `1.0` = the speed the game had at 60 FPS. Lower it (for example `0.5`) if it feels too fast. |
| `[Mouse]` | `ToggleKey` | `F4` | Key for the direct mouse camera. `none` turns the key off. |
| `[Diagnostics]` | `UIDumpKey` | `none` | Key that writes the UI on screen to the log (for example `F9`), for bug reports. |

Every key is explained in [`dist/OPWSFix.ini`](dist/OPWSFix.ini) and in the
[technical reference](docs/technical.md#configuration-scriptsopwsfixini).

## Compatibility

- Made for the current Steam version of the game (build 4402468). After a game update, any feature whose code no
  longer matches is skipped and the log says so.
- **Works alone.** The optional companion mod [OPWSUpscale](https://github.com/h3xoff/OPWSUpscale) replaces the
  game's TAA with an upscaler through OptiScaler (DLSS, FSR, XeSS and the others OptiScaler offers). The two mods share
  the same `winmm.dll` and run together.
- Borderless window mode is recommended. Exclusive fullscreen is untested, and windowed mode keeps the 16:9 resolution
  list.
- The full-width UI needs a game resolution wider than 16:9 (for example 3440x1440 with `MonitorAspect=1`, in
  borderless or fullscreen). At 16:9, 16:10 or 4:3 the UI is the game's own.
- The game folder's `winmm.dll` must be the Ultimate ASI Loader. Other ASI mods loaded by it can stay.

## Troubleshooting / FAQ

The log is `<game folder>\scripts\OPWSFix.log`. After a crash and a relaunch, the previous session's log (with the
crash report) is in `scripts\OPWSFix.prev.log`. Look for `WARNING` lines first: they say what to change.

**The game runs in slow motion.** The log says `the game is running at N% of real time`: the PC cannot hold the cap.
Press **F7** (variable timestep), or lower `TargetFPS`, the render scale or the graphics settings. With VSync on in the
game, never set a cap above the monitor's refresh rate.

**FreeSync / VRR does not work in borderless.** Open Windows **Settings > System > Display > Graphics**, add
`OPWS.exe`, and under **Options** turn on **Optimizations for windowed games**.

**The resolution list still stops at 1080p.** Check that `DpiAware=1` in `OPWSFix.ini`. If the log says
`the game still sees a DPI-virtualized desktop`, clear "Override high DPI scaling" in `OPWS.exe` Properties >
Compatibility.

**My 16:9 resolutions are gone.** In borderless and fullscreen modes the game lists only one aspect ratio, and the mod
makes it your monitor's. Set `MonitorAspect=0` to get the original list back.

**The game opens on another monitor.** The automatic settings use the primary monitor. Set `AspectFrom` to that
monitor's resolution (the log suggests the value), and `TargetFPS` if its refresh rate differs.

**The game closes at startup with a controller connected.** `JoystickGuard=1` (the default) fixes the known case; the
log shows `joystick guard: id N hidden`. For other crashes, look for the `CRASH unhandled exception` lines in the log
and include them in a bug report.

**A HUD or menu element is misplaced, cut off or stretched.** Please report it, with the UI dump: set
`UIDumpKey=F9` (or another free key) in `OPWSFix.ini`, start the game, open the screen with the problem and press the
key once. Then open an [issue](https://github.com/h3xoff/OPWSFix/issues) with a screenshot and `scripts\OPWSFix.log`
(it lists every UI layer and element that was on screen). To play meanwhile, try another `BackgroundFill`, or set
`WideUI=0` for the game's centred 16:9 UI.

**The HUD is still a centred 16:9 block.** Check that `WideUI=1`, and that the game runs at a resolution wider than
16:9 (borderless, with `MonitorAspect=1`). The log has a `wide UI: 3440x1440 -> UI canvas 2580x1080 units` line
when the wide UI is active.

**A key does nothing.** Check the `hotkeys:` line of the log (it says why a key is inactive), the `WARNING` lines (two
features on the same key), and that the game window has the focus.

**Audio crackles.** Check that the log has `CRI server frequency pinned to 120 Hz`.

More details in the [technical reference](docs/technical.md).

## Building from source

Requirements: Visual Studio 2022 Build Tools with the C++ workload, CMake 3.24+ and Ninja (the copies shipped with
Visual Studio work). There are no external libraries.

```
build.cmd
```
configures, builds Release and runs the tests; the mod is `build\OPWSFix.asi`. To also check the signatures against your
copy of the game, set `OPWS_GAME_EXE` first (without it that test is reported as skipped):
```
set "OPWS_GAME_EXE=D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER\OPWS.exe"
build.cmd
```
`package.cmd` builds and makes the release folder and zip in `build\package\`. It needs `dist\winmm.dll`, which is not in
the repository: see [`dist/README_UAL.txt`](dist/README_UAL.txt).

How the mod works, the full ini reference and the tests are described in [docs/technical.md](docs/technical.md).

## Licence and credits

- Author: [h3xoff](https://github.com/h3xoff).
- OPWSFix is released under the [MIT licence](LICENSE).
- **Ultimate ASI Loader** by ThirteenAG (MIT), <https://github.com/ThirteenAG/Ultimate-ASI-Loader>: the `winmm.dll`
  in the release zip is its unmodified v10.0.4 x64 release, with its licence as `LICENSE_UAL.txt`. See
  [THIRD_PARTY.md](THIRD_PARTY.md).
- ONE PIECE WORLD SEEKER belongs to its rights holders. This is an unofficial mod, not affiliated with or endorsed by
  them.

*AI-assisted project.*
