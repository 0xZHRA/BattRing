// The battery rings on each taskbar, the tray icon that opens the panel, and low battery alerts.
#include "Taskbar.h"
#include <windowsx.h>
#include <shellapi.h>
#include <atomic>
#include <ctime>
#include <initguid.h>
#include <thread>
#include "Batteries.h"
#include "Log.h"
#include "Rings.h"
#include "Startup.h"
#include "Text.h"
#include "Updates.h"
#include "panel/Loader.h"
#include "reader/Reader.h"
#include "taskbar/Buttons.h"
#include "taskbar/Flyout.h"
#include "taskbar/Placement.h"

namespace {

using batteries::Battery;
using batteries::Device;
using batteries::Settings;
using std::wstring;

constexpr size_t kMaxRings = 8;
constexpr UINT kTrayMessage = WM_APP + 1, kUpdateMessage = WM_APP + 2, kOpenPanelMessage = WM_APP + 3;
constexpr UINT_PTR kTimer = 1;
constexpr wchar_t kRingsClass[] = L"BattRing.Rings";
// GUID_CONSOLE_DISPLAY_STATE: off, on or dimmed.
constexpr GUID kDisplayState{0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

bool darkTaskbar() {
    DWORD light = 0, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme",
                 RRF_RT_REG_DWORD, nullptr, &light, &size);
    return !light;
}

// One strip of rings over one taskbar.
struct Strip {
    HWND bar = nullptr, window = nullptr;
    wstring drawn;
};

class Taskbar {
public:
    int run(HINSTANCE instance) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        settings = batteries::loadSettings();
        applySettings();
        taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        started = GetTickCount64();

