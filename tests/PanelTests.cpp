// Presses every control in the panel with made-up devices, and checks what it changes. Shows nothing and saves nothing.
// With a folder as argument it also writes a picture of each page there.
#include <cstdlib>
#include <iostream>
#include "Text.h"
#include "taskbar/Flyout.h"

using namespace batteries;

struct FlyoutTest {
    int checks = 0;
    Settings settings;
    std::vector<Device> all;
    bool ready = true, dark = true;
    int changes = 0, exits = 0;
    Flyout panel{{settings, all, ready, dark, [this] { ++changes; text::use(settings.language); panel.compose(); }, [this] { ++exits; }}};

    void check(bool ok, const std::string& name) {
        if (!ok) { std::cerr << "FAIL " << name << "\n"; std::exit(1); }
        ++checks;
    }
    int find(const wstring& id) {
        for (size_t i = 0; i < panel.items.size(); ++i) if (panel.items[i].id == id) return int(i);
        return -1;
    }
    // Clicks the middle of a control, so its place is checked too.
    void click(const wstring& id) {
        const int index = find(id);
        const std::string name(id.begin(), id.end());
        check(index >= 0, "control exists: " + name);
        const auto& r = panel.items[index].box;
        const POINT middle{LONG((r.X + r.Width / 2) * panel.scale), LONG((r.Y + r.Height / 2 - panel.scroll) * panel.scale)};
        check(panel.find(middle) == index, "nothing covers it: " + name);
        panel.press(index);
    }
    // Nothing may stick out, and assistive tools need a name for everything.
    void layout(const std::string& page) {
        for (const auto& i : panel.items) {
            check(i.box.X >= 0 && i.box.GetRight() <= 320.5f && i.box.Y >= 0 && i.box.GetBottom() <= panel.height, page + " fits");
            check(!i.name.empty(), page + " has names");
        }
        for (size_t a = 0; a < panel.items.size(); ++a)
            for (size_t b = a + 1; b < panel.items.size(); ++b) {
                auto one = panel.items[a].box;
                one.Inflate(-2, -2);
                check(!one.IntersectsWith(panel.items[b].box), page + " doesn't overlap");
            }
    }
    void save(const wchar_t* folder, const wstring& name) {
        if (!folder) return;
        CLSID png;
        CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
        panel.picture->Save((wstring(folder) + L"\\" + name + L".png").c_str(), &png, nullptr);
    }

