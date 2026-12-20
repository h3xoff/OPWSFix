#pragma once
// Tiny thread-safe file logger. Every line is one WriteFile call, so a crash still leaves a complete log. Open keeps
// the previous session's log as <name>.prev<ext> (a crash report survives a relaunch).
#include <string>

namespace opws::log {

bool Open(const std::wstring& path);
void Write(const char* fmt, ...);
// For DLL_PROCESS_DETACH: never waits for the lock (a thread killed by ExitProcess may have died holding it); writes
// without it when it is taken.
void WriteNoWait(const char* fmt, ...);

// "C:\x\OPWSFix.log" -> "C:\x\OPWSFix.prev.log"
std::wstring PreviousLogPath(const std::wstring& path);

}  // namespace opws::log

#define OPWS_LOG(...) ::opws::log::Write(__VA_ARGS__)
