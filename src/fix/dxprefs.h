#pragma once
// Windows per-app graphics preferences (Settings > System > Display > Graphics), stored as
// "Key=Value;Key=Value;" strings under HKCU\Software\Microsoft\DirectX\UserGpuPreferences: one value named
// after the exe's full path, and the global "DirectXUserGlobalSettings". The per-app value wins.
#include <optional>
#include <string>

namespace opwsfix {

// Value of `key` (e.g. L"SwapEffectUpgradeEnable") in a preference string: true for "1", false for "0",
// nullopt when the key is absent or has another value.
std::optional<bool> ParseDxPref(const std::wstring& prefs, const wchar_t* key);

// Effective setting: the per-app string decides when it has the key, else the global one, else nullopt
// (Windows default).
std::optional<bool> EffectiveDxPref(const std::wstring& perApp, const std::wstring& global, const wchar_t* key);

}  // namespace opwsfix
