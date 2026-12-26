#include "config.h"

#include <windows.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <set>

#include "aspect.h"
#include "timing.h"

namespace opwsfix {

namespace {

constexpr const wchar_t* kMissing = L"\x01missing\x01";  // GetPrivateProfileString default: the key is absent

struct NamedKey {
    const wchar_t* name;  // canonical spelling
    int vk;
};
constexpr NamedKey kNamedKeys[] = {
    {L"Home", VK_HOME},       {L"End", VK_END},     {L"Insert", VK_INSERT}, {L"Delete", VK_DELETE},
    {L"PageUp", VK_PRIOR},    {L"PageDown", VK_NEXT}, {L"Pause", VK_PAUSE},  {L"ScrollLock", VK_SCROLL},
};
constexpr const char* kKeyHelp =
    "none, F1-F24, Home, End, Insert, Delete, PageUp, PageDown, Pause, ScrollLock, A-Z, 0-9, Numpad0-Numpad9 or "
    "0x01-0xFE";

std::string Fmt(const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return buf;
}

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring Upper(std::wstring s) {
    for (wchar_t& ch : s) ch = static_cast<wchar_t>(std::towupper(ch));
    return s;
}

std::wstring Trim(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::iswspace(s[b])) ++b;
    while (e > b && std::iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

// s[from..] is non-empty and made only of decimal (or hex) digits.
bool AllDigits(const std::wstring& s, size_t from, bool hex) {
    if (from >= s.size()) return false;
    for (size_t i = from; i < s.size(); ++i)
        if (!(hex ? std::iswxdigit(s[i]) : std::iswdigit(s[i]))) return false;
    return true;
}

// Reads typed values, records every key it was asked for (to find unknown ones) and turns every unusable value into
// one warning line.
class IniReader {
public:
    IniReader(const std::wstring& path, std::vector<std::string>* warnings) : path_(path), warnings_(warnings) {}

    // The value as written, or nullopt when the key is absent.
    std::optional<std::wstring> Raw(const wchar_t* sec, const wchar_t* key) {
        sections_.insert(Upper(sec));
        keys_.insert(Upper(std::wstring(sec) + L"\n" + key));
        wchar_t buf[512];
        GetPrivateProfileStringW(sec, key, kMissing, buf, static_cast<DWORD>(std::size(buf)), path_.c_str());
        if (std::wcscmp(buf, kMissing) == 0) return std::nullopt;
        return std::wstring(buf);
    }

    void Warn(const wchar_t* sec, const wchar_t* key, const std::wstring& raw, const std::string& what) {
        if (warnings_)
            warnings_->push_back(
                Fmt("OPWSFix.ini [%ls] %ls=%s: %s", sec, key, Utf8(CleanValue(raw)).c_str(), what.c_str()));
    }

    bool Bool(const wchar_t* sec, const wchar_t* key, bool def) {
        const auto raw = Raw(sec, key);
        if (!raw || CleanValue(*raw).empty()) return def;
        if (const auto v = ParseBool(*raw)) return *v;
        Warn(sec, key, *raw, Fmt("not 1/0, true/false, yes/no or on/off - using %d", def ? 1 : 0));
        return def;
    }

    int Int(const wchar_t* sec, const wchar_t* key, int def, int lo, int hi) {
        const auto raw = Raw(sec, key);
        if (!raw || CleanValue(*raw).empty()) return def;
        const auto v = ParseInt(*raw);
        if (!v) {
            Warn(sec, key, *raw, Fmt("not a whole number - using %d", def));
            return def;
        }
        if (*v < lo || *v > hi) {
            const int c = *v < lo ? lo : hi;
            Warn(sec, key, *raw, Fmt("outside %d to %d - using %d", lo, hi, c));
            return c;
        }
        return static_cast<int>(*v);
    }

    float Float(const wchar_t* sec, const wchar_t* key, float def, float lo, float hi) {
        const auto raw = Raw(sec, key);
        if (!raw || CleanValue(*raw).empty()) return def;
        const auto v = ParseFloat(*raw);
        if (!v) {
            Warn(sec, key, *raw, Fmt("not a number - using %g", def));
            return def;
        }
        if (*v < lo || *v > hi) {
            const float c = *v < lo ? lo : hi;
            Warn(sec, key, *raw, Fmt("outside %g to %g - using %g", lo, hi, c));
            return c;
        }
        return *v;
    }

    // An empty value means none (unbound); an unknown name keeps the default.
    int Key(const wchar_t* sec, const wchar_t* key, int def) {
        const auto raw = Raw(sec, key);
        if (!raw) return def;
        if (const auto v = ParseKey(*raw)) return *v;
        Warn(sec, key, *raw, Fmt("not a key name (%s) - using %s", kKeyHelp, KeyName(def).c_str()));
        return def;
    }

    // Sections and keys in the file that nothing asked for (typos, keys of another mod's ini).
    void WarnUnknown() {
        if (!warnings_) return;
        std::vector<wchar_t> names(8192);
        GetPrivateProfileSectionNamesW(names.data(), static_cast<DWORD>(names.size()), path_.c_str());
        std::vector<wchar_t> body(32768);
        for (const wchar_t* sec = names.data(); *sec; sec += std::wcslen(sec) + 1) {
            if (!sections_.count(Upper(sec))) {
                warnings_->push_back(Fmt("OPWSFix.ini: unknown section [%ls] - ignored", sec));
                continue;
            }
            body.assign(body.size(), L'\0');
            GetPrivateProfileSectionW(sec, body.data(), static_cast<DWORD>(body.size()), path_.c_str());
            for (const wchar_t* line = body.data(); *line; line += std::wcslen(line) + 1) {
                const std::wstring t = Trim(line);
                if (t.empty() || t[0] == L';' || t[0] == L'#') continue;
                const std::wstring key = Trim(t.substr(0, t.find(L'=')));
                if (!keys_.count(Upper(std::wstring(sec) + L"\n" + key)))
                    warnings_->push_back(Fmt("OPWSFix.ini [%ls] %ls: unknown key - ignored", sec, key.c_str()));
            }
        }
    }

private:
    std::wstring path_;
    std::vector<std::string>* warnings_;
    std::set<std::wstring> sections_, keys_;  // upper case
};

}  // namespace

std::wstring CleanValue(const std::wstring& raw) {
    const size_t cut = raw.find_first_of(L";#");
    return Trim(cut == std::wstring::npos ? raw : raw.substr(0, cut));
}

std::optional<bool> ParseBool(const std::wstring& text) {
    const std::wstring t = Upper(CleanValue(text));
    if (t == L"1" || t == L"TRUE" || t == L"YES" || t == L"ON") return true;
    if (t == L"0" || t == L"FALSE" || t == L"NO" || t == L"OFF") return false;
    return std::nullopt;
}

std::optional<long> ParseInt(const std::wstring& text) {
    const std::wstring t = CleanValue(text);
    if (t.empty()) return std::nullopt;
    wchar_t* end = nullptr;
    const long v = std::wcstol(t.c_str(), &end, 10);
    if (end == t.c_str() || *end != 0) return std::nullopt;
    return v;
}

std::optional<float> ParseFloat(const std::wstring& text) {
    std::wstring t = CleanValue(text);
    if (t.empty()) return std::nullopt;
    for (wchar_t& ch : t)
        if (ch == L',') ch = L'.';  // decimal comma
    wchar_t* end = nullptr;
    const float v = std::wcstof(t.c_str(), &end);
    if (end == t.c_str() || *end != 0 || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<int> ParseKey(const std::wstring& text) {
    const std::wstring t = Upper(CleanValue(text));
    if (t.empty() || t == L"NONE") return 0;
    if (t.size() == 1) {  // VK_A..VK_Z and VK_0..VK_9 are the ASCII codes
        if ((t[0] >= L'A' && t[0] <= L'Z') || (t[0] >= L'0' && t[0] <= L'9')) return static_cast<int>(t[0]);
        return std::nullopt;
    }
    for (const auto& k : kNamedKeys)
        if (t == Upper(k.name)) return k.vk;
    if (t[0] == L'F' && t.size() <= 3 && AllDigits(t, 1, false)) {
        const int n = std::stoi(t.substr(1));
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
        return std::nullopt;
    }
    if (t.size() == 7 && t.compare(0, 6, L"NUMPAD") == 0 && std::iswdigit(t[6])) return VK_NUMPAD0 + (t[6] - L'0');
    if (t.size() > 2 && t.size() <= 6 && t[0] == L'0' && t[1] == L'X' && AllDigits(t, 2, true)) {
        const long n = std::wcstol(t.c_str() + 2, nullptr, 16);
        if (n >= 0x01 && n <= 0xFE) return static_cast<int>(n);
    }
    return std::nullopt;
}

void FormatKeyName(int vk, char* buf, size_t size) {
    if (!buf || !size) return;
    if (vk == 0) {
        std::snprintf(buf, size, "none");
    } else if (vk >= VK_F1 && vk <= VK_F24) {
        std::snprintf(buf, size, "F%d", vk - VK_F1 + 1);
    } else if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        std::snprintf(buf, size, "%c", static_cast<char>(vk));
    } else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        std::snprintf(buf, size, "Numpad%d", vk - VK_NUMPAD0);
    } else {
        std::snprintf(buf, size, "0x%02X", static_cast<unsigned>(vk));
        for (const auto& k : kNamedKeys) {
            if (k.vk != vk) continue;
            size_t i = 0;
            for (; k.name[i] && i + 1 < size; ++i) buf[i] = static_cast<char>(k.name[i]);  // ASCII names
            buf[i] = '\0';
            break;
        }
    }
}

std::string KeyName(int vk) {
    char buf[kKeyNameSize];
    FormatKeyName(vk, buf, sizeof(buf));
    return buf;
}

void DropKeyClashes(const std::vector<HotkeyRef>& keys, std::vector<std::string>* warnings) {
    for (size_t i = 0; i < keys.size(); ++i) {
        const int vk = *keys[i].vk;
        if (!vk) continue;
        for (size_t j = 0; j < i; ++j) {
            if (*keys[j].vk != vk) continue;
            if (warnings)
                warnings->push_back(Fmt("OPWSFix.ini %s=%s: the same key as %s - %s unbound (one key must not switch "
                                        "two features)",
                                        keys[i].name, KeyName(vk).c_str(), keys[j].name, keys[i].name));
            *keys[i].vk = 0;
            break;
        }
    }
}

std::vector<std::string> OtherModKeyClashes(const Config& c, const std::wstring& upscaleIni) {
    struct OtherKey {
        const wchar_t* sec;
        const wchar_t* key;
        const wchar_t* def;
    };
    static constexpr OtherKey kUpscaleKeys[] = {
        {L"Upscaler", L"ToggleKey", L"F10"},      {L"Upscaler", L"ModeKey", L"F11"},
        {L"HUD", L"ShowKey", L"Home"},            {L"GpuQueue", L"ToggleKey", L"none"},
        {L"CPU", L"ToggleKey", L"none"},          {L"Diagnostics", L"ExperimentABKey", L"none"},
        {L"Diagnostics", L"ExperimentToggleKey", L"none"}, {L"Diagnostics", L"ABTestKey", L"none"},
        {L"Validation", L"ValidateKey", L"none"},
    };
    const std::pair<const char*, int> mine[] = {
        {"[Framerate] ToggleKey", c.toggleVk},
        {"[Mouse] ToggleKey", c.mouseToggleVk},
        {"[Framerate] SpinToggleKey", c.spinToggleVk},
        {"[Diagnostics] UIDumpKey", c.uiDumpVk},
    };
    std::vector<std::string> out;
    for (const auto& k : kUpscaleKeys) {
        wchar_t buf[256];
        GetPrivateProfileStringW(k.sec, k.key, k.def, buf, static_cast<DWORD>(std::size(buf)), upscaleIni.c_str());
        const int vk = ParseKey(buf).value_or(ParseKey(k.def).value_or(0));
        if (!vk) continue;
        for (const auto& [name, myVk] : mine)
            if (myVk == vk)
                out.push_back(Fmt("OPWSFix.ini %s=%s is also OPWSUpscale's [%ls] %ls: one press switches both - "
                                  "change one of them",
                                  name, KeyName(vk).c_str(), k.sec, k.key));
    }
    return out;
}

Config LoadConfig(const std::wstring& ini, std::vector<std::string>* warnings) {
    Config c;
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (warnings)
            warnings->push_back(Fmt("OPWSFix.ini not found at %s - using the built-in defaults (the same as the "
                                    "shipped OPWSFix.ini)",
                                    Utf8(ini).c_str()));
        return c;
    }
    IniReader r(ini, warnings);
    c.fpsEnabled = r.Bool(L"Framerate", L"Enabled", c.fpsEnabled);
    // TargetFPS: 0 = auto, otherwise [30, 500]
    if (const auto raw = r.Raw(L"Framerate", L"TargetFPS"); raw && !CleanValue(*raw).empty()) {
        const auto v = ParseFloat(*raw);
        if (!v || *v < 0.f) {
            r.Warn(L"Framerate", L"TargetFPS", *raw, "not 0 (auto) or a frame rate - using 0 (auto)");
        } else {
            c.targetFps = SanitizeTargetFps(*v);
            if (c.targetFps != *v)
                r.Warn(L"Framerate", L"TargetFPS", *raw, Fmt("outside 30 to 500 - using %g", c.targetFps));
        }
    }
    c.preciseLimiter = r.Bool(L"Framerate", L"PreciseLimiter", c.preciseLimiter);
    c.spinUs = r.Int(L"Framerate", L"SpinMicroseconds", c.spinUs, 0, 4000);
    c.adaptiveSpin = r.Bool(L"Framerate", L"AdaptiveSpin", c.adaptiveSpin);
    c.spinPermille = SanitizeSpinPermille(
        r.Float(L"Framerate", L"SpinPercentile", c.spinPermille / 10.f, kMinSpinPermille / 10.f, 100.f));
    c.spinToggleVk = r.Key(L"Framerate", L"SpinToggleKey", c.spinToggleVk);
    c.variableTimestep = r.Bool(L"Framerate", L"VariableTimestep", c.variableTimestep);
    c.maxDtMs = r.Float(L"Framerate", L"MaxDtMs", c.maxDtMs, 16.7f, 33.f);  // 33: cutscene-safe (timing.h)
    c.hitchMs = r.Int(L"Framerate", L"HitchMs", c.hitchMs, 50, 2000);
    c.toggleVk = r.Key(L"Framerate", L"ToggleKey", c.toggleVk);

