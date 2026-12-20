@echo off
rem Configure + build (Release) + run offline tests, using VS 2022 Build Tools.
rem The signature test checks the game exe named by the OPWS_GAME_EXE environment variable, for example
rem   set "OPWS_GAME_EXE=D:\SteamLibrary\steamapps\common\ONE PIECE WORLD SEEKER\OPWS.exe"
rem   build.cmd
rem Without it (and without -DOPWS_GAME_EXE in an existing build folder) that test is reported as skipped.
setlocal
set "EXEARG="
if defined OPWS_GAME_EXE set EXEARG="-DOPWS_GAME_EXE:FILEPATH=%OPWS_GAME_EXE%"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VSDIR=%%i
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release %EXEARG% || exit /b 1
cmake --build "%~dp0build" || exit /b 1
ctest --test-dir "%~dp0build" --output-on-failure || exit /b 1
endlocal
