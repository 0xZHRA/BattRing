// BattRingPanel.dll: lists the batteries under the volume slider in Quick Settings.
//
// BattRing.exe asks Windows to load this into ShellHost.exe, the process that draws Quick Settings, through the XAML
// diagnostics interface that Visual Studio's Live Visual Tree uses. It finds the sliders, adds one row below them, and
// takes it out again when BattRing closes. It opens no devices and hooks no functions.
//
// The row's placement is adapted from "Extra Dim in Quick Settings" by DoubleCrunch, used under the MIT license:
// https://github.com/ramensoftware/windhawk-mods/blob/main/mods/quick-settings-extra-dim.wh.cpp
#include <windows.h>
#include <dwmapi.h>
#include <xamlom.h>
#include <ocidl.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include "Batteries.h"
#include "Text.h"
#include "panel/Panel.h"
#include "taskbar/Rings.h"

using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using winrt::Windows::UI::Core::CoreDispatcher;
using winrt::Windows::UI::Core::CoreDispatcherPriority;
using batteries::wstring;

namespace {

constexpr wchar_t kListName[] = L"BattRingBatteries";

// ---------------------------------------------------------------- drawing

constexpr int kRingSize = 34;

// How rings are drawn on the current screen and theme.
struct Look {
    double scale;
    bool dark;
    DWORD colour;
};

TextBlock label(std::wstring_view text, double size, double opacity) {
    TextBlock t;
    t.Text(text); // device names are untrusted, so they are only ever plain text
    t.FontSize(size);
    t.Opacity(opacity);
    t.VerticalAlignment(VerticalAlignment::Center);
    return t;
}

// The same ring as on the taskbar.
Image makeRing(const batteries::Battery& battery, Look look) {
    static const bool ready = [] {
        ULONG_PTR token;
        const Gdiplus::GdiplusStartupInput input;
        return Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
    }();
    Image image;
    image.Width(kRingSize);
    image.Height(kRingSize);
    if (!ready) return image;

    const int size = int(std::lround(kRingSize * look.scale));
    const auto drawn = rings::drawSingle(battery, size, {BYTE(look.dark ? 255 : 0), look.colour});
    const Media::Imaging::WriteableBitmap pixels(size, size);
    const Gdiplus::Rect all(0, 0, size, size);
    Gdiplus::BitmapData source{};
    if (drawn->LockBits(&all, Gdiplus::ImageLockModeRead, PixelFormat32bppPARGB, &source) != Gdiplus::Ok) return image;
    for (int y = 0; y < size; ++y)
        memcpy(pixels.PixelBuffer().data() + y * size * 4, static_cast<const BYTE*>(source.Scan0) + y * source.Stride, size * 4);
    drawn->UnlockBits(&source);
    pixels.Invalidate();
    image.Source(pixels);
    return image;
}

// The device's name, with a ring for each battery on the right.
Grid makeRow(std::wstring_view name, const std::vector<batteries::Battery>& parts, Look look) {
    Grid row;
    row.MinHeight(26);
    for (const auto& width : {GridLength{1, GridUnitType::Star}, GridLength{1, GridUnitType::Auto}}) {
        ColumnDefinition column;
        column.Width(width);
        row.ColumnDefinitions().Append(column);
    }
    auto title = label(name, 13, 1);
    title.TextTrimming(TextTrimming::CharacterEllipsis);
    row.Children().Append(title);

    StackPanel values;
    values.Orientation(Orientation::Horizontal);
    values.Spacing(12);
    values.Margin({12, 0, 0, 0});
    for (const auto& b : parts) {
        auto value = label(text::level(b.text), 11, b.live ? 1 : 0.55);
        value.HorizontalAlignment(HorizontalAlignment::Center);
        const wstring spoken = (b.part.empty() ? L"" : text::part(b.part) + L" ") + (b.known ? text::level(b.text) : text::get(text::NoReading)) +
                              (b.charging ? wstring(L", ") + text::get(text::Charging) : b.known && !b.live ? wstring(L", ") + text::get(text::NotLive) : L"");
        Automation::AutomationProperties::SetName(value, spoken);
        StackPanel cell;
        cell.MinWidth(kRingSize);
        cell.Spacing(1);
        cell.Children().Append(makeRing(b, look));
        cell.Children().Append(value);
        values.Children().Append(cell);
    }
    Grid::SetColumn(values, 1);
    row.Children().Append(values);
    return row;
}

// ---------------------------------------------------------------- the list

// One battery list inside one Quick Settings view. Lives on that view's thread.
class List {
public:
    // lost is set if Quick Settings throws this view away.
    List(const FrameworkElement& sliders, HANDLE lost) : host(Media::VisualTreeHelper::GetParent(sliders).try_as<Grid>()) {
        if (!host) return;
        auto rows = host.RowDefinitions();
        const int first = Grid::GetRow(sliders), insertAt = first + Grid::GetRowSpan(sliders);
        if (uint32_t(insertAt) > rows.Size()) return;

        // Move everything below the sliders down one row, and stretch backgrounds that span them.
        for (const auto& child : host.Children()) {
            const auto element = child.try_as<FrameworkElement>();
            if (!element) continue;
            const int row = Grid::GetRow(element), span = Grid::GetRowSpan(element);
            Moved m{element, row, span, row, span};
            if (row >= insertAt) ++m.newRow;
            else if (row + span > insertAt || (row < first && row + span == insertAt && element.try_as<Border>())) ++m.newSpan;
            if (m.newRow != row || m.newSpan != span) moved.push_back(m);
        }
        added = RowDefinition();
        added.Height({1, GridUnitType::Auto});
        rows.InsertAt(insertAt, added);
        for (const auto& m : moved) {
            Grid::SetRow(m.element, m.newRow);
            Grid::SetRowSpan(m.element, m.newSpan);
        }

        list = StackPanel();
        list.Name(kListName);
        list.Margin({24, 6, 24, 11});
        list.Spacing(6);
        Automation::AutomationProperties::SetName(list, L"Wireless batteries");
        Grid::SetRow(list, insertAt);
        Grid::SetColumn(list, Grid::GetColumn(sliders));
        Grid::SetColumnSpan(list, Grid::GetColumnSpan(sliders));
        host.Children().Append(list);
        refresh();

        unloaded = list.Unloaded(winrt::auto_revoke, [lost](auto&&, auto&&) { SetEvent(lost); });
        timer.Interval(kWhileOpen);
        tick = timer.Tick(winrt::auto_revoke, [this](auto&&, auto&&) {
            // The view stays in memory while Quick Settings is closed. Only read while it can be seen.
            try {
                if (isOpen()) {
                    looks = 0;
                    refresh();
                    pause(kWhileOpen);
                } else if (!hears) pause(kWhileClosed);
                else if (++looks < 4) pause(kWhileOpen); // it may still be on its way in
                else timer.Stop(); // the next opening starts it again
            } catch (...) {}
        });
        timer.Start();
        // Each tick makes Quick Settings do some work of its own, so let Windows say when it opens instead of looking.
        for (int i = 0; i < 2; ++i) {
            const DWORD event = i ? EVENT_OBJECT_UNCLOAKED : EVENT_OBJECT_SHOW;
            hooks[i] = SetWinEventHook(event, event, nullptr, windowShown, GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
            if (hooks[i]) listening[hooks[i]] = this;
        }
    }

    ~List() {
        for (const HWINEVENTHOOK hook : hooks)
            if (hook) UnhookWinEvent(hook), listening.erase(hook);
        try { remove(); } catch (...) {}
    }

    bool isIn(const FrameworkElement& sliders) const {
        return host && host == Media::VisualTreeHelper::GetParent(sliders);
    }

private:
    struct Moved { FrameworkElement element; int row, span, newRow, newSpan; };

    static constexpr std::chrono::milliseconds kAtOnce{1}, kWhileOpen{1000}, kWhileClosed{4000}; // the last only until the first event

    void pause(std::chrono::milliseconds time) {
        if (timer.Interval() != winrt::Windows::Foundation::TimeSpan(time)) timer.Interval(time);
    }

    // Arrives through the message loop of the thread that made the list. Reading waits for the timer.
    static void CALLBACK windowShown(HWINEVENTHOOK hook, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
        wchar_t name[32]{};
        if (object != OBJID_WINDOW || child || !GetClassNameW(window, name, 32) || wcscmp(name, L"ControlCenterWindow")) return;
        const auto it = listening.find(hook);
        if (it == listening.end()) return;
        List& self = *it->second;
        try {
            self.hears = true;
            self.looks = 0;
            self.timer.Interval(kAtOnce);
            self.timer.Start();
        } catch (...) {}
    }

    // True if in doubt.
    static bool isOpen() {
        for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"ControlCenterWindow", nullptr));) {
            DWORD owner = 0, cloaked = 0;
            GetWindowThreadProcessId(w, &owner);
            if (owner != GetCurrentProcessId()) continue;
            DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            return IsWindowVisible(w) && !cloaked;
        }
        return true;
    }

    void refresh() {
        const auto settings = batteries::loadSettings();
        text::use(settings.language);
        wchar_t text[8193]{};
        DWORD size = sizeof(text);
        std::optional<std::vector<batteries::Device>> all;
        if ((settings.show & batteries::InPanel) &&
            RegGetValueW(HKEY_CURRENT_USER, batteries::kSnapshotKey, L"Readings", RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS)
            all = batteries::parse(text, GetTickCount64());
        const auto devices = all ? batteries::visible(*all, settings) : std::vector<batteries::Device>{};

        const auto root = host.XamlRoot();
        const Look look{root ? root.RasterizationScale() : 1, host.ActualTheme() != ElementTheme::Light, settings.colour};

        // Only rebuild the rows when something in them changed.
        wstring picture = (all ? L"on" : L"off") + std::to_wstring(look.scale) + (look.dark ? L"dark" : L"light") + std::to_wstring(look.colour) + std::to_wstring(text::column);
        for (const auto& d : devices) {
            picture += L'\n' + wstring(1, d.kind) + d.name;
            for (const auto& b : d.parts) picture += L'\t' + b.part + b.text + (b.live ? L'+' : L'-') + (b.low ? L'!' : L' ') + (b.charging ? L'c' : L' ');
        }
        if (picture == drawn) return;

        auto children = list.Children();
        children.Clear();
        for (const auto& d : devices) children.Append(makeRow(d.name, d.parts, look));
        if (all && devices.empty()) children.Append(makeRow(text::get(text::NoBatteries), {}, look));
        list.Visibility(all ? Visibility::Visible : Visibility::Collapsed);
        drawn = std::move(picture);
    }

    // Puts the original layout back.
    void remove() {
        if (!list) return;
        unloaded.revoke();
        timer.Stop();
        tick.revoke();
        uint32_t index = 0;
        if (host.Children().IndexOf(list, index)) host.Children().RemoveAt(index);
        for (const auto& m : moved) {
            if (Grid::GetRow(m.element) == m.newRow) Grid::SetRow(m.element, m.row);
            if (Grid::GetRowSpan(m.element) == m.newSpan) Grid::SetRowSpan(m.element, m.span);
        }
        if (host.RowDefinitions().IndexOf(added, index)) host.RowDefinitions().RemoveAt(index);
    }

    Grid host{nullptr};
    StackPanel list{nullptr};
    RowDefinition added{nullptr};
    std::vector<Moved> moved;
    DispatcherTimer timer;
    DispatcherTimer::Tick_revoker tick;
    FrameworkElement::Unloaded_revoker unloaded;
    wstring drawn;
    HWINEVENTHOOK hooks[2]{};
    bool hears = false; // an event has arrived, so they can be relied on
    int looks = 0;      // since it was last seen open
    static inline thread_local std::map<HWINEVENTHOOK, List*> listening;
};