    c.dpiAware = r.Bool(L"Display", L"DpiAware", c.dpiAware);
    c.monitorAspect = r.Bool(L"Display", L"MonitorAspect", c.monitorAspect);
    if (const auto raw = r.Raw(L"Display", L"AspectFrom")) {
        const std::wstring t = CleanValue(*raw);
        if (!t.empty() && Upper(t) != L"AUTO") {
            if (const auto res = ParseResolution(t.c_str())) {
                c.aspectW = res->first;
                c.aspectH = res->second;
            } else {
                r.Warn(L"Display", L"AspectFrom", *raw, "not auto or a resolution such as 3440x1440 - using auto");
            }
        }
    }
    c.wideUi = r.Bool(L"Display", L"WideUI", c.wideUi);
    c.uiMaxAspect = r.Float(L"Display", L"UIMaxAspect", c.uiMaxAspect, 0.f, 10.f);
    if (c.uiMaxAspect > 0.f && c.uiMaxAspect <= 16.f / 9.f) {
        r.Warn(L"Display", L"UIMaxAspect", r.Raw(L"Display", L"UIMaxAspect").value_or(L""),
               "a cap at or below 16:9 (1.78) would never widen the UI (use WideUI=0 for that) - using 0 (no cap)");
        c.uiMaxAspect = 0.f;
    }
    c.movieFill = r.Bool(L"Display", L"MovieFill", c.movieFill);
    if (const auto raw = r.Raw(L"Display", L"BackgroundFill")) {
        const std::wstring t = Upper(CleanValue(*raw));
        if (t == L"SLICE") c.bgFill = BgFill::Slice;
        else if (t == L"STRETCH") c.bgFill = BgFill::Stretch;
        else if (t == L"COVER") c.bgFill = BgFill::Cover;
        else if (t == L"OFF" || t == L"0") c.bgFill = BgFill::Off;
        else r.Warn(L"Display", L"BackgroundFill", *raw, "not slice, stretch, cover or off - using slice");
    }

