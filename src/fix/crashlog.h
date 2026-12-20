#pragma once
// Crash/exit diagnostics.
//  * Unhandled exceptions (the process is going down): "CRASH" lines with the code, faulting module + RVA,
//    registers, return-address candidates found on the stack and, for the first report, the loaded modules. This
//    runs as the top-level unhandled-exception filter and chains to the previous one. The game's CRT replaces the
//    filter during its startup without chaining, so the filter is re-installed when needed (see crashlog.cpp).
//  * First-chance fatal exceptions outside the mod: one line each (at most a few per session), marked as first
//    chance - most are handled by the code that raised them.
//  * A note when the process exits.
#include <windows.h>

namespace opwsfix {

void InstallCrashLog();
// Puts the crash filter back on top if another module replaced it (call once the game has started).
void EnsureCrashFilter();
// The calling thread is about to make calls that may fault and are guarded by __try (probing a broken device):
// their exceptions are not reported.
void ExpectFaultsOnThisThread(bool expect);
void LogProcessExit(bool processTerminating);

}  // namespace opwsfix
