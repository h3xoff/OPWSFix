#include "crashlog.h"

#include <tlhelp32.h>

#include <atomic>
#include <cstdint>

#include "log.h"

namespace opwsfix {

namespace {

constexpr int kMaxReports = 3;      // unhandled exceptions (several threads can crash at once)
constexpr int kMaxFirstChance = 5;  // first-chance notes per session
std::atomic<int> g_reported{0};
std::atomic<int> g_firstChance{0};
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_prevFilter{nullptr};
HMODULE g_self = nullptr;
thread_local bool t_inHandler = false;  // a fault inside our own handlers is never reported (no re-entry)
thread_local bool t_expectFaults = false;

// Codes worth a first-chance note: they crash the process unless the code that raised them handles them.
bool IsFatalCode(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_STACK_OVERFLOW:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_IN_PAGE_ERROR:
        case 0xC0000374:  // STATUS_HEAP_CORRUPTION
        case 0xC0000409:  // STATUS_STACK_BUFFER_OVERRUN
            return true;
        default:
            return false;
    }
}

HMODULE ModuleAt(uint64_t addr) {
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(addr), &mod))
        return nullptr;
    return mod;
}

// "module+0xRVA" for an address, or "?" when it is not inside a loaded module.
void Describe(uint64_t addr, char* out, size_t n) {
    if (HMODULE mod = ModuleAt(addr)) {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(mod, path, MAX_PATH);
        const char* name = path;
        for (const char* p = path; *p; ++p)
            if (*p == '\\' || *p == '/') name = p + 1;
        _snprintf_s(out, n, _TRUNCATE, "%s+0x%llx", name,
                    static_cast<unsigned long long>(addr - reinterpret_cast<uint64_t>(mod)));
    } else {
        _snprintf_s(out, n, _TRUNCATE, "?");
    }
}

bool ReadQword(const uint64_t* p, uint64_t* out) {
    __try {
        *out = *p;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void Report(const EXCEPTION_POINTERS* ep) {
    const int n = g_reported.fetch_add(1);
    if (n >= kMaxReports) return;
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    const CONTEXT* c = ep->ContextRecord;
    char where[300];
    Describe(c->Rip, where, sizeof(where));
    OPWS_LOG("CRASH unhandled exception %#lx at %p (%s), thread %lu", code, reinterpret_cast<void*>(c->Rip), where,
             GetCurrentThreadId());
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        OPWS_LOG("CRASH   %s address %p", ep->ExceptionRecord->ExceptionInformation[0] ? "write to" : "read from",
                 reinterpret_cast<void*>(ep->ExceptionRecord->ExceptionInformation[1]));
    OPWS_LOG("CRASH   rax=%llx rbx=%llx rcx=%llx rdx=%llx rsi=%llx rdi=%llx", c->Rax, c->Rbx, c->Rcx, c->Rdx, c->Rsi,
             c->Rdi);
    OPWS_LOG("CRASH   r8=%llx r9=%llx r10=%llx r11=%llx rbp=%llx rsp=%llx", c->R8, c->R9, c->R10, c->R11, c->Rbp,
             c->Rsp);
    // Return-address candidates: stack qwords that point into a loaded module, within this thread's stack.
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    if (c->Rsp >= low && c->Rsp < high) {
        const auto* sp = reinterpret_cast<const uint64_t*>(c->Rsp);
        const uint64_t slots = (high - c->Rsp) / 8;
        int shown = 0;
        for (uint64_t i = 0; i < slots && i < 4096 && shown < 40; ++i) {
            uint64_t v = 0;
            if (!ReadQword(sp + i, &v)) break;
            char d[300];
            Describe(v, d, sizeof(d));
            if (d[0] == '?') continue;
            OPWS_LOG("CRASH   stack[%03llx] %s", static_cast<unsigned long long>(i * 8), d);
            ++shown;
        }
    } else {
        OPWS_LOG("CRASH   rsp is outside this thread's stack - no stack walk");
    }
    if (n == 0) {  // first report only: which DLLs are in the process (finds injected ones)
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
        if (snap != INVALID_HANDLE_VALUE) {
            MODULEENTRY32W me{};
            me.dwSize = sizeof(me);
            for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
                OPWS_LOG("CRASH   module %ls", me.szExePath);
            CloseHandle(snap);
        }
    }
}

// Top-level filter: runs only when no handler took the exception.
LONG WINAPI UnhandledFilter(EXCEPTION_POINTERS* ep) {
    if (t_inHandler) return EXCEPTION_CONTINUE_SEARCH;  // a fault in Report, or a filter we chained to called back
    t_inHandler = true;
    Report(ep);
    const LPTOP_LEVEL_EXCEPTION_FILTER prev = g_prevFilter.load();
    const LONG r = prev ? prev(ep) : EXCEPTION_CONTINUE_SEARCH;  // the game's CRT filter: terminate() for C++
    t_inHandler = false;
    return r;
}

// First chance: a short note, and the crash filter back on top in case this one goes unhandled.
LONG CALLBACK FirstChance(EXCEPTION_POINTERS* ep) {
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (!IsFatalCode(code) || t_inHandler || t_expectFaults) return EXCEPTION_CONTINUE_SEARCH;
    const uint64_t rip = ep->ContextRecord->Rip;
    t_inHandler = true;
    EnsureCrashFilter();  // also for the mod's own code: a real bug there must still reach UnhandledFilter
    const bool own = g_self && ModuleAt(rip) == g_self;  // no note: mostly the mod's own guarded reads
    if (!own && g_firstChance.fetch_add(1) < kMaxFirstChance) {
        char where[300];
        Describe(rip, where, sizeof(where));
        OPWS_LOG("exception %#lx at %p (%s), thread %lu - first chance: the code that raised it may still handle it "
                 "(CRASH lines follow if it does not)",
                 code, reinterpret_cast<void*>(rip), where, GetCurrentThreadId());
    }
    t_inHandler = false;
    return EXCEPTION_CONTINUE_SEARCH;  // the game (or Windows) still handles it as before
}

}  // namespace

void EnsureCrashFilter() {
    const LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(UnhandledFilter);
    if (prev != UnhandledFilter) g_prevFilter.store(prev);
}

void InstallCrashLog() {
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InstallCrashLog), &g_self);
    EnsureCrashFilter();
    if (AddVectoredExceptionHandler(1, FirstChance)) OPWS_LOG("crash log installed");
}

void ExpectFaultsOnThisThread(bool expect) { t_expectFaults = expect; }

void LogProcessExit(bool processTerminating) {
    // no lock: at ExitProcess every other thread is gone, possibly in the middle of a log line
    opws::log::WriteNoWait("process exit (%s)", processTerminating ? "ExitProcess/termination" : "FreeLibrary");
}

}  // namespace opwsfix
