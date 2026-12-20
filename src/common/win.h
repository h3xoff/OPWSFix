#pragma once
// Small Win32 helpers.
#include <windows.h>

#include <string>

namespace opws {

// Directory (with trailing separator) of the given module.
std::wstring ModuleDir(HMODULE module);

// True if the path names an existing file or directory.
bool FileExists(const std::wstring& path);

}  // namespace opws
