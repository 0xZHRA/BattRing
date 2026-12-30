#include "Flyout.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <cmath>
#include <thread>
#include "Startup.h"
#include "Text.h"
#include "Updates.h"

using namespace Gdiplus;
using batteries::Battery;
using batteries::Device;
using batteries::Settings;
using std::wstring;
using text::get;

namespace {

constexpr wchar_t kClass[] = L"BattRing.Flyout";
constexpr UINT kUpdateChecked = WM_APP + 1;
constexpr float kWidth = 320, kPad = 16, kInner = kWidth - 2 * kPad, kRow = 40;
constexpr wchar_t kBack = 0xE72B, kGear = 0xE713, kPower = 0xE7E8, kChevron = 0xE76C, kChevronRtl = 0xE76B, kForward = 0xE72A, kGlobe = 0xE774,
                  kHidden = 0xED1A, kSpeaker = 0xE767, kCheck = 0xE73E;

float bright(const rings::Colour& c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }

GraphicsPath* rounded(RectF r, float radius) {
    const float d = min(2 * radius, min(r.Width, r.Height));
    auto* path = new GraphicsPath;
    path->AddArc(r.X, r.Y, d, d, 180, 90);
    path->AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path->AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path->AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path->CloseFigure();
    return path;
}

} // namespace

// ---------------------------------------------------------------- the window

bool Flyout::create() {
    if (window) return true;
    WNDCLASSW type{};
    type.style = CS_DROPSHADOW;
    type.lpfnWndProc = procedure;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = kClass;
    RegisterClassW(&type);
    window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClass, L"BattRing", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 1, 1, nullptr, nullptr,
                             type.hInstance, this);
    if (!window) return false;
    const DWORD round = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(window, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    return true;
}

void Flyout::toggle(const RECT& icon) {
    // Clicking the icon while the panel is open first closes it, because the panel loses the focus. Don't open it again.
    if (isOpen()) return hide();
    if (closedAt && GetTickCount64() - closedAt < 300) return;
    if (!create()) return;
    anchor = icon;
    page = Page::Main;
    scroll = 0;
    keyboard = false;
    hot.clear(), focus.clear(), notice.clear(), refused.clear();
    compose();
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
}

void Flyout::hide() {
    if (!isOpen()) return;
    closedAt = GetTickCount64();
    ShowWindow(window, SW_HIDE);
    commitName();
    // Nothing is kept while the panel is closed.
    page = Page::Main;
    items.clear(), devices.clear(), ringCache.clear();
    picture.reset();
}

void Flyout::refresh() {
    if (isOpen()) compose();
}

LRESULT CALLBACK Flyout::procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
    const auto self = reinterpret_cast<Flyout*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->handle(hwnd, message, w, l) : DefWindowProcW(hwnd, message, w, l);
}

LRESULT Flyout::handle(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    const auto setHot = [&](int index) {
        const wstring now = index < 0 ? L"" : items[index].id;
        if (now == hot) return;
        hot = now;
        refused.clear();
        compose();
    };
    switch (message) {
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE) hide();
            else SetFocus(hwnd);
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT paint;
            const HDC dc = BeginPaint(hwnd, &paint);
            if (picture) {
                Graphics screen(dc);
                screen.SetCompositingMode(CompositingModeSourceCopy);
                screen.DrawImage(picture.get(), 0, 0, picture->GetWidth(), picture->GetHeight());
            }
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            setHot(find({GET_X_LPARAM(l), GET_Y_LPARAM(l)}));
            return 0;
        }
        case WM_MOUSELEAVE: setHot(-1); return 0;
        case WM_LBUTTONDOWN:
            keyboard = false;
            if (edit) SetFocus(hwnd);
            return 0;
        case WM_LBUTTONUP: press(find({GET_X_LPARAM(l), GET_Y_LPARAM(l)})); return 0;
        case WM_MOUSEWHEEL:
            scroll -= GET_WHEEL_DELTA_WPARAM(w) / 2.f;
            compose();
            return 0;
        case WM_CTLCOLOREDIT: {
            const HDC dc = HDC(w);
            const COLORREF back = data.dark ? RGB(58, 58, 58) : RGB(255, 255, 255);
            SetTextColor(dc, data.dark ? RGB(255, 255, 255) : RGB(0, 0, 0));
            SetBkColor(dc, back);
            if (editBrush) DeleteObject(editBrush);
            return LRESULT(editBrush = CreateSolidBrush(back));
        }
        case WM_COMMAND:
            if (HIWORD(w) == EN_KILLFOCUS && edit) saveName();
            return 0;
        case WM_GETOBJECT:
            if (LONG(l) == OBJID_CLIENT) return accessible.answer(w);
            break;
        case kUpdateChecked: {
            const std::unique_ptr<wstring> result(reinterpret_cast<wstring*>(l));
            notice = *result;
            refresh();
            return 0;
        }
    }
    return DefWindowProcW(hwnd, message, w, l);
}

