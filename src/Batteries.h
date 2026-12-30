// What to show and where. Shared by the taskbar rings and the Quick Settings panel, so both always agree.
// Turns the reader's published text and the user's choices into a list of devices.
//
// The text is in the registry (kSnapshotKey, value Readings), so the panel inside Quick Settings can read it too:
//   <uptime in milliseconds> LF, then for each device: <kind> TAB <name> TAB <status> TAB <id> TAB <charging> LF
// Text older than ten seconds means that the reader has stopped. Kinds: M mouse, K keyboard, H headset, A AirPods, B other.
// The ID is a hash that survives renaming. Charging is a mix of L, R and C for AirPods, or + for anything else.
#pragma once
#include <windows.h>
#include <algorithm>
#include <optional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace batteries {

using std::wstring;
using std::wstring_view;

inline constexpr wchar_t kSnapshotKey[] = L"Software\\BattRing\\Session";
inline constexpr wchar_t kSettingsKey[] = L"Software\\BattRing\\Settings";

// ---------------------------------------------------------------- settings

enum Place : DWORD { OnTaskbar = 1, InPanel = 2, Both = 3 };

inline constexpr DWORD kMinSize = 80, kMaxSize = 110;

struct Settings {
    DWORD show = Both;
    bool rightSide = false;
    bool allScreens = true;
    bool showPercent = true;           // the text under the taskbar rings
    DWORD size = 100;                  // of the taskbar rings, in percent
    DWORD colour = 0;                  // index into rings::kColours
    DWORD lowLevel = 20;               // red at or below this
    bool lowAlert = true;
    bool moreReceivers = false;        // Logitech, Razer and SteelSeries
    bool checkUpdates = false;
    DWORD language = 0;                // 0 follows Windows, see Text.h
    std::map<wstring, wstring> hidden; // battery key -> its name then, for people who read the registry
    std::map<wstring, wstring> names;  // device key -> the user's own name
    std::vector<wstring> order;        // device keys, first one first
};

inline DWORD readDword(PCWSTR name, DWORD fallback) {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS
               ? value : fallback;
}

inline std::vector<wstring> readList(PCWSTR name) {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) || size > 65536) return {};
    std::vector<wchar_t> data(size / sizeof(wchar_t) + 2);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_MULTI_SZ, nullptr, data.data(), &size)) return {};
    std::vector<wstring> list;
    for (const wchar_t* p = data.data(); *p; p += wcslen(p) + 1) list.emplace_back(p);
    return list;
}

inline Settings loadSettings() {
    Settings s;
    const auto flag = [](PCWSTR name, bool& value) { value = readDword(name, value) == 1; };
    const auto number = [](PCWSTR name, DWORD& value, DWORD low, DWORD high) {
        if (const DWORD n = readDword(name, value); n >= low && n <= high) value = n;
    };
    const auto pairs = [](PCWSTR name, std::map<wstring, wstring>& values) {
        for (const auto& entry : readList(name))
            if (const size_t tab = entry.find(L'\t'); tab != wstring::npos) values.emplace(entry.substr(0, tab), entry.substr(tab + 1));
    };
    number(L"Show", s.show, OnTaskbar, Both);
    flag(L"RightSide", s.rightSide);
    flag(L"AllScreens", s.allScreens);
    flag(L"ShowPercent", s.showPercent);
    number(L"Size", s.size, kMinSize, kMaxSize);
    number(L"Colour", s.colour, 0, 4);
    number(L"LowLevel", s.lowLevel, 5, 50);
    flag(L"LowAlert", s.lowAlert);
    flag(L"MoreReceivers", s.moreReceivers);
    flag(L"CheckUpdates", s.checkUpdates);
    number(L"Language", s.language, 0, 4);
    pairs(L"Hidden", s.hidden);
    pairs(L"Names", s.names);
    s.order = readList(L"Order");
    return s;
}

