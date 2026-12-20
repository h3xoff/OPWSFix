@echo off
rem Builds OPWSFix and makes the release package:
rem   1. checks dist\winmm.dll (Ultimate ASI Loader v10.0.4 x64, not in the repository: see dist\README_UAL.txt)
rem      against the SHA-256 in dist\README_UAL.txt;
rem   2. runs build.cmd (configure, Release build, tests) and stops if it fails;
rem   3. copies the package files to build\package\OPWSFix-<version>\ (the version comes from src\fix\version.h);
rem   4. zips that folder to build\package\OPWSFix-<version>.zip and prints the zip's SHA-256.
rem Set OPWS_GAME_EXE first to run the signature test against the game exe (see build.cmd).
setlocal
set "ROOT=%~dp0"
set "VERSION="
for /f "tokens=3" %%v in ('findstr /b /c:"#define OPWSFIX_VERSION_STR " "%ROOT%src\fix\version.h"') do set "VERSION=%%~v"
if not defined VERSION goto :no_version
set "NAME=OPWSFix-%VERSION%"
set "OUT=%ROOT%build\package"
set "PKG=%OUT%\%NAME%"
set "ZIP=%OUT%\%NAME%.zip"
set "UAL=%ROOT%dist\winmm.dll"
set "UAL_README=%ROOT%dist\README_UAL.txt"

rem PowerShell 7 (pwsh) when installed: its Compress-Archive writes '/' separators in the zip
set "PS=powershell"
where pwsh >nul 2>&1 && set "PS=pwsh"

if not exist "%UAL%" goto :no_loader
%PS% -NoProfile -ExecutionPolicy Bypass -Command "$m = Select-String -LiteralPath $env:UAL_README -Pattern 'SHA-256 ([0-9a-fA-F]{64})'; if (-not $m) { exit 2 }; $want = $m.Matches[0].Groups[1].Value.ToLower(); $have = (Get-FileHash -Algorithm SHA256 -LiteralPath $env:UAL).Hash.ToLower(); if ($want -ne $have) { Write-Host ('dist\winmm.dll SHA-256 ' + $have + ', expected ' + $want); exit 1 }"
if errorlevel 1 goto :bad_loader

call "%ROOT%build.cmd" || goto :build_failed

if exist "%PKG%" rmdir /s /q "%PKG%"
if exist "%PKG%" goto :clean_failed
if exist "%ZIP%" del /q "%ZIP%"
if exist "%ZIP%" goto :clean_failed
mkdir "%PKG%" || goto :copy_failed
for %%f in ("build\OPWSFix.asi" "dist\OPWSFix.ini" "dist\install.cmd" "dist\uninstall.cmd" "dist\README.txt") do (
  copy /y "%ROOT%%%~f" "%PKG%\" >nul || goto :copy_failed
)
for %%f in ("dist\winmm.dll" "dist\LICENSE_UAL.txt" "dist\README_UAL.txt" "LICENSE" "THIRD_PARTY.md") do (
  copy /y "%ROOT%%%~f" "%PKG%\" >nul || goto :copy_failed
)

%PS% -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference = 'Stop'; Compress-Archive -LiteralPath $env:PKG -DestinationPath $env:ZIP -CompressionLevel Optimal"
if errorlevel 1 goto :zip_failed
if not exist "%ZIP%" goto :zip_failed
echo.
echo Package: "%ZIP%"
%PS% -NoProfile -ExecutionPolicy Bypass -Command "Write-Host ('SHA-256: ' + (Get-FileHash -Algorithm SHA256 -LiteralPath $env:ZIP).Hash.ToLower())"
exit /b 0

:no_version
echo ERROR: OPWSFIX_VERSION_STR was not found in src\fix\version.h.
exit /b 1

:no_loader
echo ERROR: dist\winmm.dll is missing. It is not in the repository: download Ultimate ASI Loader v10.0.4 x64 from
echo   https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/tag/v10.0.4
echo rename its dinput8.dll to winmm.dll and put it in dist\ ^(see dist\README_UAL.txt^).
exit /b 1

:bad_loader
echo ERROR: dist\winmm.dll is not the Ultimate ASI Loader v10.0.4 x64 file listed in dist\README_UAL.txt.
exit /b 1

:build_failed
echo ERROR: the build or the tests failed - no package was made.
exit /b 1

:clean_failed
echo ERROR: could not remove the previous package in "%OUT%". Close any program that uses it and try again.
exit /b 1

:copy_failed
echo ERROR: copying the package files to "%PKG%" failed.
exit /b 1

:zip_failed
echo ERROR: creating "%ZIP%" failed.
exit /b 1