    void run(const wchar_t* folder) {
        text::use(text::English);
        all = *parse(L"1000\nA\tAirPods\tL 60%    R 70%|Case  Last reported 90%\taaa\tL\nK\tDesk keyboard\t70%\tbbb\t+\nM\tTravel mouse\t15%\tccc\t\nM\tReceiver\tBattery unavailable\tddd\t\n", 1000);
        panel.create();
        panel.compose();
        check(panel.window && !IsWindowVisible(panel.window), "stays hidden during the test");
        layout("main page");
        save(folder, L"main");

        // Rings.
        click(L"ring#aaa|Right");
        check(settings.hidden.contains(L"#aaa|Right") && settings.hidden.size() == 1, "tap a ring to hide it");
        panel.hot = L"ring#aaa|Left";
        panel.compose();
        save(folder, L"main-hover");
        panel.hot.clear();
        click(L"ring#aaa|Right");
        check(settings.hidden.empty(), "tap again to show it");
        click(L"ring#bbb");
        check(settings.hidden.contains(L"#bbb"), "a device with one battery");
        click(L"ring#bbb");
        check(find(L"ring#ddd") < 0, "no ring without a reading");

        // Places. One always stays on.
        const auto placeOf = [&](const wstring& id) { return panel.items[find(id)].box; };
        check(settings.show == Both && !settings.rightSide, "starts on the left and in Quick Settings");
        click(L"side1");
        check(settings.show == Both && settings.rightSide, "move to the right");
        save(folder, L"main-right");
        click(L"side0");
        check(settings.show == Both && !settings.rightSide, "and back to the left");
        const auto before = placeOf(L"taskbar");
        click(L"taskbar");
        check(settings.show == InPanel && find(L"side0") < 0, "taskbar off, and no side to choose");
        check(placeOf(L"taskbar").Equals(before), "the cards stay under the mouse");
        layout("Quick Settings only");
        save(folder, L"main-quick-only");
        const int before2 = changes;
        click(L"quick");
        check(settings.show == InPanel && panel.refused == L"quick" && changes == before2, "the last place stays on, and the panel says so");
        save(folder, L"main-refused");
        panel.move(1);
        check(panel.refused.empty(), "until something else is chosen");
        panel.keyboard = false;
        click(L"taskbar");
        check(settings.show == Both && !settings.rightSide, "taskbar on again, on the left");
        click(L"quick");
        check(settings.show == OnTaskbar, "Quick Settings off");
        save(folder, L"main-taskbar-only");
        click(L"taskbar");
        check(settings.show == OnTaskbar && panel.refused == L"taskbar", "the last place stays on here too");
        click(L"quick");
        check(settings.show == Both && panel.refused.empty(), "both again");
        for (DWORD i = text::Arabic; i <= text::French; ++i) {
            settings.language = i;
            text::use(i);
            panel.compose();
            layout("main page in language " + std::to_string(i));
            save(folder, L"main-" + std::to_wstring(i));
            click(L"taskbar");
            layout("one place in language " + std::to_string(i));
            click(L"quick");
            save(folder, L"main-refused-" + std::to_wstring(i));
            click(L"taskbar");
        }
        settings.language = text::Arabic;
        text::use(text::Arabic);
        panel.compose();
        check(placeOf(L"side1").X < placeOf(L"side0").X, "a mirrored row");
        click(L"side1");
        check(!settings.rightSide, "left is on the left in Arabic too");
        click(L"side0");
        check(settings.rightSide, "and right on the right");
        click(L"side1");
        settings.language = text::English;
        text::use(text::English);
        panel.compose();
        // Options.
        click(L"options");
        check(panel.page == Flyout::Page::Options, "options open");
        layout("options");
        save(folder, L"options");
        click(L"colour1");
        check(settings.colour == 1, "colour");
        click(L"colour4");
        save(folder, L"options-plain");
        click(L"colour0");
        click(L"size0");
        check(settings.size == 85, "small");
        click(L"size2");
        check(settings.size == 110, "large");
        click(L"size1");
        check(settings.size == 100, "normal");
        click(L"percent");
        check(!settings.showPercent, "percentages off");
        click(L"percent");
        click(L"low0");
        check(!settings.lowAlert && settings.lowLevel == 20, "alert off, rings keep their level");
        click(L"low3");
        check(settings.lowAlert && settings.lowLevel == 30, "alert at 30%");
        click(L"low2");
        click(L"receivers");
        check(settings.moreReceivers, "more receivers");
        click(L"receivers");
        check(find(L"startup") >= 0 && find(L"updates") >= 0 && find(L"log") >= 0, "the rest is there"); // these reach outside this program
        for (int i = 1; i <= 4; ++i) {
            click(L"language" + std::to_wstring(i));
            check(settings.language == DWORD(i), "language");
            layout("options in language " + std::to_string(i));
            save(folder, L"options-" + std::to_wstring(i));
        }
        settings.language = text::Arabic;
        text::use(settings.language);
        click(L"back");
        layout("main page in Arabic");
        save(folder, L"main-arabic");
        settings.language = text::English;
        text::use(settings.language);
        panel.compose();

        // One device.
        click(L"name#aaa");
        check(panel.page == Flyout::Page::Device && panel.edit, "a name opens its page");
        check(find(L"first") < 0, "already first");
        layout("device page");
        save(folder, L"device");
        SetWindowTextW(panel.edit, L"My pods");
        click(L"back");
        check(settings.names[L"#aaa"] == L"My pods" && !panel.edit && panel.devices[0].name == L"My pods", "rename");
        click(L"name#aaa");
        SetWindowTextW(panel.edit, L"  ");
        click(L"back");
        check(!settings.names.contains(L"#aaa") && panel.devices[0].name == L"AirPods", "an empty name brings the real one back");
        settings.order = {L"#away"};
        click(L"name#ccc");
        click(L"first");
        check(settings.order == std::vector<wstring>{L"#ccc", L"#aaa", L"#bbb", L"#ddd", L"#away"}, "show first, and remember devices that are away");
        all.erase(all.begin() + 2);
        panel.compose();
        check(panel.page == Flyout::Page::Main && !panel.edit, "a device that leaves takes its page along");

        // Keyboard and assistive tools.
        panel.focus.clear();
        panel.move(1);
        check(panel.focusIndex() == 0, "first control");
        panel.move(-1);
        check(panel.focusIndex() == int(panel.items.size()) - 1, "wraps around");
        save(folder, L"main-keyboard");
        VARIANT child{};
        child.vt = VT_I4;
        long count = 0;
        panel.accessible.get_accChildCount(&count);
        check(count == long(panel.items.size()), "assistive tools see every control");
        for (child.lVal = 1; child.lVal <= count; ++child.lVal) {
            BSTR name = nullptr;
            check(panel.accessible.get_accName(child, &name) == S_OK && SysStringLen(name), "and its name");
            SysFreeString(name);
        }
        child.lVal = count + 1;
        BSTR name = nullptr;
        check(panel.accessible.get_accName(child, &name) == E_INVALIDARG, "but nothing else");
        child.lVal = find(L"ring#aaa|Left") + 1;
        panel.accessible.accDoDefaultAction(child);
        check(settings.hidden.contains(L"#aaa|Left"), "they can press too");

        // Odd cases.
        dark = false;
        panel.keyboard = false;
        panel.compose();
        save(folder, L"main-light");
        all.clear();
        panel.compose();
        layout("no devices");
        save(folder, L"main-empty");
        wstring many = L"1000\n";
        for (int i = 0; i < 40; ++i) many += L"M\tMouse with a very long name that can't possibly fit on one line " + std::to_wstring(i) + L"\t50%\tm" + std::to_wstring(i) + L"\t\n";
        all = *parse(many, 1000);
        panel.scroll = 1e6f;
        panel.compose();
        check(panel.scroll > 0 && panel.picture->GetHeight() < 5000, "a long list scrolls");
        click(L"options");
        check(panel.page == Flyout::Page::Options && panel.scroll == 0, "and can still be used");
        click(L"back");
        panel.scroll = 1e6f;
        panel.compose();
        click(L"exit");
        check(exits == 1, "exit");

        LARGE_INTEGER from, to, per;
        QueryPerformanceFrequency(&per);
        all = *parse(L"1000\nA\tAirPods\tL 60%    R 70%|Case  90%\taaa\t\n", 1000);
        panel.ringCache.clear();
        QueryPerformanceCounter(&from);
        panel.compose();
        QueryPerformanceCounter(&to);
        const auto first = (to.QuadPart - from.QuadPart) * 1000.0 / per.QuadPart;
        QueryPerformanceCounter(&from);
        panel.compose();
        QueryPerformanceCounter(&to);
        std::cout << checks << " panel checks passed (draws in " << first << " ms, then " << (to.QuadPart - from.QuadPart) * 1000.0 / per.QuadPart << " ms)\n";
        panel.picture.reset();
        panel.ringCache.clear();
    }
};

int wmain(int count, wchar_t** arguments) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
    static FlyoutTest test;
    test.run(count > 1 ? arguments[1] : nullptr);
}