    c.joystickGuard = r.Bool(L"Input", L"JoystickGuard", c.joystickGuard);

    c.directMouse = r.Bool(L"Mouse", L"DirectCamera", c.directMouse);
    c.mouseSensitivity = r.Float(L"Mouse", L"Sensitivity", c.mouseSensitivity, 0.05f, 10.f);
    c.mouseVerticalScale = r.Float(L"Mouse", L"VerticalScale", c.mouseVerticalScale, 0.25f, 4.f);
    c.mouseSnipeScale = r.Float(L"Mouse", L"AimingScale", c.mouseSnipeScale, 0.1f, 4.f);
    c.mouseUseGameSens = r.Bool(L"Mouse", L"UseGameSensitivity", c.mouseUseGameSens);
    c.mouseToggleVk = r.Key(L"Mouse", L"ToggleKey", c.mouseToggleVk);

    c.perfLog = r.Bool(L"Diagnostics", L"PerfLog", c.perfLog);
    c.uiDumpVk = r.Key(L"Diagnostics", L"UIDumpKey", c.uiDumpVk);

    r.WarnUnknown();
    DropKeyClashes({{"[Framerate] ToggleKey", &c.toggleVk},
                    {"[Mouse] ToggleKey", &c.mouseToggleVk},
                    {"[Framerate] SpinToggleKey", &c.spinToggleVk},
                    {"[Diagnostics] UIDumpKey", &c.uiDumpVk}},
                   warnings);
    return c;
}

}  // namespace opwsfix
