// Checks how the published text becomes the list that the taskbar and Quick Settings show. Opens no devices.
#include <cstdlib>
#include <iostream>
#include "Batteries.h"
#include "Text.h"
#include "taskbar/Placement.h"

using namespace batteries;

int main() {
    int checks = 0;
    const auto check = [&](bool ok, const char* name) {
        if (!ok) { std::cerr << "FAIL " << name << "\n"; std::exit(1); }
        ++checks;
    };
    // One word per battery: part, text, then ! for low, ~ for last reported and ? for unavailable.
    const auto describe = [](const wstring& rows) {
        wstring s;
        const auto devices = *parse(L"1000\n" + rows, 1000);
        for (const auto& d : devices)
            for (const auto& b : d.parts)
                s += (s.empty() ? L"" : L" ") + b.part + b.text + (b.low ? L"!" : L"") + (!b.known ? L"?" : b.live ? L"" : L"~");
        return s;
    };

    check(describe(L"A\tPods\tL 80%    R 20%|Case  Last reported 40%\n") == L"Left80% Right20%! Case40%~", "AirPods");
    check(describe(L"A\tPods\tL Battery unavailable    R 100%|Case  0%\n") == L"Left\u2013? Right100% Case0%!", "one AirPod missing");
    check(describe(L"A\tPods\tL Last reported 10%    R Last reported 90%|Case  70%\n") == L"Left10%!~ Right90%~ Case70%", "both AirPods quiet");
    check(describe(L"A\tPods case\t50%\n") == L"Case50%", "case on its own");
    check(describe(L"M\tMouse\t21%\nK\tKeys\tLast reported 5%\n") == L"21% 5%!~", "other devices");
    check(describe(L"B\tPad\tMedium\nB\tPad 2\tLow\nB\tPad 3\tLast reported Full\n") == L"Med Low! Full~", "levels stay words");
    check(describe(L"B\tPad\t101%\nB\tPad\t%\nB\tPad\t\nB\tPad\t1a%\n") == L"\u2013? \u2013? \u2013? \u2013?", "impossible values");
    check(describe(L"X\tPad\t50%\nM\n\nMouse\t50%\nM\tMouse\n") == L"", "bad rows skipped");

    check(parse(L"1000\n", 1000)->empty(), "no devices");
    check(!parse(L"1000\n", 11001), "stopped reader");
    check(!parse(L"1001\n", 1000), "from the future");
    check(!parse(L"", 1000) && !parse(L"1000", 1000) && !parse(L"abc\n", 1000), "not a list");

    const auto devices = *parse(L"1000\nA\tPods\tL 80%    R Battery unavailable|Case  40%\nM\tMouse\tBattery unavailable\n", 1000);
    Settings s;
    auto shown = visible(devices, s);
    check(shown.size() == 1 && shown[0].parts.size() == 3, "AirPods keep their place, other empty devices don't");
    s.hidden[L"Pods|Case"] = L"";
    shown = visible(devices, s);
    check(shown.size() == 1 && shown[0].parts.size() == 2, "hidden items");

    // Devices with an ID keep their choices when they are renamed.
    const auto named = *parse(L"1000\nA\tPods\tL 80%    R Last reported 20%|Case  40%\tabc\tLRC\nM\tMouse\t30%\tdef\t+\nM\tMouse\t60%\t123\t\n", 1000);
    check(named[0].key == L"#abc" && named[0].parts[1].key == L"#abc|Right" && named[1].parts[0].key == L"#def", "keys use the ID");
    check(named[0].parts[0].charging && !named[0].parts[1].charging && named[0].parts[2].charging && named[1].parts[0].charging &&
          !named[2].parts[0].charging, "charging, only when live");
    Settings old;
    old.hidden[L"Pods|Case"] = L"Pods case";
    old.hidden[L"Away"] = L"Away";
    check(adoptOldChoices(old, named) && old.hidden.contains(L"#abc|Case") && old.hidden.contains(L"Away") && old.hidden.size() == 2, "old choices move to the ID");
    check(!adoptOldChoices(old, named), "only once");
    Settings mine;
    mine.hidden[L"#def"] = L"";
    mine.names[L"#123"] = L"Desk mouse";
    mine.order = {L"#123", L"#abc"};
    mine.lowLevel = 40;
    shown = visible(named, mine);
    check(shown.size() == 2 && shown[0].name == L"Desk mouse" && shown[1].key == L"#abc", "hide one of two equal names, rename and order");
    check(shown[1].parts[2].low && !shown[1].parts[0].low, "chosen low level");

    // Placement: 1000 wide taskbar, 100 wide strip.
    const placement::Span bar{0, 1000};
    check(placement::find(bar, 100, 12, 10, false, 0, {}) == 12, "left edge");
    check(placement::find(bar, 100, 12, 10, true, 800, {}) == 688, "right edge");
    check(placement::find(bar, 100, 12, 10, false, 0, {{0, 150}}) == 160, "past the Widgets button");
    check(placement::find(bar, 100, 12, 10, false, 0, {{170, 250}, {0, 150}}) == 260, "past two things in any order");
    check(placement::find(bar, 100, 12, 10, true, 800, {{650, 790}, {500, 600}}) == 390, "right side, two things");
    check(placement::find(bar, 100, 12, 10, false, 0, {{0, 950}}) == placement::kNoRoom, "no room");

    for (int language = 1; language <= 4; ++language) {
        text::use(language);
        for (int i = 0; i < text::Count; ++i) check(*text::get(text::Id(i)), "every text is translated");
    }

    std::cout << checks << " list checks passed\n";
}
