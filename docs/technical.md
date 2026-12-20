# OPWSFix technical reference

This page has the details behind the [README](../README.md): how each feature works, every ini key, the hotkey rules,
the install scripts, the log and the tests.

In-memory mod for **ONE PIECE WORLD SEEKER** (Steam build 4402468, exe SHA-256 `efbe294b...cc90`, PE timestamp
`0x5dd2f17e`).
- The executable is **never changed on disk**. The patches are applied to the running process and found through AOB
  signatures (no fixed addresses).
- Nothing related to DRM or `steam_api` is touched.

Engine: Ganbarion's own (`jet::`/`vw::`/`app::`), Direct3D 11, CRIWARE. It is **not** Unreal Engine 4.
The original analysis is in [`feasibility-and-architecture.md`](feasibility-and-architecture.md).

OPWSFix works on its own. Its companion mod [OPWSUpscale](https://github.com/h3xoff/OPWSUpscale) (replaces the
game's TAA with the upscaler you pick in OptiScaler: DLSS, FSR, XeSS and others; GPU and CPU savings) is optional.
When both are installed, OPWSUpscale also draws the on-screen hotkey HUD, which includes OPWSFix's keys (see
[On-screen HUD](#on-screen-hud)).

## How it works

| Feature | How |
|---|---|
| **Frame rate above 60** | Rewrites the "60 FPS" branch of the engine's FPS getter (`mov eax,<float>; movd xmm0,eax; ret`). At startup the engine derives both the limiter target **and** the fixed update step (dt = 1/FPS) from that value. The in-game "60 FPS" option becomes `TargetFPS`; the "30 FPS" option stays 30. |
| **Automatic cap** | `TargetFPS=0` (default) picks the cap from the primary monitor: refresh rate - 3 when FreeSync/VRR can work in borderless, the refresh rate itself when it cannot, and 60 on 60 Hz monitors. |
| **Precise limiter** | Replaces the engine limiter, a `Sleep(1)` loop with about 1 ms of jitter, with a high-resolution timer that spins only the last part of the wait. It is swapped in at the 2 vtable entries that point to the original, with the same semantics (including the carry of up to 4 ms). |
| **Percentile spin** | The Windows timer wakes up late, so the limiter spins the end of each wait. With `AdaptiveSpin=1` the spin covers only the `SpinPercentile` (99) of the timer lateness measured over the last 10 s, instead of always `SpinMicroseconds`. This saves about 0.1 to 0.35 ms of CPU per frame at a 165 FPS cap, with the same frame pacing. Details in [Limiter](#limiter). |
| **Variable timestep** | Optional. Game speed independent of the frame rate: below the cap, each frame advances the game by the real time it took instead of 1/FPS, so the game no longer runs in slow motion. At the cap nothing changes. Off at startup by default; **F7** switches it on and off in game. Details in [Timestep](#timestep-fixed-in-the-original-game-variable-with-the-mod). |
| **Resolutions above 1080p** | Declares the process *per-monitor DPI aware*. The exe has no DPI manifest, so with 125% Windows scaling the game saw 2752x1152 instead of 3440x1440 and its list stopped at 1080p. |
| **21:9 / monitor aspect ratio** | Replaces the 4:3 entry of the game's aspect table (the h/w double and its x100000 integer copy) with the monitor's aspect. 3440x1440 then shows up in the menu and the monitor is detected as "supported". |
| **Direct mouse camera** | On by default. The game's camera treats mouse movement as a speed multiplied by the frame time: above 60 FPS the same movement turns less (about 1/3 at 170 FPS), and with the variable step it also wobbles from frame to frame. The mod replaces the 2 vtable entries of the camera update (`GameCameraBehaviorForControl`/`ForSnipe`, found through RTTI) with a hook that turns each mouse count into a fixed angle, at any frame rate. With the mouse still, the camera behaves exactly as the original. The gamepad is not changed. **F4** switches back to the game's mouse camera to compare. |
| **Clean audio above 60 FPS** | The game sets the CRI audio server frequency to FPS x 2; the mod pins it to 120 Hz (the value at 60 FPS), and keeps the 1 ms timer resolution the original limiter requested. |
| **Startup crash with some controllers** | Intercepts the two WinMM joystick functions the game imports (`joyGetDevCapsW`/`joyGetPosEx`). It hides the ids that DirectInput bound to a connected device that is not a joystick (for example the media-key collection of a GameSir controller). The legacy `dinput.dll` reads out of bounds in that case and closes the game, even without the mod. XInput controllers and real joysticks keep working. |
| **Diagnostics** | `scripts\OPWSFix.log` records what the engine adopted (FPS, dt, resolution, scale, VSync, dynamic resolution, the monitor seen by the game), the active hotkeys, and warnings about problematic settings or a game running slower than real time. Unhandled crashes are logged with module + RVA, registers, stack and loaded modules. Periodic statistics are optional (`PerfLog=1`). |
| **HUD state export** | Exports `OPWSFix_GetHudState` (defined in [`src/common/opws_hud_api.h`](../src/common/opws_hud_api.h)) so that OPWSUpscale can show OPWSFix's keys and their state. OPWSFix itself draws nothing. |

**Already works without a mod:**
- The FOV is vertical, so 21:9 is automatically Hor+.
- The HUD is 16:9 and centred, without distortion.

**Side effect:** in borderless and fullscreen, the game lists a single aspect ratio, the monitor's.
- With the mod, a 21:9 monitor shows only 21:9 resolutions (3440x1440, 1720x720).
- The 16:9 ones disappear from those modes. In windowed mode the list stays 16:9.
- `MonitorAspect=0` restores the original behaviour.

## Install scripts

`install.cmd` and `uninstall.cmd` take the game folder as their first argument (dragging the game folder onto the
script does the same):
```
install.cmd "D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER"
```
Without an argument they look for `OPWS.exe` in the current folder, next to the script, in the script's parent folder
and the one above it, and in the default Steam library
(`C:\Program Files (x86)\Steam\steamapps\common\ONE PIECE WORLD SEEKER`). Started by a double click, the window waits
for a key before it closes so you can read the result (set `OPWS_NOPAUSE=1` to skip that wait when you call the script
from another script).

`install.cmd` stops with an error if it finds no `OPWS.exe`, and also when the package itself sits in the game folder,
or in `scripts\`, `plugins\` or any of their subfolders: the ASI loader loads every `.asi` in the game folder and in
`scripts\` and `plugins\` with their subfolders, so the package's own `OPWSFix.asi` would load next to the installed
one. It copies:
- `winmm.dll` (Ultimate ASI Loader), only when the game folder has no `winmm.dll` yet. An existing one is kept: it must
  be the Ultimate ASI Loader.
- `scripts\OPWSFix.asi`.
- `scripts\OPWSFix.ini`, only when it does not exist yet. On an upgrade your settings are kept and the shipped settings
  of the new version are written to `scripts\OPWSFix.ini.new` (only when they differ), so you can compare the two
  files.

In a release package `OPWSFix.asi` sits next to `install.cmd`. In the source tree the script takes it from `build\`
(run `build.cmd` first) and needs `dist\winmm.dll`, which is not in the repository: if it is missing, the script prints
where to download Ultimate ASI Loader v10.0.4 (rename its `dinput8.dll` to `winmm.dll`).

`uninstall.cmd` removes:
- `scripts\OPWSFix.asi`, `OPWSFix.log`, `OPWSFix.prev.log` and `OPWSFix.ini.new`;
- `winmm.dll`, but only when no other ASI plugin is left (`*.asi` in the game folder, or in `scripts\`, `plugins\` or
  their subfolders, for example `OPWSUpscale.asi`) and the file is the exact copy `install.cmd` ships. A loader you
  installed yourself is kept.

Your `scripts\OPWSFix.ini` is kept. When an `OPWSFix.asi` is also in the game folder itself, in `plugins\` or in a
subfolder of `scripts\` or `plugins\` (a package unpacked there), the script lists it, says that it still loads and
ends with an error code: delete that file by hand.

To remove both mods, uninstall OPWSUpscale first, then OPWSFix. If OPWSFix was uninstalled first, `winmm.dll` stays
(OPWSUpscale still needed it, and OPWSUpscale's uninstall never touches the loader): run OPWSFix's `uninstall.cmd`
again afterwards to remove it.

## Recommended game settings

- Frame rate **60 FPS**: this option becomes the mod's cap (`TargetFPS`).
- Your monitor's resolution (for example **3440x1440**) with render scale **100%**.
- **Borderless** window mode. Exclusive fullscreen is untested with the mod and the game requests 60 Hz for it.
- Dynamic resolution: see [Timestep](#timestep-fixed-in-the-original-game-variable-with-the-mod).
- Restart the game after changing them: it applies the frame rate and resolution only at startup.

## Hotkeys

| Key | Mod | What it does | ini key |
|---|---|---|---|
| **F4** | OPWSFix | Direct mouse camera <-> the game's mouse camera | `OPWSFix.ini` `[Mouse] ToggleKey` |
| **F7** | OPWSFix | Variable <-> fixed timestep | `OPWSFix.ini` `[Framerate] ToggleKey` |
| **F10** | OPWSUpscale | Upscaler on/off (upscaler <-> the game's TAA) | `OPWSUpscale.ini` `[Upscaler] ToggleKey` |
| **F11** | OPWSUpscale | Next upscaler quality mode | `OPWSUpscale.ini` `[Upscaler] ModeKey` |
| **Home** | OPWSUpscale | Show/hide the HUD hotkey panel | `OPWSUpscale.ini` `[HUD] ShowKey` |

F4 and F7 need OPWSFix; F10, F11 and Home need OPWSUpscale (see its README for the current list). Insert opens
OptiScaler's own menu (an OptiScaler key, not one of these mods).

Keys that are already taken, so do not bind them to the mods: Insert (OptiScaler menu), PageUp (OptiScaler FPS
overlay), PageDown (cycles the OptiScaler overlay), End (OptiScaler frame generation on/off) and F12 (Steam
screenshot). Free keys include Pause, ScrollLock and the unused F keys.

How the OPWSFix keys work:
- A key reacts only while the game window has the focus, once per press.
- **F7** works when `[Framerate] Enabled=1` and `PreciseLimiter=1` (the defaults), whatever `VariableTimestep` says:
  `VariableTimestep` only picks the state at startup.
- **F4** works when `[Mouse] DirectCamera=1` (the default) and the direct camera was installed.
- Key names: `none`, `F1`-`F24`, `Home`, `End`, `Insert`, `Delete`, `PageUp`, `PageDown`, `Pause`, `ScrollLock`,
  `A`-`Z`, `0`-`9`, `Numpad0`-`Numpad9`, or a virtual-key code `0x01`-`0xFE`. `none` turns a key off; `0` is the
  digit-0 key.
- The keys of `OPWSFix.ini` must differ from each other. On a clash the log warns and unbinds the later one:
  `[Framerate] ToggleKey` wins over `[Mouse] ToggleKey`, which wins over `[Framerate] SpinToggleKey`.
- When OPWSUpscale is installed (`OPWSUpscale.asi` next to `OPWSFix.asi`), the log also warns when an OPWSFix key
  equals one of OPWSUpscale's keys (one press would switch both). Nothing is unbound in that case: change one of them.
- At startup the log has one `hotkeys:` line with the keys that work in this session and, for each bound key that does
  not, the reason, for example `hotkeys: F7 variable step (now OFF), F4 direct mouse camera`.

## On-screen HUD

The HUD is drawn by **OPWSUpscale**: OPWSFix has no access to rendering. When both mods are installed, OPWSFix reports
its state to OPWSUpscale through the exported function `OPWSFix_GetHudState`, and its keys show up in the HUD next to
OPWSUpscale's:
- **Startup panel:** opaque boxes listing the hotkeys of both mods with their current state, shown for a few seconds
  once the first 3D scene has rendered. **Home** shows or hides it at any time.
- **Toasts:** a short message when a toggle changes, for example after pressing F7 or F4.
- OPWSFix entries: `Variable timestep` (ON/OFF, F7), `Direct mouse camera` (ON/OFF, F4) and, only when
  `SpinToggleKey` is bound, `Limiter spin` (`adaptive`/`fixed`). An entry is hidden when its key is `none` or when the
  feature is not available in this session (the `hotkeys:` log line says why).

The HUD settings are in the `[HUD]` section of `OPWSUpscale.ini` (see the OPWSUpscale README). With OPWSFix alone there
is no on-screen HUD; the log shows every toggle.

## Configuration (`scripts\OPWSFix.ini`)

The ini is read once at startup: changes apply the next time the game starts. Every key is documented in the file.
- Booleans accept `1/0`, `true/false`, `yes/no`, `on/off`. Decimal numbers accept `.` or `,`.
- Anything after `;` or `#` on a line is a comment.
- A value that cannot be used as written produces a `WARNING` line in the log and keeps the default (a number out of
  range uses the nearest allowed value). Unknown sections or keys (typos) are reported too.
- A missing ini or a missing line behaves exactly like the shipped file.

| Section | Key | Default | Meaning |
|---|---|---|---|
| `[Framerate]` | `Enabled` | `1` | Frame-rate patches (cap, limiter, variable step). |
| | `TargetFPS` | `0` | Cap that replaces the in-game "60 FPS" option. `0` = automatic (primary monitor), or 30 to 500. |
| | `PreciseLimiter` | `1` | High-resolution limiter instead of the engine's `Sleep(1)` loop. Needed by the variable step and F7. |
| | `SpinMicroseconds` | `1000` | Spun end of each wait in microseconds, 0 to 4000 (the maximum with `AdaptiveSpin=1`). |
| | `AdaptiveSpin` | `1` | Spin only the measured timer lateness. `0` = always `SpinMicroseconds`. |
| | `SpinPercentile` | `99` | Percentile of the timer lateness the adaptive spin covers, 99 to 100. |
| | `SpinToggleKey` | `none` | Developer key: adaptive <-> fixed spin. |
| | `VariableTimestep` | `0` | Start state of the variable step: `1` = variable, `0` = the original fixed step. |
| | `MaxDtMs` | `33` | Longest step per frame, 16.7 to 33 ms. Below 1000/`MaxDtMs` FPS the game slows down again. |
| | `HitchMs` | `250` | Frames longer than this (loading, alt-tab) advance only the fixed step, 50 to 2000 ms. |
| | `ToggleKey` | `F7` | Variable <-> fixed step in game. |
| `[Display]` | `DpiAware` | `1` | Per-monitor DPI awareness (resolutions above 1080p with Windows scaling). |
| | `MonitorAspect` | `1` | Make the monitor's aspect ratio (e.g. 21:9) a supported game aspect. |
| | `AspectFrom` | `auto` | Resolution the aspect is computed from: `auto` (primary monitor) or `WxH`, e.g. `3440x1440`. |
| `[Input]` | `JoystickGuard` | `1` | Hide joystick ids bound to devices that are not joysticks (startup crash). |
| `[Mouse]` | `DirectCamera` | `1` | Direct mouse camera. `0` = the game's mouse camera. |
| | `Sensitivity` | `1.0` | 1.0 = the game's speed at 60 FPS (with the menu level). 0.05 to 10. |
| | `VerticalScale` | `1.0` | Vertical relative to horizontal, 0.25 to 4 (1.78 = the original game's ratio). |
| | `AimingScale` | `1.0` | Extra factor while aiming, 0.1 to 4. |
| | `UseGameSensitivity` | `1` | Use the in-game sensitivity level and each camera's own gains. `0` = only `Sensitivity`. |
| | `ToggleKey` | `F4` | Direct camera <-> the game's mouse camera in game. |
| `[Diagnostics]` | `PerfLog` | `0` | Statistics every 10 s (developer tool). |

### Developer tools (off by default)

These are for testing and bug reports. None of them is needed for the performance features, which all work with every
diagnostic off.
- `[Framerate] SpinToggleKey=none`: bind a key (for example `Pause`) to switch the limiter spin between adaptive and
  fixed in game, to compare the two in the log.
- `[Diagnostics] PerfLog=0`: set `1` to write the frame rate, game speed and limiter statistics every 10 s. Warnings
  are always written.

OPWSUpscale ships its developer keys unbound and its detailed diagnostics off (see its README). If you bind one of
those keys, OPWSFix warns at startup when it equals one of its own keys.

## Timestep: fixed in the original game, variable with the mod

The original engine advances **1/FPS per frame**, a fixed step: it does not measure real time. If the PC cannot hold
the cap, the whole game runs in slow motion. The original game already does this below 60 FPS.

With the variable step (F7, or `VariableTimestep=1` at startup) the mod measures each frame, and the game speed stays
correct below the cap down to 1000/`MaxDtMs` FPS (about 30). How it works: the engine reads the update step
(`Engine+0x28`, 1/FPS) only in the frame step, before the limiter. The mod's limiter writes the real duration of the
frame that just ended there. At the cap the value stays exactly 1/FPS; below it, each frame advances the time it took,
between 1 ms and `MaxDtMs`. Hitches longer than `HitchMs` (loading, alt-tab) advance only the fixed step.

The audit of the exe showed that gameplay already receives dt as a parameter: movement, animation, AI, cloth, camera,
timers and cutscenes. There are no substeps and no accumulator. What still depends on the frame rate:
- **End of cutscenes:** the trigger window of the fade and the camera return is 2 frames at 60 FPS. That is why the
  step never exceeds 33 ms, a fixed ceiling in the code.
- **Mouse:** in the original game the mouse camera rotation is proportional to the step. With `DirectCamera=1` (the
  default) it no longer depends on the step or the frame rate.
- **Luffy's and Zoro's special modes:** they add a fixed bonus per frame, so their duration follows the frame rate.
  This already happens with any cap other than 60.
- **Small UI details, head look-at and the analog-stick ramp:** already frame-rate dependent in the original game.

With the fixed step (the default at startup):
- **Render scale 100%.** 125% at 3440x1440 renders 4300x1800 internally.
- **Dynamic resolution.** When on (the game's default) it aims for the new cap and may lower the internal scale down
  to 65% to hold it. When off, the image is sharp, but the cap must be sustainable.
- **VSync on** only with a cap at or below the monitor's refresh rate.
- If the log says `the game is running at N% of real time`, press F7 (variable step), or lower `TargetFPS`, the render
  scale or the graphics settings.

Limits of the variable step:
- The engine never shipped with a variable step.
- Some logic may count frames instead of time, such as some scripts.
- If something looks too fast or too slow only below the cap, compare with F7 and report it.

## Limiter

The limiter sleeps on a high-resolution timer and spins only the end of the wait, because the Windows timer wakes up
late. A spin sized for the worst lateness would stay at about 1000 us because of the rare 1-2 ms timer spikes (about
0.1% of frames, which no spin of up to 1 ms can cover): about 0.7 ms of CPU per frame at a 165 FPS cap. With
`AdaptiveSpin=1` each lateness goes into a histogram (25 us bins up to 2 ms), and the spin is the `SpinPercentile` (99)
of the last 10 s x 1.125 + 50 us, between 150 us and `SpinMicroseconds`.
- `SpinMicroseconds` applies until there are 300 measurements (more for higher percentiles: p99.5 adapts only with a
  cap of 67 FPS or more), and for 2 s after 6 late wakes in the same second.
- On a PC with a poor timer the spin stays at the maximum.
- Game time stays exact: a late frame is made up by the next one (the engine's own carry of up to 4 ms).

What to expect in the log at the cap (with `PerfLog=1`; compare the two modes with `SpinToggleKey` or
`AdaptiveSpin=0/1`; the 10 s window in which the key was pressed shows as `mixed (toggled)`, ignore it):
- The `limiter spin` line: the `budget` should sit at about 620-900 us instead of 1000, and `spun` about 0.1 to
  0.35 ms lower.
- The `timer lateness` line: `frames more than 250 us late` should stay at about 1 every 5-10 s.
- In OPWSUpscale (with `[Diagnostics] PerfLog=1` and `CpuDetail=1` in `OPWSUpscale.ini`), the main-thread
  `limiter + loop` stage should drop from about 0.75 ms.

The 1-2 ms timer spikes still happen (about 0.1% of frames), and the affected frame ends about 0.35 ms later than with
the fixed spin. So a 10 s window with a spike may show 1 or 2 unusual frames in the min/max step and
`frames over budget`. That is not a regression: the next frame compensates and game time stays exact. Without VSync
and VRR, only the tearing line moves.

## FreeSync in borderless

The game creates a legacy (blt) swapchain. In borderless, VRR works only if Windows upgrades it to the flip model:
1. Open **Settings > System > Display > Graphics**.
2. Add `OPWS.exe`.
3. Under **Options**, turn on **Optimizations for windowed games**.

The log shows the detected state (`framerate: Windows 'Optimizations for windowed games' = ...`). In automatic mode
(`TargetFPS=0`):
- with the option on, the cap is the monitor's refresh rate - 3;
- with it off, the cap is the refresh rate itself, because staying just below a fixed refresh rate causes stutter.

## Log

`scripts\OPWSFix.log` holds the current session. At each start the previous log is moved to `scripts\OPWSFix.prev.log`,
so after a crash and a relaunch the crash report is in the `.prev.log`.

Useful startup lines:
- `OPWSFix 1.0.0 | fps enabled=...`: the settings in use.
- `WARNING ...`: an ini value that was not used as written, a key clash, or a game setting that conflicts with the
  mod. The text says what to change.
- `hotkeys: ...`: the keys that work in this session and why the others do not.
- `game image at ...: PE timestamp ... is not the supported build`: the game was updated (see
  [Compatibility](#compatibility)).
- `CRASH unhandled exception`: module + RVA, registers, stack and loaded modules of a crash. Lines that start with
  `exception 0x...` and say `first chance: the code that raised it may still handle it` are not crashes by themselves
  (at most 5 are logged); they matter only when `CRASH` lines follow.
- `joystick guard: id N hidden: '<device name>' is NOT a joystick (...)`: the startup crash with some controllers
  (`DINPUT.DLL+0x13434`, called from `WINMM.dll`) was avoided. If DirectInput is not ready at startup, the guard logs
  `will retry`, then `available now`, or `still unavailable after 5 attempts` (the guard then stays off for that
  session).
- `display: WARNING the game still sees a DPI-virtualized desktop`: a compatibility option overrides the DPI awareness
  (clear "Override high DPI scaling" in `OPWS.exe` Properties > Compatibility).
- `WARNING the game is running at N% of real time`: the PC does not hold the cap with the fixed step. The warning is
  skipped during loading hitches. While the game stays slow it repeats after 1 minute and after 10 minutes, then ends
  with `(not logged again)`; it starts over when the speed has stayed at 99% of real time or more for 1 minute, or
  when the step mode is switched.
- `audio: CRI server frequency pinned to 120 Hz` and `1 ms timer resolution requested`: the audio fix is active.

## Compatibility

- Made for the Steam build 4402468 (PE timestamp `0x5dd2f17e`). On another build each feature is applied only if its
  signatures still match, and the log says which ones were skipped. After a game update, run the signature test (see
  [Building and tests](#building-and-tests)).
- Borderless is recommended. Exclusive fullscreen is untested and the game requests 60 Hz for it. Windowed mode lists
  only 16:9 sizes, so the aspect patch has no effect there.
- With VSync on in the game, never set a cap above the monitor's refresh rate: the game would run permanently slow (the
  log warns).
- The automatic modes use the **primary monitor**. When the game window is on a monitor of another size, the log warns
  and suggests `AspectFrom=<W>x<H>`. The automatic cap also uses the primary monitor's refresh rate, and the log does
  not check this: set `TargetFPS` yourself if the other monitor has a different refresh rate.
- **OPWSUpscale:** made to run together with OPWSFix. The two patch different places in the game, share the same
  `winmm.dll`, and OPWSUpscale's HUD shows OPWSFix's keys.
- **OptiScaler:** OPWSFix does not interact with it. It is used only by OPWSUpscale.
- **Other ASI loaders or `winmm.dll` wrappers:** the game folder's `winmm.dll` must be the Ultimate ASI Loader. The
  install script keeps an existing `winmm.dll` and does not check what it is.
- The direct mouse camera still reads the game's cursor (recentred with `SetCursorPos`), not Raw Input: very fast
  movement between two frames can lose a little. Axis inversion, the menu sensitivity level, the vertical limit and
  the game's own camera locks still apply.

## Building and tests

Requirements: Visual Studio 2022 Build Tools with the C++ workload, CMake 3.24+ and Ninja (the copies shipped with
Visual Studio work). There are no external libraries.

`build.cmd` configures, builds Release and runs the tests (`ctest`). The output is `build\OPWSFix.asi`.
`package.cmd` runs `build.cmd` and then makes the release folder `build\package\OPWSFix-<version>\` and its zip; it needs
`dist\winmm.dll` (see [`dist/README_UAL.txt`](../dist/README_UAL.txt)).

`build\opws_tests.exe --unit` covers:
- the signature scanner and the limiter math;
- the percentile spin: histogram, warm-up, 10 s window, rare spikes, hitches, panic hold, low FPS, and a model of the
  limiter with the variable step (late frames compensate and game time follows real time);
- the variable step: at the cap, below it, limits, hitches and a simulated town sequence whose game time must follow
  real time within 1%;
- the model of the game's aspect filter, checked on all ~126 million monitor sizes from 640x480 to 16384x16384;
- the Windows DirectX preferences, the diagnostic warnings and the joystick filter;
- the ini parser, key names and clash rules, and the shipped `dist/OPWSFix.ini` (no warnings, values equal to the
  code defaults, version in the header);
- the mouse camera math and the HUD state export.

`build\opws_tests.exe --exe "<game folder>\OPWS.exe"` checks the installed exe:
- each signature matches exactly once, at the documented RVA;
- the expected bytes and values are there (`60.0f`, `0.5625/0.625/0.75`, `int3` padding);
- the limiter has exactly 2 vtable references and uses `Engine+0x88`;
- the frame step reads `Engine+0x28` exactly 3 times;
- the original limiter's carry of up to 4 ms (`mov eax,4000; cmp; cmovl`), which the mod's limiter reproduces.

The ctest run uses the exe named by `OPWS_GAME_EXE` (an environment variable read by `build.cmd`, or the CMake cache
variable of the same name). It reports this test as skipped (not failed) when `OPWS_GAME_EXE` is not set or the file
does not exist. Run it after any game update:
```
set "OPWS_GAME_EXE=D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER\OPWS.exe"
build.cmd
```

## Open items

- 21:9 polish (effects, FMV): not done.
- Mouse input through Raw Input instead of the game's cursor: not done.