// ---------------------------------------------------------------- finding Quick Settings

// Looks for the sliders in the visual tree. One exists per running BattRing.exe and ends with it.
struct Watcher : winrt::implements<Watcher, IVisualTreeServiceCallback2, winrt::non_agile> {
    explicit Watcher(winrt::com_ptr<IXamlDiagnostics> d) : diagnostics(std::move(d)) {}

    HRESULT __stdcall OnVisualTreeChange(ParentChildRelation, VisualElement element, VisualMutationType change) noexcept override try {
        if (change != Add || !element.Name || wcscmp(element.Name, L"SlidersGroup")) return S_OK;
        winrt::Windows::Foundation::IInspectable object;
        winrt::check_hresult(diagnostics->GetIInspectableFromHandle(element.Handle, reinterpret_cast<::IInspectable**>(winrt::put_abi(object))));
        const auto sliders = object.as<FrameworkElement>();
        // The tree is still being built during this call, so attach a moment later.
        const auto dispatcher = sliders.Dispatcher();
        dispatcher.RunAsync(CoreDispatcherPriority::Low, [self = get_strong(), dispatcher, sliders] { self->attach(dispatcher, sliders); });
        return S_OK;
    } catch (...) { return S_OK; }

    HRESULT __stdcall OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override { return S_OK; }

