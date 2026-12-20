#include "dxprefs.h"

namespace opwsfix {

std::optional<bool> ParseDxPref(const std::wstring& prefs, const wchar_t* key) {
    const std::wstring k = std::wstring(key) + L"=";
    size_t pos = 0;
    while (pos < prefs.size()) {
        const size_t end = prefs.find(L';', pos);
        const std::wstring item = prefs.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
        if (item.compare(0, k.size(), k) == 0) {
            const std::wstring v = item.substr(k.size());
            if (v == L"1") return true;
            if (v == L"0") return false;
            return std::nullopt;
        }
        if (end == std::wstring::npos) break;
        pos = end + 1;
    }
    return std::nullopt;
}

std::optional<bool> EffectiveDxPref(const std::wstring& perApp, const std::wstring& global, const wchar_t* key) {
    if (auto v = ParseDxPref(perApp, key)) return v;
    return ParseDxPref(global, key);
}

}  // namespace opwsfix
