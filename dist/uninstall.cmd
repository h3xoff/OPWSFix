@echo off
rem Removes what install.cmd added to the game folder.
rem - scripts\OPWSFix.ini (your settings) is kept; delete it by hand if you want.
rem - winmm.dll (Ultimate ASI Loader) is removed only when no other ASI plugin (e.g. OPWSUpscale.asi) is left and it
rem   is the copy install.cmd ships; a loader you installed yourself is kept.
rem Usage: uninstall.cmd ["game folder"]
rem Without an argument it looks for OPWS.exe in the current folder, this script's folder, its parent folders and
rem the default Steam library. Started by a double click, the window waits for a key before it closes
rem (set OPWS_NOPAUSE=1 to skip that wait). An OPWSFix.asi left in the game folder, plugins\ or a subfolder of
rem scripts\ or plugins\ (a package unpacked there) is listed as still loaded and the script ends with an error code;
rem it is not deleted.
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

del /q "%GAME%\scripts\OPWSFix.asi" 2>nul
if exist "%GAME%\scripts\OPWSFix.asi" goto :in_use
for %%f in (OPWSFix.log OPWSFix.prev.log OPWSFix.ini.new) do del /q "%GAME%\scripts\%%f" 2>nul
echo scripts\OPWSFix.asi removed.
rem a package unpacked into the game folder, or into scripts\ or plugins\ or one of their subfolders (the ASI loader
rem searches those recursively), leaves a copy the loader still loads. scripts\OPWSFix.asi itself is deleted above.
set "LEFT="
if exist "%GAME%\OPWSFix.asi" call :report_left "%GAME%\OPWSFix.asi"
call :find_asi left "%GAME%\scripts"
call :find_asi left "%GAME%\plugins"
if defined LEFT (
  echo It is probably an unpacked release package: delete that OPWSFix.asi by hand ^(keep release packages in a
  echo folder of their own outside scripts\ and plugins\^).
)

if not exist "%GAME%\winmm.dll" goto :done
set "OTHER="
call :list_asi count
if defined OTHER (
  echo winmm.dll ^(Ultimate ASI Loader^) kept: other ASI plugins still need it:
  call :list_asi print
  echo Run this script again after you have removed them ^(for example with OPWSUpscale's uninstall.cmd^) to
  echo remove winmm.dll too.
  goto :done
)
if not exist "%~dp0winmm.dll" (
  echo winmm.dll kept: this folder has no winmm.dll to check that it is the copy install.cmd ships.
  goto :done
)
fc /b "%GAME%\winmm.dll" "%~dp0winmm.dll" >nul 2>&1 || (
  echo winmm.dll kept: it is not the copy install.cmd ships ^(another loader or another version^).
  goto :done
)
del /q "%GAME%\winmm.dll" 2>nul
if exist "%GAME%\winmm.dll" goto :in_use
echo winmm.dll ^(Ultimate ASI Loader^) removed.

:done
rmdir "%GAME%\scripts" 2>nul
if exist "%GAME%\scripts\OPWSFix.ini" echo Your settings were kept: "%GAME%\scripts\OPWSFix.ini" - delete it by hand if you want.
if defined LEFT (
  echo OPWSFix was removed from "%GAME%\scripts", but the copy listed above still loads.
  set "RC=1"
  goto :finish
)
echo OPWSFix removed from "%GAME%".
set "RC=0"
goto :finish

:not_found
echo ERROR: OPWS.exe was not found in the current folder, next to this script, in its parent folders or in the
echo default Steam library.
echo Copy this folder into the game folder as a subfolder and run uninstall.cmd again, drag the game folder onto uninstall.cmd,
echo or pass the game folder as the first argument, for example:
echo   uninstall.cmd "D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER"
goto :fail

:no_game
echo ERROR: OPWS.exe was not found in "%GAME%".
echo Pass the game folder as the first argument, for example:
echo   uninstall.cmd "D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER"
goto :fail

:in_use
echo ERROR: a file in "%GAME%" could not be deleted. Close the game and run this script again.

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

rem Lists one OPWSFix.asi the ASI loader still loads and sets LEFT.
:report_left
if not defined LEFT echo WARNING: the ASI loader still loads OPWSFix from:
set "LEFT=1"
echo   %~1
exit /b 0

rem The .asi files the ASI loader loads: the game folder, and scripts\ and plugins\ with their subfolders.
rem %1 = count (sets OTHER when there is one) or print (one line per file).
:list_asi
for %%f in ("%GAME%\*.asi") do call :asi_found %1 "%%~f"
call :find_asi %1 "%GAME%\scripts"
call :find_asi %1 "%GAME%\plugins"
exit /b 0

rem Searches folder %2 and its subfolders: %1 = left (each OPWSFix.asi goes to :report_left), else every .asi goes
rem to :asi_found. for /r needs the folder as a parameter: it does not expand a FOR variable there.
:find_asi
if not exist "%~2\" exit /b 0
if /i "%~1"=="left" goto :find_left
for /r "%~2" %%f in (*.asi) do call :asi_found %1 "%%~f"
exit /b 0
:find_left
for /r "%~2" %%f in (OPWSFix.asi) do if exist "%%~f" call :report_left "%%~f"
exit /b 0

:asi_found
if /i "%~1"=="print" goto :asi_print
set "OTHER=1"
exit /b 0
:asi_print
echo   %~2
exit /b 0