        WNDCLASSW type{};
        type.lpfnWndProc = procedure;
        type.hInstance = instance;
        type.lpszClassName = kTaskbarClass;
        RegisterClassW(&type);
        type.lpfnWndProc = DefWindowProcW;
        type.lpszClassName = kRingsClass;
        RegisterClassW(&type);
        // Never shown. It owns the tray icon and receives messages.
        window = CreateWindowExW(WS_EX_TOOLWINDOW, kTaskbarClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!window) return 1;
        RegisterPowerSettingNotification(window, &kDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
        dark = darkTaskbar();
        icon = rings::trayIcon(dark ? 255 : 0);
        addTrayIcon();
        updatePace();
        read(true);
        update();
        startTimer();
        // Hides the rings as soon as something goes fullscreen, and keeps them above a taskbar that was just clicked.
        static Taskbar* self;
        self = this;
        SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, [](HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
            if (self->screenOn) self->update();
        }, 0, 0, WINEVENT_OUTOFCONTEXT);

        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (flyout.translate(message)) continue;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return 0;
    }

private:
    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        const auto self = reinterpret_cast<Taskbar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        return self ? self->handle(hwnd, message, w, l) : DefWindowProcW(hwnd, message, w, l);
    }

    LRESULT handle(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        if (message == taskbarCreated) addTrayIcon(); // Explorer restarted
        switch (message) {
            case WM_TIMER:
                if (read()) flyout.refresh();
                update();
                if (++ticks % 3600 == 30) checkForUpdates(); // hourly, but it only asks once a day
                return 0;
            case kTrayMessage:
                if (LOWORD(l) == WM_LBUTTONUP || LOWORD(l) == WM_RBUTTONUP) openPanel();
                else if (LOWORD(l) == NIN_BALLOONUSERCLICK && updateShown) ShellExecuteW(nullptr, L"open", updates::kPage, nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            case kOpenPanelMessage: openPanel(); return 0;
            case kUpdateMessage: {
                const std::unique_ptr<wstring> version(reinterpret_cast<wstring*>(l));
                updateShown = true;
                notify(L"BattRing", text::get(text::UpdateReady) + *version);
                return 0;
            }
            case WM_DISPLAYCHANGE:
                for (auto& s : strips) s.drawn.clear();
                return 0;
            case WM_SETTINGCHANGE:
                if (const bool now = darkTaskbar(); now != dark) {
                    dark = now;
                    if (icon) DestroyIcon(icon);
                    icon = rings::trayIcon(dark ? 255 : 0);
                    updateTray(true);
                    flyout.refresh();
                }
                return 0;
            case WM_POWERBROADCAST:
                if (w == PBT_POWERSETTINGCHANGE) {
                    const auto change = reinterpret_cast<POWERBROADCAST_SETTING*>(l);
                    if (IsEqualGUID(change->PowerSetting, kDisplayState)) {
                        screenOn = change->Data[0] != 0;
                        if (screenOn) startTimer();
                        else KillTimer(window, kTimer);
                    }
                }
                if (w == PBT_APMSUSPEND) logLine("power: sleeping");
                if (w == PBT_APMRESUMEAUTOMATIC) logLine("power: awake"), wakeReader();
                updatePace();
                return TRUE;
            case WM_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY: {
                flyout.hide();
                NOTIFYICONDATAW data = trayData();
                Shell_NotifyIconW(NIM_DELETE, &data);
                PostQuitMessage(0);
                return 0;
            }
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    // ------------------------------------------------------------ settings and power

    // Windows may shift it a little, so the processor wakes up once for several programs.
    void startTimer() { SetCoalescableTimer(window, kTimer, 1000, nullptr, 250); }

    void applySettings() {
        text::use(settings.language);
        setMoreReceivers(settings.moreReceivers);
    }

    void settingsChanged() {
        applySettings();
        panel::settingsChanged();
        read(true);
        update();
        flyout.refresh();
    }

    void openPanel() {
        NOTIFYICONIDENTIFIER id{};
        id.cbSize = sizeof(id);
        id.hWnd = window;
        id.uID = 1;
        RECT place{};
        Shell_NotifyIconGetRect(&id, &place);
        read();
        wakeReader(); // the newest levels, while someone is looking
        flyout.toggle(place);
    }

    void updatePace() {
        SYSTEM_POWER_STATUS power{};
        const bool battery = GetSystemPowerStatus(&power) && power.ACLineStatus == 0;
        setReaderPace(!screenOn ? Pace::ScreenOff : battery ? Pace::Saving : Pace::Normal);
    }

    void checkForUpdates() {
        if (!settings.checkUpdates) return;
        const DWORD today = DWORD(time(nullptr) / 86400);
        if (batteries::readDword(L"UpdateDay", 0) == today) return;
        RegSetKeyValueW(HKEY_CURRENT_USER, batteries::kSettingsKey, L"UpdateDay", REG_DWORD, &today, sizeof(today));
        std::thread([hwnd = window] {
            const auto result = updates::check();
            if (result.state != updates::State::Available) return;
            auto version = std::make_unique<wstring>(result.version);
            if (PostMessageW(hwnd, kUpdateMessage, 0, LPARAM(version.get()))) version.release();
        }).detach();
    }

    // ------------------------------------------------------------ data

    // False if nothing changed since the last time, which is nearly always.
    bool read(bool again = false) {
        const wstring text = latestSnapshot();
        const auto latest = batteries::parse(text, GetTickCount64());
        const size_t line = text.find(L'\n');
        wstring rows = latest ? text.substr(line) : wstring();
        if (!again && rows == seen) return false;
        seen = std::move(rows);
        ready = latest.has_value();
        all = latest.value_or(std::vector<Device>{});
        if (batteries::adoptOldChoices(settings, all)) batteries::saveSettings(settings);
        current = batteries::visible(all, settings);
        shown.clear();
        for (const auto& device : current)
            for (const auto& b : device.parts)
                if (shown.size() < kMaxRings) shown.push_back(b);
        warnAboutLow();
        updateTray(false);
        return true;
    }

    // Once per battery, until it has charged again.
    void warnAboutLow() {
        wstring message;
        for (const auto& device : current) {
            wstring parts;
            for (const auto& b : device.parts) {
                if (!b.live || !b.known) continue;
                if (b.charging || !b.low) {
                    if (b.charging || b.percent < 0 || b.percent >= int(settings.lowLevel) + 10) warned.erase(b.key);
                    continue;
                }
                if (!warned.emplace(b.key, true).second) continue;
                parts += (parts.empty() ? L"" : L", ") + (b.part.empty() ? L"" : text::part(b.part) + L" ") + text::level(b.text);
            }
            if (!parts.empty()) message += (message.empty() ? L"" : L"\n") + device.name + L": " + parts;
        }
        if (message.empty() || !settings.lowAlert) return;
        updateShown = false;
        notify(text::get(text::LowTitle), message);
    }

    // ------------------------------------------------------------ rings

    rings::Style style() const { return {BYTE(dark ? 255 : 0), settings.colour, settings.showPercent, settings.size / 100.f}; }

    // Everything the picture depends on, so it is only redrawn when something changed.
    wstring picture(float scale) const {
        wstring s = std::to_wstring(scale) + (dark ? L"d" : L"l") + std::to_wstring(settings.colour) + (settings.showPercent ? L"%" : L"-") +
                    std::to_wstring(settings.size) + std::to_wstring(text::column);
        for (const auto& b : shown) s += wchar_t(L'A' + int(b.icon)) + b.text + (b.live ? L'+' : L'-') + (b.low ? L'!' : L' ') + (b.charging ? L'c' : L' ');
        return s;
    }

    static bool fullscreenOn(HMONITOR monitor) {
        const HWND front = GetForegroundWindow();
        if (!front || MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST) != monitor) return false;
        wchar_t name[64]{};
        GetClassNameW(front, name, 64);
        for (PCWSTR shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
            if (!wcscmp(name, shell)) return false;
        RECT r;
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetWindowRect(front, &r) || !GetMonitorInfoW(monitor, &info)) return false;
        const RECT& m = info.rcMonitor;
        return r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom;
    }

    // Other apps' taskbar widgets.
    const std::vector<RECT>& otherWidgets(const RECT& bar) {
        // They hardly ever move, so looking every few seconds is enough.
        auto& known = widgets[{bar.left, bar.top}];
        if (known.first && GetTickCount64() - known.first < 5900) return known.second;
        known = {GetTickCount64(), findWidgets(bar)};
        return known.second;
    }

    static std::vector<RECT> findWidgets(const RECT& bar) {
        struct Search { RECT bar; std::vector<RECT> found; } s{bar, {}};
        EnumWindows([](HWND other, LPARAM p) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(p);
            constexpr LONG overlay = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW;
            RECT r;
            DWORD owner = 0;
            if (IsWindowVisible(other) && (GetWindowLongW(other, GWL_EXSTYLE) & overlay) == overlay && GetWindowTextLengthW(other) > 0 &&
                GetWindowThreadProcessId(other, &owner) && owner != GetCurrentProcessId() && GetWindowRect(other, &r) && r.top >= s.bar.top &&
                r.bottom <= s.bar.bottom && r.left >= s.bar.left && r.right <= s.bar.right && r.right - r.left > 20 &&
                r.right - r.left < (s.bar.right - s.bar.left) / 3) s.found.push_back(r);
            return TRUE;
        }, LPARAM(&s));
        return s.found;
    }

    int findPlace(HWND taskbar, const RECT& bar, int width, float scale) {
        const auto px = [&](float v) { return int(std::lround(v * scale)); };
        RECT tray{};
        const HWND notify = FindWindowExW(taskbar, nullptr, L"TrayNotifyWnd", nullptr);
        const bool found = notify && GetWindowRect(notify, &tray) && tray.left > bar.left;
        // Other screens' taskbars have only a clock there, without a window of its own.
        const int trayLeft = found ? tray.left : bar.right - px(taskbar == FindWindowW(L"Shell_TrayWnd", nullptr) ? 320 : 130);
        std::vector<placement::Span> taken;
        for (const RECT& r : otherWidgets(bar)) taken.push_back({r.left, r.right});
        for (const RECT& r : buttons.on(taskbar))
            if (r.right - r.left < (bar.right - bar.left) / 2) taken.push_back({r.left, r.right});
        const placement::Span span{bar.left, bar.right};
        const int x = placement::find(span, width, px(settings.rightSide ? 8 : 12), px(10), settings.rightSide, trayLeft, taken);
        return x != placement::kNoRoom ? x : placement::find(span, width, px(12), px(10), !settings.rightSide, trayLeft, taken);
    }

    void update() {
        // One strip per taskbar. Windows makes and removes the extra ones as screens come and go.
        std::vector<HWND> bars;
        if (const HWND main = FindWindowW(L"Shell_TrayWnd", nullptr)) bars.push_back(main);
        if (settings.allScreens)
            for (HWND other = nullptr; (other = FindWindowExW(nullptr, other, L"Shell_SecondaryTrayWnd", nullptr));) bars.push_back(other);
        std::erase_if(strips, [&](const Strip& s) {
            const bool gone = std::find(bars.begin(), bars.end(), s.bar) == bars.end();
            if (gone) DestroyWindow(s.window);
            return gone;
        });
        for (const HWND bar : bars) {
            auto it = std::find_if(strips.begin(), strips.end(), [&](const Strip& s) { return s.bar == bar; });
            if (it == strips.end()) {
                // WS_EX_TRANSPARENT lets the mouse through to the taskbar, so the rings can't be clicked.
                const HWND made = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                                                  kRingsClass, L"BattRing", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                if (!made) continue;
                it = strips.insert(strips.end(), {bar, made, {}});
            }
            place(*it);
        }
    }

    void place(Strip& strip) {
        RECT bar{};
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        const HMONITOR monitor = MonitorFromWindow(strip.bar, MONITOR_DEFAULTTONEAREST);
        const bool measured = GetWindowRect(strip.bar, &bar) && GetMonitorInfoW(monitor, &info);
        // A taskbar that hides itself slides past the edge of the screen.
        const bool visible = measured && (settings.show & batteries::OnTaskbar) && !shown.empty() && IsWindowVisible(strip.bar) &&
                             min(bar.bottom, info.rcMonitor.bottom) - max(bar.top, info.rcMonitor.top) > (bar.bottom - bar.top) / 2 && !fullscreenOn(monitor);
        const float scale = max(96u, GetDpiForWindow(strip.bar)) / 96.f;
        const int width = rings::barWidth(shown.size(), scale, settings.size / 100.f), height = int(bar.bottom - bar.top);
        const int x = visible ? findPlace(strip.bar, bar, width, scale) : placement::kNoRoom;
        if (x == placement::kNoRoom) {
            ShowWindow(strip.window, SW_HIDE);
            return;
        }
        RECT now{};
        GetWindowRect(strip.window, &now);
        if (const wstring wanted = picture(scale); wanted != strip.drawn || now.left != x || now.top != bar.top || now.bottom - now.top != height) {
            rings::present(strip.window, *rings::drawBar(shown, height, scale, style()), {x, bar.top});
            strip.drawn = wanted;
        }
        // The taskbar comes to the front when it is clicked. Only then do the rings have to follow.
        bool covered = !IsWindowVisible(strip.window);
        for (HWND above = strip.window; !covered && (above = GetWindow(above, GW_HWNDPREV));) covered = above == strip.bar;
        if (covered) SetWindowPos(strip.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    // ------------------------------------------------------------ tray icon

    NOTIFYICONDATAW trayData() const {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = window;
        data.uID = 1;
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        data.uCallbackMessage = kTrayMessage;
        data.hIcon = icon;
        lstrcpynW(data.szTip, tip.empty() ? L"BattRing" : tip.c_str(), ARRAYSIZE(data.szTip));
        return data;
    }

    void addTrayIcon() {
        NOTIFYICONDATAW data = trayData();
        Shell_NotifyIconW(NIM_ADD, &data);
    }

    // Pointing at the icon shows every level.
    void updateTray(bool force) {
        wstring now;
        for (const auto& device : current) {
            wstring row = device.name + L":";
            for (const auto& b : device.parts) row += L" " + (b.part.empty() ? L"" : text::part(b.part) + L" ") + text::level(b.text);
            now += (now.empty() ? L"" : L"\n") + row;
        }
        if (!force && now == tip) return;
        tip = now;
        NOTIFYICONDATAW data = trayData();
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }

    void notify(const wstring& title, const wstring& message) {
        NOTIFYICONDATAW data = trayData();
        data.uFlags |= NIF_INFO;
        data.dwInfoFlags = NIIF_USER | NIIF_RESPECT_QUIET_TIME;
        lstrcpynW(data.szInfoTitle, title.c_str(), ARRAYSIZE(data.szInfoTitle));
        lstrcpynW(data.szInfo, message.c_str(), ARRAYSIZE(data.szInfo));
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }

    HWND window = nullptr;
    HICON icon = nullptr;
    UINT taskbarCreated = 0, ticks = 0;
    ULONGLONG started = 0;
    bool ready = false, dark = true, screenOn = true, updateShown = false;
    Settings settings;
    std::vector<Device> all, current;
    std::vector<Battery> shown;
    std::vector<Strip> strips;
    std::map<wstring, bool> warned;
    std::map<std::pair<LONG, LONG>, std::pair<ULONGLONG, std::vector<RECT>>> widgets;
    wstring tip, seen;
    TaskbarButtons buttons;
    Flyout flyout{{settings, all, ready, dark, [this] { batteries::saveSettings(settings); settingsChanged(); },
                   [this] { PostMessageW(window, WM_CLOSE, 0, 0); }}};
};

} // namespace

int runTaskbar(HINSTANCE instance) {
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    static Taskbar taskbar; // outlives GDI+, and holds no GDI+ objects
    const int result = taskbar.run(instance);
    Gdiplus::GdiplusShutdown(token);
    return result;
}

void showRunning() {
    const HWND running = FindWindowW(kTaskbarClass, nullptr);
    DWORD process = 0;
    if (!running || !GetWindowThreadProcessId(running, &process)) return;
    AllowSetForegroundWindow(process); // this process was just opened by the user, so it may pass that on
    PostMessageW(running, kOpenPanelMessage, 0, 0);
}
