// The one place to control BattRing: a small panel above the tray icon. It draws itself, so it opens at once and costs
// nothing while it is closed.
#pragma once
#include <windows.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "Batteries.h"
#include "Batteries.h"
#include "taskbar/Accessible.h"
#include "taskbar/Rings.h"

class Flyout : private AccessibleSource {
public:
    // What the panel shows and changes. All of it belongs to the taskbar window, on the same thread.
    struct Data {
        batteries::Settings& settings;
        const std::vector<batteries::Device>& all;
        const bool& ready;
        const bool& dark;
        std::function<void()> changed; // saves the settings and applies them
        std::function<void()> exit;
    };
    explicit Flyout(Data d) : data(std::move(d)), accessible(*this) {}

    void toggle(const RECT& icon);
    void hide();
    void refresh(); // devices, settings or the theme may have changed
    bool isOpen() const { return window && IsWindowVisible(window); }
    bool translate(const MSG& message); // true if it was a key for the panel

private:
    friend struct FlyoutTest;
    using RectF = Gdiplus::RectF;
    using Color = Gdiplus::Color;
    using wstring = std::wstring;
    using Action = std::function<void()>;
    enum class Page { Main, Options, Device };
    enum class Kind { Button, Switch, Choice };
    struct Item { wstring id, name; RectF box; Kind kind; bool on; Action act; };
    struct Option { wstring label, name; bool glyph = false; };

    static LRESULT CALLBACK procedure(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(HWND, UINT, WPARAM, LPARAM);
    bool create();
    void change(const std::function<void(batteries::Settings&)>& edit);
    void open(Page next, const wstring& device = {});
    void compose();
    float content();
    void press(int index);
    void move(int step);
    int find(POINT client) const;
    int focusIndex() const;
    void checkNow();

    // Pages. Each returns where it ends.
    float mainPage();
    float optionsPage();
    float devicePage();
    float deviceBlock(const batteries::Device& device, float y);
    float places(float y);
    void header(const wstring& title);
    void placeEdit(const batteries::Device& device);
    void saveName();
    void commitName();

    // Building blocks. All sizes are in 96ths of an inch, and everything mirrors itself for Arabic.
    enum class Align { Start, Middle, End };
    Color ink(BYTE alpha = 255) const;
    Color accent(BYTE alpha = 255) const;
    Color onAccent() const;
    RectF flip(RectF r) const;
    void box(RectF r, Color c, float radius);
    void outline(RectF r, Color c, float radius, float width);
    void words(const wstring& s, RectF r, float size, BYTE alpha = 255, Align align = Align::Start, bool strong = false);
    void words(const wstring& s, RectF r, float size, Color c, Align align, bool strong);
    void glyph(wchar_t code, RectF r, float size, Color c);
    void ring(const batteries::Battery& b, float x, float y, float size, bool faded);
    bool item(wstring id, wstring name, RectF r, Kind kind, bool on, Action act); // true while the mouse is over it
    void toggleRow(float& y, const wstring& label, const wchar_t* id, bool on, Action act);
    void choiceRow(float& y, const wstring& label, const wchar_t* id, const std::vector<Option>& options, int chosen, float width,
                   const std::function<void(int)>& act);

    HWND accessibleWindow() const override { return window; }
    int accessibleCount() const override { return int(items.size()); }
    int accessibleFocus() const override { return focusIndex(); }
    AccessibleItem accessibleItem(int index) const override;
    void accessiblePress(int index) override { press(index); }

    Data data;
    Accessible accessible;
    HWND window = nullptr, edit = nullptr;
    HFONT editFont = nullptr;
    HBRUSH editBrush = nullptr;
    RECT anchor{};
    ULONGLONG closedAt = 0;
    float scale = 1, height = 0, scroll = 0;
    Page page = Page::Main;
    wstring deviceKey, hot, focus, notice;
    wstring refused; // the place that was just pressed but has to stay on
    bool keyboard = false, mirrored = true;
    std::vector<batteries::Device> devices; // named and in order
    std::vector<Item> items;
    std::map<wstring, std::unique_ptr<Gdiplus::Bitmap>> ringCache;
    std::unique_ptr<Gdiplus::Bitmap> picture;
    Gdiplus::Graphics* g = nullptr; // null while only measuring
};