// ---------------------------------------------------------------- mouse, keyboard and screen readers

int Flyout::find(POINT client) const {
    const float x = client.x / scale, y = client.y / scale + scroll;
    for (size_t i = items.size(); i-- > 0;)
        if (items[i].box.Contains(x, y)) return int(i);
    return -1;
}

int Flyout::focusIndex() const {
    for (size_t i = 0; i < items.size(); ++i)
        if (items[i].id == focus) return int(i);
    return -1;
}

void Flyout::press(int index) {
    if (index < 0 || index >= int(items.size())) return;
    const Action act = items[index].act; // pressing rebuilds the list
    focus = items[index].id;
    if (act) act();
}

void Flyout::move(int step) {
    if (items.empty()) return;
    const int now = focusIndex(), count = int(items.size());
    const int next = now < 0 ? (step > 0 ? 0 : count - 1) : (now + step + count) % count;
    keyboard = true;
    refused.clear();
    focus = items[next].id;
    if (edit && GetFocus() == edit) SetFocus(window);
    RECT client{};
    GetClientRect(window, &client);
    const float view = client.bottom / scale;
    const RectF& r = items[next].box;
    if (r.Y < scroll) scroll = r.Y - 8;
    if (r.GetBottom() > scroll + view) scroll = r.GetBottom() - view + 8;
    compose();
    NotifyWinEvent(EVENT_OBJECT_FOCUS, window, OBJID_CLIENT, next + 1);
}

