@echo off
rem Installs OPWSFix into the game folder. No game file is changed: it adds winmm.dll (Ultimate ASI Loader) when
rem the folder has none, scripts\OPWSFix.asi and scripts\OPWSFix.ini.
rem Usage: install.cmd ["game folder"]
rem Without an argument it looks for OPWS.exe in the current folder, this script's folder, its parent folders and
rem the default Steam library. Started by a double click, the window waits for a key before it closes
rem (set OPWS_NOPAUSE=1 to skip that wait). Keep the package in a folder of its own: it refuses to run from the game
rem folder, or from scripts\, plugins\ or any of their subfolders, where the ASI loader would load the package's own
rem OPWSFix.asi too.
setlocal
set "GAME=%~1"
if defined GAME goto :have_game
for %%d in ("%CD%" "%~dp0." "%~dp0.." "%~dp0..\.." "%ProgramFiles(x86)%\Steam\steamapps\common\ONE PIECE WORLD SEEKER") do (
  if not defined GAME if exist "%%~fd\OPWS.exe" set "GAME=%%~fd"
)
if not defined GAME goto :not_found
:have_game
for %%g in ("%GAME%\.") do set "GAME=%%~fg"
if "%GAME:~-1%"=="\" set "GAME=%GAME:~0,-1%"
if not exist "%GAME%\OPWS.exe" goto :no_game

rem the ASI loader loads every .asi in the game folder, and in scripts\ and plugins\ with their subfolders
rem (LoadRecursively=1 by default): a package unpacked into one of them would load its own OPWSFix.asi next to the
rem installed one. Walk up from the package folder to check every parent folder.
for %%p in ("%~dp0.") do set "PKG=%%~fp"
if /i "%PKG%"=="%GAME%" goto :pkg_in_game
set "DIR=%PKG%"
:pkg_parent
if /i "%DIR%"=="%GAME%\scripts" goto :pkg_in_game
if /i "%DIR%"=="%GAME%\plugins" goto :pkg_in_game
for %%p in ("%DIR%\..") do set "UP=%%~fp"
if /i "%UP%"=="%DIR%" goto :pkg_checked
set "DIR=%UP%"
goto :pkg_parent
:pkg_checked

rem the .asi of a release package sits next to this script; in the source tree it is in ..\build
set "ASI=%~dp0OPWSFix.asi"
if not exist "%ASI%" set "ASI=%~dp0..\build\OPWSFix.asi"
if not exist "%ASI%" goto :no_asi

if exist "%GAME%\winmm.dll" (
  echo winmm.dll is already in the game folder - kept ^(it must be the Ultimate ASI Loader^).
) else (
  if not exist "%~dp0winmm.dll" goto :no_loader
  copy /y "%~dp0winmm.dll" "%GAME%\winmm.dll" >nul || goto :copy_failed
  echo Installed winmm.dll ^(Ultimate ASI Loader^).
)
if not exist "%GAME%\scripts" mkdir "%GAME%\scripts" || goto :copy_failed
copy /y "%ASI%" "%GAME%\scripts\OPWSFix.asi" >nul || goto :copy_failed
if not exist "%GAME%\scripts\OPWSFix.ini" (
  copy /y "%~dp0OPWSFix.ini" "%GAME%\scripts\OPWSFix.ini" >nul || goto :copy_failed
  goto :installed
)
rem keep the user's settings; offer the new defaults next to them when they differ
fc /b "%~dp0OPWSFix.ini" "%GAME%\scripts\OPWSFix.ini" >nul 2>&1 && (
  del /q "%GAME%\scripts\OPWSFix.ini.new" 2>nul
  goto :installed
)
copy /y "%~dp0OPWSFix.ini" "%GAME%\scripts\OPWSFix.ini.new" >nul || goto :copy_failed
echo Your scripts\OPWSFix.ini was kept. The shipped settings of this version are in scripts\OPWSFix.ini.new:
echo compare the two files and copy over what you want.

:installed
echo OPWSFix installed in "%GAME%".
echo Settings: "%GAME%\scripts\OPWSFix.ini"
echo Log:      "%GAME%\scripts\OPWSFix.log"
set "RC=0"
goto :finish

:not_found
echo ERROR: OPWS.exe was not found in the current folder, next to this script, in its parent folders or in the
echo default Steam library.
echo Copy this folder into the game folder as a subfolder and run install.cmd again, drag the game folder onto install.cmd,
echo or pass the game folder as the first argument, for example:
echo   install.cmd "D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER"
goto :fail

:no_game
echo ERROR: OPWS.exe was not found in "%GAME%".
echo Pass the game folder as the first argument, for example:
echo   install.cmd "D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER"
goto :fail

:pkg_in_game
echo ERROR: this package is in "%PKG%", a folder the ASI loader loads plugins from ^(the game folder, or
echo scripts\ or plugins\ or one of their subfolders^). Its own OPWSFix.asi would load next to the installed one.
echo Move all the files of the package ^(install.cmd, OPWSFix.asi, winmm.dll and the others that came with them^)
echo into a folder of their own outside scripts\ and plugins\, for example "%GAME%\OPWSFix-package", and run
echo install.cmd from there.
goto :fail

:no_asi
echo ERROR: OPWSFix.asi was not found next to this script or in ..\build. Build it first with build.cmd.
goto :fail

:no_loader
echo ERROR: the game folder has no winmm.dll and this folder has no copy of it either.
echo winmm.dll is the Ultimate ASI Loader, which loads OPWSFix.asi into the game. To get it:
echo   1. download Ultimate ASI Loader v10.0.4 x64 from
echo      https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/tag/v10.0.4
echo   2. rename its dinput8.dll to winmm.dll and put it next to this script ^(see README_UAL.txt^),
echo   3. run this script again.
goto :fail

:copy_failed
echo ERROR: copying into "%GAME%" failed. Close the game and check that the folder is writable.

:fail
set "RC=1"
:finish
if not defined OPWS_NOPAUSE call :pause_if_double_clicked
exit /b %RC%

rem A double click runs "cmd.exe /c script": wait for a key so the messages can be read before the window closes.
rem An interactive console (cmd.exe without /c) keeps its window and does not wait.
:pause_if_double_clicked
setlocal EnableDelayedExpansion
set "CMDLINE=!CMDCMDLINE!"
if /i not "!CMDLINE:/c =!"=="!CMDLINE!" (
  echo.
  pause
)
endlocal
exit /b 0
