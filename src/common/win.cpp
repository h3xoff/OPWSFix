#include "win.h"

#include <vector>

namespace opws {

namespace {
// Full path of a module (no MAX_PATH limit); empty on failure.
std::wstring ModulePath(HMODULE module) {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) return std::wstring(buf.data(), n);
        if (buf.size() >= 32768) return {};  // longest Windows path
        buf.resize(buf.size() * 2);          // truncated
    }
}
}  // namespace

std::wstring ModuleDir(HMODULE module) {
    std::wstring p = ModulePath(module);
    if (p.empty()) p = ModulePath(nullptr);  // the exe's folder rather than the current directory
    const size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : p.substr(0, slash + 1);
}

bool FileExists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

}  // namespace opws