inline void saveSettings(const Settings& s) {
    const auto dword = [](PCWSTR name, DWORD value) {
        RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &value, sizeof(value));
    };
    const auto text = [](PCWSTR name, wstring value) {
        value += L'\0';
        RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_MULTI_SZ, value.data(), DWORD(value.size() * sizeof(wchar_t)));
    };
    const auto pairs = [&](PCWSTR name, const std::map<wstring, wstring>& values) {
        wstring all;
        for (const auto& [key, label] : values) all += key + L'\t' + label + L'\0';
        text(name, all);
    };
    dword(L"Show", s.show);
    dword(L"RightSide", s.rightSide);
    dword(L"AllScreens", s.allScreens);
    dword(L"ShowPercent", s.showPercent);
    dword(L"Size", s.size);
    dword(L"Colour", s.colour);
    dword(L"LowLevel", s.lowLevel);
    dword(L"LowAlert", s.lowAlert);
    dword(L"MoreReceivers", s.moreReceivers);
    dword(L"CheckUpdates", s.checkUpdates);
    dword(L"Language", s.language);
    pairs(L"Hidden", s.hidden);
    pairs(L"Names", s.names);
    wstring order;
    for (const auto& key : s.order) order += key + L'\0';
    text(L"Order", order);
}
// ---------------------------------------------------------------- devices

enum class Icon { LeftPod, RightPod, Case, Headset, Mouse, Keyboard, Other };

// One battery. AirPods have three.
struct Battery {
    wstring key;       // "device" or "device|Left", remembers what the user chose
    wstring part;      // "", "Left", "Right" or "Case"
    Icon icon = Icon::Other;
    wstring text = L"\u2013";
    int percent = -1;  // -1 when unavailable or only a level such as Low is known
    bool known = false;
    bool low = false;
    bool live = false; // false for a last reported value
    bool charging = false;
};

struct Device {
    wchar_t kind;      // M mouse, K keyboard, H headset, A AirPods, B other
    wstring name;
    std::vector<Battery> parts;
    wstring key;       // stays the same when the device is renamed
};

inline Battery makeBattery(const wstring& device, wstring_view part, Icon icon, wstring_view status) {
    constexpr wstring_view last = L"Last reported ";
    constexpr int lowPercent = 20;
    Battery b;
    b.part = part;
    b.key = part.empty() ? device : device + L'|' + b.part;
    b.icon = icon;
    b.live = !status.starts_with(last);
    if (!b.live) status.remove_prefix(last.size());

    int value = 0;
    const size_t digits = status.size() - 1;
    bool percent = status.size() >= 2 && status.size() <= 4 && status.back() == L'%';
    for (size_t i = 0; percent && i < digits; ++i) {
        percent = status[i] >= L'0' && status[i] <= L'9';
        value = value * 10 + (status[i] - L'0');
    }
    if (percent && value <= 100) {
        b.percent = value;
        b.text = status;
        b.low = value <= lowPercent;
        b.known = true;
    } else if (status == L"Empty" || status == L"Low" || status == L"Medium" || status == L"Full") {
        b.text = status == L"Medium" ? L"Med" : status;
        b.low = status == L"Empty" || status == L"Low";
        b.known = true;
    } else {
        b.live = false;
    }
    return b;
}