bool Flyout::translate(const MSG& m) {
    if (m.message != WM_KEYDOWN || !isOpen() || (m.hwnd != window && m.hwnd != edit)) return false;
    const bool typing = m.hwnd == edit;
    const int forward = text::rightToLeft() ? -1 : 1;
    switch (m.wParam) {
        case VK_ESCAPE:
            if (page == Page::Main) hide();
            else open(Page::Main);
            return true;
        case VK_TAB: move(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return true;
        case VK_RETURN:
            if (typing) SetFocus(window);
            else press(focusIndex());
            return true;
    }
    if (typing) return false;
    switch (m.wParam) {
        case VK_SPACE: press(focusIndex()); return true;
        case VK_DOWN: move(1); return true;
        case VK_UP: move(-1); return true;
        case VK_RIGHT: move(forward); return true;
        case VK_LEFT: move(-forward); return true;
    }
    return false;
}

AccessibleItem Flyout::accessibleItem(int index) const {
    if (index < 0 || index >= int(items.size())) return {};
    const Item& i = items[index];
    AccessibleItem a;
    a.name = i.name;
    a.role = i.kind == Kind::Switch ? ROLE_SYSTEM_CHECKBUTTON : i.kind == Kind::Choice ? ROLE_SYSTEM_RADIOBUTTON : ROLE_SYSTEM_PUSHBUTTON;
    a.state = STATE_SYSTEM_FOCUSABLE | (i.kind != Kind::Button && i.on ? STATE_SYSTEM_CHECKED : 0) | (i.id == focus ? STATE_SYSTEM_FOCUSED : 0);
    POINT from{LONG(i.box.X * scale), LONG((i.box.Y - scroll) * scale)};
    ClientToScreen(window, &from);
    a.place = {from.x, from.y, from.x + LONG(i.box.Width * scale), from.y + LONG(i.box.Height * scale)};
    return a;
}

// ---------------------------------------------------------------- building blocks

Color Flyout::ink(BYTE alpha) const { return data.dark ? Color(alpha, 255, 255, 255) : Color(alpha, 0, 0, 0); }

Color Flyout::accent(BYTE alpha) const {
    if (data.settings.colour >= std::size(rings::kColours)) return ink(alpha);
    const auto c = rings::kColours[data.settings.colour];
    return Color(alpha, c.r, c.g, c.b);
}

Color Flyout::onAccent() const {
    if (data.settings.colour >= std::size(rings::kColours)) return data.dark ? Color(255, 0, 0, 0) : Color(255, 255, 255, 255);
    return bright(rings::kColours[data.settings.colour]) > 140 ? Color(255, 0, 0, 0) : Color(255, 255, 255, 255);
}

RectF Flyout::flip(RectF r) const {
    if (mirrored && text::rightToLeft()) r.X = kWidth - r.X - r.Width;
    return r;
}

void Flyout::box(RectF r, Color c, float radius) {
    if (!g) return;
    r = flip(r);
    const SolidBrush brush(c);
    rings::fill(*g, brush, r.X, r.Y, r.Width, r.Height, radius);
}

void Flyout::outline(RectF r, Color c, float radius, float width) {
    if (!g) return;
    const std::unique_ptr<GraphicsPath> path(rounded(flip(r), radius));
    const Pen pen(c, width);
    g->DrawPath(&pen, path.get());
}

void Flyout::words(const wstring& s, RectF r, float size, BYTE alpha, Align align, bool strong) { words(s, r, size, ink(alpha), align, strong); }

void Flyout::words(const wstring& s, RectF r, float size, Color c, Align align, bool strong) {
    if (!g || s.empty()) return;
    const Font font(strong ? L"Segoe UI Semibold" : L"Segoe UI", size, FontStyleRegular, UnitPixel);
    StringFormat format(StringFormat::GenericTypographic());
    // Keep "40%" in one piece in Arabic, where it would become "%40".
    const bool plain = s.find_first_not_of(L"0123456789%\u2013") == wstring::npos;
    const bool rtl = text::rightToLeft() && !plain;
    const bool atEnd = text::rightToLeft() && plain ? align == Align::Start : align == Align::End;
    format.SetFormatFlags(StringFormatFlagsNoWrap | (rtl ? StringFormatFlagsDirectionRightToLeft : 0));
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetAlignment(align == Align::Middle ? StringAlignmentCenter : atEnd ? StringAlignmentFar : StringAlignmentNear);
    const SolidBrush brush(c);
    g->DrawString(s.c_str(), -1, &font, flip(r), &format, &brush);
}

void Flyout::glyph(wchar_t code, RectF r, float size, Color c) {
    if (!g) return;
    const Font font(L"Segoe Fluent Icons", size, FontStyleRegular, UnitPixel);
    StringFormat format(StringFormat::GenericTypographic());
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    const SolidBrush brush(c);
    g->DrawString(&code, 1, &font, flip(r), &format, &brush);
}

void Flyout::ring(const Battery& b, float x, float y, float size, bool faded) {
    if (!g) return;
    const int pixels = int(std::lround(size * scale));
    const rings::Style style{BYTE(data.dark ? 255 : 0), data.settings.colour};
    const wstring key = std::to_wstring(pixels) + L"," + std::to_wstring(style.shade + style.colour) + b.key + b.text + (b.live ? L"+" : L"-") +
                        (b.low ? L"!" : L"") + (b.charging ? L"c" : L"");
    auto& image = ringCache[key];
    if (!image) image = rings::drawSingle(b, pixels, style);
    const RectF r = flip({x, y, size, size});
    ColorMatrix matrix{};
    for (int i = 0; i < 5; ++i) matrix.m[i][i] = 1;
    matrix.m[3][3] = faded ? 0.3f : 1.f;
    ImageAttributes look;
    look.SetColorMatrix(&matrix);
    // Whole pixels keep the ring sharp.
    const auto state = g->Save();
    g->ResetTransform();
    g->DrawImage(image.get(), Rect(int(std::lround(r.X * scale)), int(std::lround((r.Y - scroll) * scale)), pixels, pixels), 0, 0, pixels, pixels,
                 UnitPixel, &look);
    g->Restore(state);
}

bool Flyout::item(wstring id, wstring name, RectF r, Kind kind, bool on, Action act) {
    items.push_back({std::move(id), std::move(name), flip(r), kind, on, std::move(act)});
    return items.back().id == hot;
}

void Flyout::toggleRow(float& y, const wstring& label, const wchar_t* id, bool on, Action act) {
    const bool over = item(id, label, {kPad - 8, y, kInner + 16, kRow}, Kind::Switch, on, std::move(act));
    if (over) box({kPad - 8, y, kInner + 16, kRow}, ink(12), 6);
    words(label, {kPad, y, kInner - 56, kRow}, 13);
    const RectF track{kPad + kInner - 38, y + 10, 38, 20};
    if (on) box(track, accent(), 10);
    else outline(track, ink(140), 10, 1.2f);
    box(on ? RectF{track.X + 22, track.Y + 4, 12, 12} : RectF{track.X + 5, track.Y + 5, 10, 10}, on ? onAccent() : ink(190), 6);
    y += kRow;
}

void Flyout::choiceRow(float& y, const wstring& label, const wchar_t* id, const std::vector<Option>& options, int chosen, float width,
                       const std::function<void(int)>& act) {
    const float all = width * options.size(), left = kPad + kInner - all;
    words(label, {kPad, y, left - kPad - 8, kRow}, 13);
    box({left, y + 6, all, 28}, ink(18), 6);
    for (int i = 0; i < int(options.size()); ++i) {
        const RectF cell{left + i * width, y + 6, width, 28};
        const bool on = i == chosen, over = item(id + std::to_wstring(i), label + L": " + options[i].name, cell, Kind::Choice, on, [act, i] { act(i); });
        if (on) box({cell.X + 2, cell.Y + 2, cell.Width - 4, cell.Height - 4}, accent(), 5);
        else if (over) box({cell.X + 2, cell.Y + 2, cell.Width - 4, cell.Height - 4}, ink(20), 5);
        if (options[i].glyph) glyph(options[i].label[0], cell, 14, on ? onAccent() : ink(220));
        else words(options[i].label, cell, 12, on ? onAccent() : ink(220), Align::Middle, on);
    }
    y += kRow;
}

// ---------------------------------------------------------------- composing

void Flyout::change(const std::function<void(Settings&)>& edit) {
    edit(data.settings);
    data.changed(); // also refreshes the panel
}

void Flyout::open(Page next, const wstring& device) {
    page = next;
    commitName();
    deviceKey = device;
    scroll = 0;
    hot.clear(), refused.clear();
    if (!keyboard) focus.clear();
    compose();
    if (keyboard && focusIndex() < 0 && !items.empty()) focus = items[0].id, compose();
}

float Flyout::content() {
    items.clear();
    return page == Page::Main ? mainPage() : page == Page::Options ? optionsPage() : devicePage();
}

// Measures, draws and places the panel. Its bottom edge stays where it is.
void Flyout::compose() {
    if (!window) return;
    const HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    scale = max(96u, taskbar ? GetDpiForWindow(taskbar) : 96u) / 96.f;
    devices = batteries::arrange(data.all, data.settings);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(MonitorFromWindow(taskbar, MONITOR_DEFAULTTOPRIMARY), &info);
    RECT bar{};
    int bottom = info.rcWork.bottom;
    if (taskbar && GetWindowRect(taskbar, &bar) && bar.top > (info.rcMonitor.top + info.rcMonitor.bottom) / 2) bottom = min<int>(bottom, bar.top);
    const float margin = 12, room = (bottom - info.rcMonitor.top) / scale - 2 * margin;

    g = nullptr;
    height = content();
    const float view = min(height, room);
    scroll = std::clamp(scroll, 0.f, height - view);
    const int w = int(std::lround(kWidth * scale)), h = int(std::lround(view * scale));
    if (!picture || int(picture->GetWidth()) != w || int(picture->GetHeight()) != h) picture = std::make_unique<Bitmap>(w, h, PixelFormat32bppRGB);
    {
        Graphics canvas(picture.get());
        canvas.Clear(data.dark ? Color(255, 44, 44, 44) : Color(255, 246, 246, 246));
        canvas.SetSmoothingMode(SmoothingModeAntiAlias);
        canvas.SetPixelOffsetMode(PixelOffsetModeHalf);
        canvas.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        canvas.TranslateTransform(0, -scroll);
        canvas.ScaleTransform(scale, scale, MatrixOrderAppend);
        g = &canvas;
        content();
        if (const int at = focusIndex(); keyboard && at >= 0) {
            const std::unique_ptr<GraphicsPath> path(rounded(items[at].box, 6));
            const Pen pen(ink(), 2);
            canvas.DrawPath(&pen, path.get());
        }
        g = nullptr;
    }

    const BOOL darkFrame = data.dark;
    DwmSetWindowAttribute(window, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkFrame, sizeof(darkFrame));
    const int gap = int(margin * scale), middle = (anchor.left + anchor.right) / 2;
    const int x = std::clamp<int>(middle ? middle - w / 2 : info.rcWork.right, info.rcWork.left + gap, info.rcWork.right - gap - w);
    SetWindowPos(window, HWND_TOPMOST, x, bottom - gap - h, w, h, SWP_NOACTIVATE);
    InvalidateRect(window, nullptr, FALSE);
}

// ---------------------------------------------------------------- the main page

float Flyout::mainPage() {
    float y = 12;
    wstring silent;
    bool any = false;
    for (const auto& d : devices) {
        if (std::any_of(d.parts.begin(), d.parts.end(), [](const Battery& b) { return b.known; })) {
            y = deviceBlock(d, y);
            any = true;
        } else silent += (silent.empty() ? L"" : L", ") + d.name;
    }
    if (!any) {
        words(get(data.ready ? text::NoBatteries : text::Looking), {kPad, y, kInner, 56}, 13, 170, Align::Middle);
        y += 56;
    }
    if (!silent.empty()) {
        words(get(text::WithoutReading) + silent, {kPad, y, kInner, 22}, 12, 120);
        y += 26;
    }
    y = places(y + 8);

    if (item(L"options", get(text::Options), {kPad - 6, y, 36, 36}, Kind::Button, false, [this] { open(Page::Options); })) box({kPad - 6, y, 36, 36}, ink(20), 6);
    glyph(kGear, {kPad - 6, y, 36, 36}, 16, ink(220));
    const RectF exit{kPad + kInner - 30, y, 36, 36};
    if (item(L"exit", get(text::Exit), exit, Kind::Button, false, [this] { hide(); data.exit(); })) box(exit, ink(20), 6);
    glyph(kPower, exit, 16, ink(220));
    // Says what the button under the mouse does.
    wstring line;
    if (hot == L"options" || hot == L"exit") line = get(hot == L"exit" ? text::Exit : text::Options);
    words(line, {kPad + 40, y, kInner - 80, 36}, 12, 170, Align::Middle);
    return y + 42;
}

float Flyout::deviceBlock(const Device& d, float y) {
    const auto toggle = [this](const Device& d, const Battery& b) {
        return [this, key = b.key, label = b.part.empty() ? d.name : d.name + L" \u00B7 " + b.part] {
            change([&](Settings& s) { if (!s.hidden.erase(key)) s.hidden[key] = label; });
        };
    };
    const auto spoken = [&](const Battery& b) {
        return d.name + L" " + text::part(b.part) + (b.part.empty() ? L"" : L" ") + (b.known ? text::level(b.text) : get(text::NoReading)) +
               (b.charging ? wstring(L", ") + get(text::Charging) : L"");
    };
    const auto details = [this, key = d.key] { open(Page::Device, key); };
    const wchar_t chevron = text::rightToLeft() ? kChevronRtl : kChevron;
    // Covers the icon of a hidden ring.
    const auto eye = [&](float x, float top, float size) {
        box({x - size / 2, top - size / 2, size, size}, data.dark ? Color(255, 44, 44, 44) : Color(255, 246, 246, 246), size / 2);
        glyph(kHidden, {x - size / 2, top - size / 2, size, size}, size / 2, ink(150));
    };

    if (d.parts.size() == 1) {
        const Battery& b = d.parts[0];
        const bool hidden = data.settings.hidden.contains(b.key);
        const RectF tile{kPad - 6, y, 60, 60}, rest{kPad + 56, y, kInner - 50, 60};
        const bool overRing = item(L"ring" + b.key, spoken(b), tile, Kind::Switch, !hidden, toggle(d, b));
        const bool overName = item(L"name" + d.key, d.name + L", " + get(text::Details), rest, Kind::Button, false, details);
        if (overRing) box(tile, ink(14), 8);
        if (overName) box(rest, ink(14), 8);
        ring(b, tile.X + 6, y + 6, 48, hidden);
        if (hidden) eye(tile.X + 30, y + 32, 32);
        wstring status = text::level(b.text);
        if (overRing) status = get(hidden ? text::Show : text::Hide);
        else if (b.charging) status += wstring(L" \u00B7 ") + get(text::Charging);
        else if (!b.live) status += wstring(L" \u00B7 ") + get(text::NotLive);
        words(d.name, {rest.X + 8, y + 10, rest.Width - 36, 20}, 14, 255, Align::Start, true);
        words(status, {rest.X + 8, y + 30, rest.Width - 36, 18}, 12, 170);
        glyph(chevron, {rest.X + rest.Width - 26, y, 20, 60}, 10, ink(150));
        return y + 64;
    }

    const RectF title{kPad - 8, y, kInner + 16, 30};
    if (item(L"name" + d.key, d.name + L", " + get(text::Details), title, Kind::Button, false, details)) box(title, ink(14), 6);
    words(d.name, {kPad, y, kInner - 24, 30}, 14, 255, Align::Start, true);
    glyph(chevron, {kPad + kInner - 14, y, 18, 30}, 10, ink(150));
    y += 34;
    const float cell = kInner / d.parts.size();
    for (size_t i = 0; i < d.parts.size(); ++i) {
        const Battery& b = d.parts[i];
        const bool hidden = data.settings.hidden.contains(b.key);
        const RectF tile{kPad + i * cell + 2, y, cell - 4, 108};
        const bool over = item(L"ring" + b.key, spoken(b), tile, Kind::Switch, !hidden, toggle(d, b));
        if (over) box(tile, ink(14), 8);
        const float middle = tile.X + tile.Width / 2;
        ring(b, middle - 32, y + 4, 64, hidden);
        if (hidden) eye(middle, y + 38.5f, 43);
        words(text::level(b.text), {tile.X, y + 68, tile.Width, 18}, 14, hidden ? 110 : b.live ? 255 : 170, Align::Middle, true);
        words(over ? get(hidden ? text::Show : text::Hide) : text::part(b.part), {tile.X, y + 86, tile.Width, 16}, 12, hidden ? 110 : 170, Align::Middle);
    }
    return y + 114;
}

// Where the batteries appear: a card for each place, with a drawing of it.
float Flyout::places(float y) {
    using namespace batteries;
    const Settings& s = data.settings;
    const bool taskbar = s.show & OnTaskbar, quick = s.show & InPanel;
    if (refused.empty()) words(get(text::Places), {kPad, y, kInner, 20}, 12, 170);
    else words(get(text::OneStaysOn), {kPad, y, kInner, 20}, 12, 255, Align::Start, true);
    y += 26;

    constexpr float gap = 10, w = (kInner - gap) / 2, h = 112;
    const auto rings = [&](float x, float top, float size, float step, bool on) {
        if (!g) return;
        const Pen pen(on ? accent() : ink(110), size / 5);
        for (int i = 0; i < 3; ++i) g->DrawEllipse(&pen, x + i * step, top, size, size);
    };
    // Returns where the drawing goes. Drawings aren't mirrored: left is left in every language.
    const auto card = [&](int index, const wchar_t* id, DWORD place, text::Id name, text::Id how, bool on) {
        const RectF r{kPad + index * (w + gap), y, w, h};
        const wstring spoken = wstring(get(text::Places)) + L" " + get(name) + L", " + get(how) + (refused == id ? wstring(L". ") + get(text::OneStaysOn) : L"");
        const bool over = item(id, spoken, r, Kind::Switch, on, [this, id, place] {
            if (data.settings.show == place) refused = id, compose(); // something always stays on
            else refused.clear(), change([place](Settings& s) { s.show ^= place; });
        });
        box(r, on ? accent(over ? 60 : 38) : ink(over ? 26 : 14), 8);
        if (on) outline({r.X + 0.75f, r.Y + 0.75f, r.Width - 1.5f, r.Height - 1.5f}, accent(), 8, 1.5f);
        const RectF badge{r.X + w - 24, y + 8, 16, 16};
        if (on) box(badge, accent(), 8), glyph(kCheck, badge, 10, onAccent());
        else outline({badge.X + 0.6f, badge.Y + 0.6f, 14.8f, 14.8f}, ink(130), 7.4f, 1.2f);
        words(get(name), {r.X + 6, y + 70, w - 12, 18}, 13, 255, Align::Middle, true);
        words(get(how), {r.X + 6, y + 88, w - 12, 16}, 11, 170, Align::Middle);
        const RectF real = flip(r);
        return RectF{real.X + (w - 84) / 2, y + 12, 84, 52};
    };

    const RectF screen = card(0, L"taskbar", OnTaskbar, text::OnTaskbar, text::OnTaskbarHow, taskbar);
    const RectF flyout = card(1, L"quick", InPanel, text::QuickSettings, text::QuickSettingsHow, quick);
    mirrored = false;
    // A screen with the rings on its taskbar.
    box(screen, ink(26), 5);
    const float bar = screen.GetBottom() - 21;
    box({screen.X, bar, screen.Width, 21}, ink(38), 5);
    for (int i = 0; i < 3; ++i) box({screen.X + (s.rightSide ? 11 : 54) + i * 7, bar + 8, 5, 5}, ink(90), 1.5f);
    rings(s.rightSide ? screen.X + screen.Width - 43 : screen.X + 7, bar + 5.5f, 10, 13, taskbar);
    // The panel with the volume, and the rings below it.
    box(flyout, ink(26), 5);
    glyph(kSpeaker, {flyout.X + 6, flyout.Y + 6, 14, 14}, 12, ink(200));
    box({flyout.X + 25, flyout.Y + 11.5f, 50, 3}, ink(70), 1.5f);
    box({flyout.X + 25, flyout.Y + 11.5f, 28, 3}, ink(170), 1.5f);
    box({flyout.X + 50, flyout.Y + 9.5f, 7, 7}, ink(230), 3.5f);
    rings(flyout.X + 13, flyout.Y + 28, 14, 22, quick);
    mirrored = true;
    y += h + 4;

    // This line keeps its place, so the cards don't jump away from the mouse.
    if (taskbar) {
        const bool swap = text::rightToLeft(); // the row is mirrored, but Left stays on the left
        const Option left{get(text::SideLeft), get(text::SideLeft)}, right{get(text::SideRight), get(text::SideRight)};
        choiceRow(y, get(text::Side), L"side", swap ? std::vector<Option>{right, left} : std::vector<Option>{left, right}, s.rightSide != swap, 76,
                  [this, swap](int i) { refused.clear(), change([&](Settings& s) { s.rightSide = (i == 1) != swap; }); });
    } else {
        words(get(text::QuickSettingsHelp), {kPad, y, kInner, kRow}, 12, 170);
        y += kRow;
    }
    return y + 4;
}

// ---------------------------------------------------------------- options

void Flyout::header(const wstring& title) {
    const RectF back{kPad - 6, 10, 34, 34};
    if (item(L"back", get(text::Back), back, Kind::Button, false, [this] { open(Page::Main); })) box(back, ink(20), 6);
    glyph(text::rightToLeft() ? kForward : kBack, back, 14, ink());
    words(title, {kPad + 36, 10, kInner - 36, 34}, 15, 255, Align::Start, true);
}

float Flyout::optionsPage() {
    header(get(text::Options));
    float y = 50;
    const Settings& s = data.settings;

    // Colours and sizes show themselves.
    words(get(text::RingColour), {kPad, y, 110, kRow}, 13);
    constexpr text::Id colours[]{text::Green, text::Blue, text::Purple, text::Orange, text::Plain};
    for (DWORD i = 0; i < std::size(colours); ++i) {
        const RectF cell{kPad + kInner - 150 + i * 30, y + 5, 30, 30};
        const bool on = s.colour == i, over = item(L"colour" + std::to_wstring(i), get(text::RingColour) + wstring(L": ") + get(colours[i]), cell, Kind::Choice, on,
                                                   [this, i] { change([i](Settings& s) { s.colour = i; }); });
        const Color c = i < std::size(rings::kColours) ? Color(255, rings::kColours[i].r, rings::kColours[i].g, rings::kColours[i].b) : ink();
        const float d = over && !on ? 20 : 17;
        box({cell.X + 15 - d / 2, cell.Y + 15 - d / 2, d, d}, c, d / 2);
        if (on) outline({cell.X + 3, cell.Y + 3, 24, 24}, ink(230), 12, 1.6f);
    }
    y += kRow;

    words(get(text::RingSize), {kPad, y, 160, kRow}, 13);
    constexpr DWORD sizes[]{85, 100, 110};
    constexpr text::Id sizeNames[]{text::Small, text::Normal, text::Large};
    for (int i = 0; i < 3; ++i) {
        const RectF cell{kPad + kInner - 102 + i * 34, y + 4, 34, 32};
        const bool on = i == (s.size < 93 ? 0 : s.size < 105 ? 1 : 2);
        if (item(L"size" + std::to_wstring(i), get(text::RingSize) + wstring(L": ") + get(sizeNames[i]), cell, Kind::Choice, on,
                 [this, i] { change([i](Settings& s) { s.size = sizes[i]; }); })) box(cell, ink(20), 6);
        const float d = 12.f + i * 4;
        outline({cell.X + 17 - d / 2, cell.Y + 16 - d / 2, d, d}, on ? accent() : ink(120), d / 2, 2.6f);
    }
    y += kRow;

    toggleRow(y, get(text::ShowPercent), L"percent", s.showPercent, [this] { change([](Settings& s) { s.showPercent = !s.showPercent; }); });

    constexpr DWORD lows[]{10, 20, 30};
    choiceRow(y, get(text::LowAlert), L"low", {{get(text::Off), get(text::Off)}, {L"10%", L"10%"}, {L"20%", L"20%"}, {L"30%", L"30%"}},
              !s.lowAlert ? 0 : s.lowLevel < 15 ? 1 : s.lowLevel < 25 ? 2 : 3, 40, [this](int i) {
        change([i](Settings& s) {
            s.lowAlert = i > 0;
            if (i) s.lowLevel = lows[i - 1];
        });
    });

    if (GetSystemMetrics(SM_CMONITORS) > 1)
        toggleRow(y, get(text::EveryScreen), L"screens", s.allScreens, [this] { change([](Settings& s) { s.allScreens = !s.allScreens; }); });

    choiceRow(y, get(text::LanguageLabel), L"language", {{wstring(1, kGlobe), get(text::FollowWindows), true}, {L"EN", text::kLanguages[1]},
              {L"\u0639", text::kLanguages[2]}, {L"ES", text::kLanguages[3]}, {L"FR", text::kLanguages[4]}}, int(s.language), 34,
              [this](int i) { change([i](Settings& s) { s.language = DWORD(i); }); });

    toggleRow(y, get(text::StartWithWindows), L"startup", startup::enabled(), [this] { startup::set(!startup::enabled()); compose(); });
    toggleRow(y, get(text::MoreReceivers), L"receivers", s.moreReceivers, [this] { change([](Settings& s) { s.moreReceivers = !s.moreReceivers; }); });
    toggleRow(y, get(text::CheckUpdates), L"updates", s.checkUpdates, [this] {
        change([](Settings& s) { s.checkUpdates = !s.checkUpdates; });
        if (data.settings.checkUpdates) checkNow();
        else notice.clear(), compose();
    });

    y += 4;
    words(notice.empty() ? get(text::Version) + wstring(updates::kVersion) : notice, {kPad, y, kInner - 60, 30}, 12, 150);
    const RectF log{kPad + kInner - 48, y, 56, 30};
    if (item(L"log", get(text::OpenLog), log, Kind::Button, false, [this] {
        hide();
        ShellExecuteW(nullptr, L"open", (files::folder() + L"\\log.txt").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    })) box(log, ink(20), 6);
    words(get(text::OpenLog), log, 12, 190, Align::Middle);
    return y + 38;
}

void Flyout::checkNow() {
    notice = get(text::Checking);
    compose();
    std::thread([hwnd = window] {
        const auto result = updates::check();
        auto words = std::make_unique<wstring>(result.state == updates::State::Available ? get(text::UpdateReady) + result.version
            : get(result.state == updates::State::UpToDate ? text::UpToDate : result.state == updates::State::Private ? text::UpdatePrivate : text::UpdateFailed));
        if (PostMessageW(hwnd, kUpdateChecked, 0, LPARAM(words.get()))) words.release();
    }).detach();
}

// ---------------------------------------------------------------- one device

float Flyout::devicePage() {
    const auto it = std::find_if(devices.begin(), devices.end(), [&](const Device& d) { return d.key == deviceKey; });
    if (it == devices.end()) { // it was switched off just now
        commitName();
        page = Page::Main;
        return mainPage();
    }
    const Device& d = *it;
    header(L"");
    box({kPad + 34, 11, kInner - 34, 32}, data.dark ? Color(255, 58, 58, 58) : Color(255, 255, 255, 255), 6);
    outline({kPad + 34, 11, kInner - 34, 32}, ink(40), 6, 1);
    words(d.name, {kPad + 43, 11, kInner - 50, 32}, 15, 255, Align::Start, true); // the text box covers this
    if (g) placeEdit(d);

    float y = 52;
    words(get(text::RenameHelp), {kPad + 36, y - 2, kInner - 36, 20}, 12, 150);
    y += 24;
    if (it != devices.begin()) {
        const RectF first{kPad, y + 4, kInner, 32};
        const bool over = item(L"first", get(text::MoveFirst), first, Kind::Button, false, [this, key = d.key] {
            std::vector<wstring> order{key};
            for (const auto& other : devices) if (other.key != key) order.push_back(other.key);
            change([&](Settings& s) {
                // Keep the places of devices that are away.
                for (const auto& other : s.order) if (std::find(order.begin(), order.end(), other) == order.end()) order.push_back(other);
                s.order = order;
            });
        });
        box(first, ink(over ? 34 : 20), 6);
        words(get(text::MoveFirst), first, 13, 255, Align::Middle);
        y += 42;
    }
    return y + 6;
}

// The name is a real Windows text box, so typing, copying and every keyboard layout just work.
void Flyout::placeEdit(const Device& d) {
    const RectF r = flip({kPad + 42, 11 + 7, kInner - 50, 20});
    const int x = int(r.X * scale), y = int((r.Y - scroll) * scale), w = int(r.Width * scale), h = int(r.Height * scale);
    if (!edit) {
        edit = CreateWindowExW(text::rightToLeft() ? WS_EX_RTLREADING | WS_EX_RIGHT : 0, L"EDIT", d.name.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                               x, y, w, h, window, nullptr, GetModuleHandleW(nullptr), nullptr);
        editFont = CreateFontW(-int(15 * scale), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        SendMessageW(edit, WM_SETFONT, WPARAM(editFont), TRUE);
        SendMessageW(edit, EM_SETLIMITTEXT, 60, 0);
        const auto real = std::find_if(data.all.begin(), data.all.end(), [&](const Device& o) { return o.key == d.key; });
        if (real != data.all.end()) SendMessageW(edit, EM_SETCUEBANNER, TRUE, LPARAM(real->name.c_str()));
    } else SetWindowPos(edit, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

void Flyout::saveName() {
    wchar_t typed[64]{};
    GetWindowTextW(edit, typed, 64);
    wstring name = typed;
    for (auto& c : name) if (c < 32) c = L' ';
    const auto real = std::find_if(data.all.begin(), data.all.end(), [&](const Device& o) { return o.key == deviceKey; });
    // Nothing, or the real name, goes back to the real name.
    if (name.find_first_not_of(L' ') == wstring::npos || (real != data.all.end() && name == real->name)) name.clear();
    const auto saved = data.settings.names.find(deviceKey);
    if ((saved == data.settings.names.end() ? wstring() : saved->second) == name) return;
    if (name.empty()) data.settings.names.erase(deviceKey);
    else data.settings.names[deviceKey] = name;
    data.changed();
}

// Saves the name and takes the text box away.
void Flyout::commitName() {
    if (!edit) return;
    saveName();
    const HWND old = edit;
    edit = nullptr;
    DestroyWindow(old);
    DeleteObject(editFont);
    editFont = nullptr;
}
