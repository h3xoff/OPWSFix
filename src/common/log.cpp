#include "log.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>

namespace opws::log {

namespace {

SRWLOCK g_lock = SRWLOCK_INIT;
std::atomic<DWORD> g_owner{0};  // thread inside the locked write: a fault there that logs must not self-deadlock
HANDLE g_file = INVALID_HANDLE_VALUE;

// "[hh:mm:ss.mmm] message\r\n"; returns the length.
DWORD FormatLine(char (&line)[2112], const char* fmt, va_list args) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    int n = std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] ", t.wHour, t.wMinute, t.wSecond,
                          t.wMilliseconds);
    if (n < 0) n = 0;
    const int room = static_cast<int>(sizeof(line)) - n - 2;
    int m = std::vsnprintf(line + n, static_cast<size_t>(room), fmt, args);
    if (m < 0) m = 0;
    if (m > room - 1) m = room - 1;  // truncated
    n += m;
    line[n++] = '\r';
    line[n++] = '\n';
    return static_cast<DWORD>(n);
}

void WriteRaw(const char* line, DWORD len) {
    DWORD written = 0;
    if (g_file != INVALID_HANDLE_VALUE) WriteFile(g_file, line, len, &written, nullptr);
}

}  // namespace

std::wstring PreviousLogPath(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return path + L".prev";
    return path.substr(0, dot) + L".prev" + path.substr(dot);
}

bool Open(const std::wstring& path) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_file == INVALID_HANDLE_VALUE) {
        MoveFileExW(path.c_str(), PreviousLogPath(path).c_str(), MOVEFILE_REPLACE_EXISTING);  // may not exist
        g_file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    const bool ok = g_file != INVALID_HANDLE_VALUE;
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

void Write(const char* fmt, ...) {
    char line[2112];
    va_list args;
    va_start(args, fmt);
    const DWORD len = FormatLine(line, fmt, args);
    va_end(args);

    const DWORD self = GetCurrentThreadId();
    if (g_owner.load(std::memory_order_relaxed) == self) {  // re-entered from a fault inside the write below
        WriteRaw(line, len);
        return;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_owner.store(self, std::memory_order_relaxed);
    WriteRaw(line, len);
    g_owner.store(0, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_lock);
}

void WriteNoWait(const char* fmt, ...) {
    char line[2112];
    va_list args;
    va_start(args, fmt);
    const DWORD len = FormatLine(line, fmt, args);
    va_end(args);
    if (TryAcquireSRWLockExclusive(&g_lock)) {
        WriteRaw(line, len);
        ReleaseSRWLockExclusive(&g_lock);
    } else {
        WriteRaw(line, len);
    }
}

}  // namespace opws::log