// Returns nothing when the reader isn't running: missing, malformed, from the future or older than ten seconds.
inline std::optional<std::vector<Device>> parse(wstring_view text, ULONGLONG now) {
    ULONGLONG stamp = 0;
    size_t i = 0;
    for (; i < text.size() && i < 19 && text[i] >= L'0' && text[i] <= L'9'; ++i) stamp = stamp * 10 + (text[i] - L'0');
    if (!i || i >= text.size() || text[i] != L'\n' || stamp > now || now - stamp > 10000) return std::nullopt;
    text.remove_prefix(i + 1);

    std::vector<Device> devices;
    while (!text.empty()) {
        const size_t end = text.find(L'\n');
        const wstring_view line = text.substr(0, end);
        text.remove_prefix(end == wstring_view::npos ? text.size() : end + 1);

        const size_t tab = line.find(L'\t', 2);
        if (line.size() < 3 || line[1] != L'\t' || tab == wstring_view::npos ||
            wstring_view(L"MKHAB").find(line[0]) == wstring_view::npos) continue;
        Device d{line[0], wstring(line.substr(2, tab - 2)), {}};
        // Optional: an ID, then the charging parts, such as "LC", or "+" for a device with one battery.
        wstring_view status = line.substr(tab + 1), id, charging;
        if (const size_t next = status.find(L'\t'); next != wstring_view::npos) {
            id = status.substr(next + 1);
            status = status.substr(0, next);
            if (const size_t last = id.find(L'\t'); last != wstring_view::npos) {
                charging = id.substr(last + 1);
                id = id.substr(0, last);
            }
        }
        d.key = id.empty() ? d.name : L"#" + wstring(id);

        // AirPods: "L <left>    R <right>|Case  <case>"
        const size_t right = status.find(L"    R "), box = status.find(L"|Case  ");
        if (d.kind == L'A' && status.starts_with(L"L ") && box != wstring_view::npos && right < box) {
            d.parts.push_back(makeBattery(d.key, L"Left", Icon::LeftPod, status.substr(2, right - 2)));
            d.parts.push_back(makeBattery(d.key, L"Right", Icon::RightPod, status.substr(right + 6, box - right - 6)));
            d.parts.push_back(makeBattery(d.key, L"Case", Icon::Case, status.substr(box + 7)));
        } else if (d.kind == L'A' && d.name.ends_with(L" case")) {
            d.name.resize(d.name.size() - 5);
            if (id.empty()) d.key = d.name;
            d.parts.push_back(makeBattery(d.key, L"Case", Icon::Case, status));
        } else {
            const Icon icon = d.kind == L'M' ? Icon::Mouse : d.kind == L'K' ? Icon::Keyboard
                            : d.kind == L'H' ? Icon::Headset : d.kind == L'A' ? Icon::LeftPod : Icon::Other;
            d.parts.push_back(makeBattery(d.key, L"", icon, status));
        }
        for (auto& b : d.parts)
            b.charging = b.live && charging.find(b.part.empty() ? L'+' : b.part[0]) != wstring_view::npos;
        devices.push_back(std::move(d));
    }
    return devices;
}

// Applies the user's names, order and low level.
inline std::vector<Device> arrange(std::vector<Device> devices, const Settings& s) {
    for (auto& d : devices) {
        if (const auto name = s.names.find(d.key); name != s.names.end() && !name->second.empty()) d.name = name->second;
        for (auto& b : d.parts)
            if (b.percent >= 0) b.low = b.percent <= int(s.lowLevel);
    }
    const auto place = [&](const Device& d) { return std::find(s.order.begin(), s.order.end(), d.key) - s.order.begin(); };
    std::stable_sort(devices.begin(), devices.end(), [&](const Device& a, const Device& b) { return place(a) < place(b); });
    return devices;
}

// Applies the user's choices. AirPods parts keep their place even without a reading.
inline std::vector<Device> visible(std::vector<Device> devices, const Settings& s) {
    for (auto& d : devices)
        std::erase_if(d.parts, [&](const Battery& b) {
            return s.hidden.contains(b.key) || (!b.known && b.part.empty());
        });
    std::erase_if(devices, [](const Device& d) { return d.parts.empty(); });
    return arrange(std::move(devices), s);
}

// Before 2.3 hidden devices were remembered by name. Moves those choices to the device itself. True if any changed.
inline bool adoptOldChoices(Settings& s, const std::vector<Device>& devices) {
    std::map<wstring, wstring> found;
    std::vector<wstring> old;
    for (const auto& d : devices) {
        if (d.key == d.name) continue;
        for (const auto& b : d.parts) {
            const wstring name = b.part.empty() ? d.name : d.name + L'|' + b.part;
            if (const auto it = s.hidden.find(name); it != s.hidden.end()) {
                found.emplace(b.key, it->second);
                old.push_back(name);
            }
        }
    }
    for (const auto& name : old) s.hidden.erase(name);
    s.hidden.merge(found);
    return !old.empty();
}

} // namespace batteries