    void attach(const CoreDispatcher& dispatcher, const FrameworkElement& sliders) try {
        std::lock_guard lock(guard);
        if (stopped) return;
        if (!list || !list->isIn(sliders)) {
            list.reset();
            list = std::make_unique<List>(sliders, lost.get());
            thread = dispatcher;
        }
        SetEvent(found.get());
    } catch (...) {}

    void stop() {
        CoreDispatcher target{nullptr};
        {
            std::lock_guard lock(guard);
            stopped = true;
            target = thread;
        }
        if (target) target.RunAsync(CoreDispatcherPriority::Normal, [self = get_strong()] {
            std::lock_guard lock(self->guard);
            self->list.reset();
        });
    }

    winrt::com_ptr<IXamlDiagnostics> diagnostics;
    winrt::handle found{CreateEventW(nullptr, FALSE, FALSE, nullptr)}, lost{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::mutex guard;
    bool stopped = false;
    std::unique_ptr<List> list;
    CoreDispatcher thread{nullptr};
};

struct WatchRequest {
    winrt::com_ptr<IXamlDiagnostics> diagnostics;
    HANDLE app;
    DWORD pid;
};

// Subscribing must not happen on the thread that calls SetSite. While subscribed, Windows keeps every element it reports
// alive, so this unsubscribes as soon as the sliders are found and then sleeps until BattRing.exe ends.
DWORD WINAPI watch(void* parameter) {
    const std::unique_ptr<WatchRequest> request(static_cast<WatchRequest*>(parameter));
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    try {
        const auto service = request->diagnostics.as<IVisualTreeService>();
        const auto watcher = winrt::make_self<Watcher>(request->diagnostics);
        const auto appEndsBefore = [&](const winrt::handle& event) {
            const HANDLE either[]{request->app, event.get()};
            return WaitForMultipleObjects(2, either, FALSE, INFINITE) != WAIT_OBJECT_0 + 1;
        };
        for (bool ended = false; !ended;) {
            winrt::check_hresult(service->AdviseVisualTreeChange(watcher.get()));
            if (const winrt::handle ready{OpenEventW(EVENT_MODIFY_STATE, FALSE, (kPanelReadyEvent + std::to_wstring(request->pid)).c_str())})
                SetEvent(ready.get());
            ended = appEndsBefore(watcher->found);
            service->UnadviseVisualTreeChange(watcher.get());
            ended = ended || appEndsBefore(watcher->lost);
        }
        watcher->stop();
    } catch (...) {}
    CloseHandle(request->app);
    return 0;
}

// The object Windows creates after loading this file. Its initialization data is BattRing.exe's process ID.
struct Site : winrt::implements<Site, IObjectWithSite, winrt::non_agile> {
    HRESULT __stdcall SetSite(IUnknown* site) noexcept override try {
        if (!site) return S_OK;
        auto request = std::make_unique<WatchRequest>();
        winrt::check_hresult(site->QueryInterface(__uuidof(IXamlDiagnostics), request->diagnostics.put_void()));
        BSTR data = nullptr;
        winrt::check_hresult(request->diagnostics->GetInitializationData(&data));
        request->pid = data ? wcstoul(data, nullptr, 10) : 0;
        SysFreeString(data);
        request->app = OpenProcess(SYNCHRONIZE, FALSE, request->pid);
        if (!request->app) return E_FAIL;
        const HANDLE thread = CreateThread(nullptr, 0, watch, request.get(), 0, nullptr);
        if (!thread) { CloseHandle(request->app); return E_FAIL; }
        request.release();
        CloseHandle(thread);
        return S_OK;
    } catch (...) { return winrt::to_hresult(); }

    HRESULT __stdcall GetSite(REFIID, void** object) noexcept override { *object = nullptr; return E_NOTIMPL; }
};

struct Factory : winrt::implements<Factory, IClassFactory> {
    HRESULT __stdcall CreateInstance(IUnknown* outer, REFIID id, void** object) noexcept override try {
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        return winrt::make<Site>()->QueryInterface(id, object);
    } catch (...) { return winrt::to_hresult(); }
    HRESULT __stdcall LockServer(BOOL) noexcept override { return S_OK; }
};

} // namespace

__declspec(dllexport) STDAPI DllGetClassObject(REFCLSID clsid, REFIID id, void** object) try {
    *object = nullptr;
    if (clsid != kPanelClsid) return CLASS_E_CLASSNOTAVAILABLE;
    return winrt::make<Factory>()->QueryInterface(id, object);
} catch (...) { return winrt::to_hresult(); }

// Stays loaded. Windows keeps references to the objects above until Quick Settings restarts.
__declspec(dllexport) STDAPI DllCanUnloadNow() { return S_FALSE; }
