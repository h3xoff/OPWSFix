OPWSFix - ONE PIECE WORLD SEEKER: high frame rate, ultrawide and higher resolutions, direct mouse camera
========================================================================================================

Full documentation, screenshots and troubleshooting:
  https://github.com/h3xoff/OPWSFix

Requirements: ONE PIECE WORLD SEEKER (Steam version) on 64-bit Windows 10 or 11.
The Ultimate ASI Loader (winmm.dll, MIT licence) is included.


INSTALL
-------
1. Close the game.
2. Keep these files together in a folder of their own (for example a folder in Downloads or
   <game folder>\OPWSFix-package). Not in the game folder itself, and not in its scripts\ or plugins\ folders.
3. Double-click install.cmd. It finds the game in the default Steam library, or in the folder above this one.
   If it does not find it, drag the game folder onto install.cmd, or run:
     install.cmd "D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER"
4. In the game options choose the 60 FPS frame rate (it becomes the mod's cap, which by default follows your
   monitor's refresh rate), your monitor's resolution and borderless window mode, then restart the game.

install.cmd adds winmm.dll (only when the game folder has none), scripts\OPWSFix.asi and scripts\OPWSFix.ini.
No game file is changed. On an upgrade your OPWSFix.ini is kept and the new defaults go to OPWSFix.ini.new.


UNINSTALL
---------
Run uninstall.cmd the same way. It removes scripts\OPWSFix.asi and its logs, and winmm.dll when no other ASI
mod needs it and it is the copy this package installed. Your scripts\OPWSFix.ini is kept.
With OPWSUpscale installed too: uninstall OPWSUpscale first, then OPWSFix.


HOTKEYS (in game, the game window must have the focus)
------------------------------------------------------
F7    Variable timestep on/off (normal game speed when the PC cannot hold the frame cap)
F4    Direct mouse camera <-> the game's original mouse camera
With the companion mod OPWSUpscale installed, Home shows a panel with all the hotkeys and their state.


WIDE UI (screens wider than 16:9)
---------------------------------
At a resolution wider than 16:9 (for example 3440x1440, borderless), the HUD, menus and title screen use the whole
width: elements anchored to the screen edges (map, health, button prompts) sit at the real edges. The framed menu
backgrounds keep their ornaments in shape at the screen edges. Settings in the [Display] section of OPWSFix.ini:
  WideUI=0              the game's centred 16:9 UI
  UIMaxAspect=2.39      widest UI aspect ratio (0 = the screen's own, the default)
  BackgroundFill=...    slice (default), stretch, cover or off
  MovieFill=1           story and title videos fill the width (top and bottom cut off)
If a HUD or menu element looks wrong, please report it with a UI dump: set UIDumpKey=F9 in the [Diagnostics]
section, start the game, open that screen and press F9 once. Then attach scripts\OPWSFix.log and a screenshot
to an issue at
  https://github.com/h3xoff/OPWSFix/issues


SETTINGS AND LOG
----------------
Settings: <game folder>\scripts\OPWSFix.ini (every key is explained in the file; changes apply at the next start)
Log:      <game folder>\scripts\OPWSFix.log (the previous session is in OPWSFix.prev.log)


LICENCE
-------
OPWSFix: MIT, see LICENSE. Ultimate ASI Loader: MIT, see LICENSE_UAL.txt and README_UAL.txt.
Third-party notice: THIRD_PARTY.md.
This is an unofficial mod, not affiliated with or endorsed by the rights holders of ONE PIECE WORLD SEEKER.
