// Draws the battery rings for the taskbar and the Quick Settings panel. Icons are vector code, measured in ring diameters around the ring centre.
#pragma once
#include <windows.h>
#include <objidl.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
using std::max;
using std::min;
#include <gdiplus.h>
#include "Batteries.h"
#include "Text.h"

namespace rings {

using namespace Gdiplus;
using batteries::Battery;
using batteries::Icon;

inline constexpr float kStroke = 0.105f, kIconScale = 1.7f;
inline constexpr int kSuperSample = 4; // keeps the small cut-outs smooth

struct Colour { BYTE r, g, b; };
inline constexpr Colour kColours[] = {{48, 209, 88}, {10, 132, 255}, {191, 90, 242}, {255, 159, 10}}; // one past the end is black or white

struct Style {
    BYTE shade = 255;   // brightness of icons and the empty part of the ring: white on dark, black on light
    DWORD colour = 0;
    bool text = true;
    float size = 1;
};

// Fills a rounded rectangle.
inline void fill(Graphics& g, const Brush& brush, float x, float y, float w, float h, float radius) {
    const float d = min(2 * radius, min(w, h));
    GraphicsPath path;
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
    g.FillPath(&brush, &path);
}

// Runs a drawing step that erases instead of painting.
template <class Shape> void cut(Graphics& g, Shape shape) {
    const SolidBrush clear(Color(0, 0, 0, 0));
    g.SetCompositingMode(CompositingModeSourceCopy);
    shape(clear);
    g.SetCompositingMode(CompositingModeSourceOver);
}

inline void drawIcon(Graphics& g, Icon icon, const Brush& white) {
    switch (icon) {
        case Icon::LeftPod:
        case Icon::RightPod: {
            if (icon == Icon::RightPod) g.ScaleTransform(-1, 1);
            fill(g, white, -0.055f, -0.02f, 0.066f, 0.175f, 0.025f);
            const auto state = g.Save();
            g.TranslateTransform(0.005f, -0.065f);
            g.RotateTransform(25);
            cut(g, [&](const Brush& b) { g.FillEllipse(&b, -0.115f, -0.102f, 0.23f, 0.204f); });
            g.FillEllipse(&white, -0.097f, -0.084f, 0.194f, 0.168f);
            cut(g, [&](const Brush& b) { g.FillEllipse(&b, -0.042f, -0.024f, 0.056f, 0.04f); });
            g.Restore(state);
            break;
        }
        case Icon::Case:
            fill(g, white, -0.165f, -0.15f, 0.33f, 0.30f, 0.09f);
            cut(g, [&](const Brush& b) {
                g.FillRectangle(&b, -0.17f, -0.068f, 0.34f, 0.02f);
                fill(g, b, -0.07f, -0.078f, 0.14f, 0.04f, 0.02f);
            });
            break;
        case Icon::Headset: {
            const Pen band(&white, 0.035f);
            g.DrawArc(&band, -0.13f, -0.14f, 0.26f, 0.28f, 180, 180);
            fill(g, white, -0.165f, -0.015f, 0.085f, 0.155f, 0.035f);
            fill(g, white, 0.08f, -0.015f, 0.085f, 0.155f, 0.035f);
            break;
        }
        case Icon::Mouse:
            fill(g, white, -0.1f, -0.16f, 0.2f, 0.32f, 0.1f);
            cut(g, [&](const Brush& b) { fill(g, b, -0.014f, -0.115f, 0.028f, 0.085f, 0.014f); });
            break;
        case Icon::Keyboard:
            fill(g, white, -0.19f, -0.11f, 0.38f, 0.22f, 0.04f);
            cut(g, [&](const Brush& b) {
                for (int y = 0; y < 2; ++y)
                    for (int x = 0; x < 4; ++x) g.FillRectangle(&b, -0.145f + x * 0.08f, -0.072f + y * 0.056f, 0.05f, 0.03f);
                g.FillRectangle(&b, -0.095f, 0.044f, 0.19f, 0.03f);
            });
            break;
        case Icon::Other: // a plain battery
            fill(g, white, -0.17f, -0.09f, 0.3f, 0.18f, 0.04f);
            fill(g, white, 0.145f, -0.04f, 0.03f, 0.08f, 0.012f);
            cut(g, [&](const Brush& b) { fill(g, b, -0.142f, -0.062f, 0.244f, 0.124f, 0.02f); });
            fill(g, white, -0.122f, -0.042f, 0.12f, 0.084f, 0.01f);
            break;
    }
}

inline void drawRing(Graphics& g, const Battery& b, Style style) {
    const BYTE shade = style.shade;
    const Colour own = style.colour < std::size(kColours) ? kColours[style.colour] : Colour{shade, shade, shade}, red{255, 69, 58};
    const BYTE alpha = b.live ? 255 : 120;
    const float r = (1 - kStroke) / 2;
    const Pen track(Color(b.live ? 60 : 45, shade, shade, shade), kStroke);
    g.DrawEllipse(&track, -r, -r, 2 * r, 2 * r);

    // A level such as Medium has no percentage, so it colours the whole ring instead of inventing one.
    const float sweep = !b.known ? 0 : b.percent < 0 ? 360 : b.percent * 3.6f;
    if (sweep > 0) {
        const Colour c = b.low && !b.charging ? red : own;
        Pen arc(Color(alpha, c.r, c.g, c.b), kStroke);
        arc.SetStartCap(LineCapRound);
        arc.SetEndCap(LineCapRound);
        g.DrawArc(&arc, -r, -r, 2 * r, 2 * r, -90, min(359.9f, sweep));
    }
    if (b.charging) {
        // A bolt in a gap at the top of the ring.
        const PointF bolt[]{{0.035f, -0.17f}, {-0.095f, 0.025f}, {-0.015f, 0.025f}, {-0.035f, 0.17f}, {0.095f, -0.03f}, {0.015f, -0.03f}};
        PointF points[6];
        for (int i = 0; i < 6; ++i) points[i] = {bolt[i].X, bolt[i].Y - r + 0.03f};
        cut(g, [&](const Brush& clear) { g.FillEllipse(&clear, -0.17f, -r - 0.17f, 0.34f, 0.36f); });
        const SolidBrush brush(Color(255, own.r, own.g, own.b));
        g.FillPolygon(&brush, points, 6);
    }
    g.ScaleTransform(kIconScale, kIconScale);
    const SolidBrush ink(Color(alpha, shade, shade, shade));
    drawIcon(g, b.icon, ink);
}

// One ring on a transparent square.
inline std::unique_ptr<Bitmap> drawSingle(const Battery& b, int size, Style style) {
    const int large = size * kSuperSample;
    Bitmap big(large, large, PixelFormat32bppPARGB);
    {
        Graphics g(&big);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        // Leave room above the ring for the charging bolt.
        g.TranslateTransform(large / 2.f, large * 0.54f);
        g.ScaleTransform(large * 0.92f, large * 0.92f);
        drawRing(g, b, style);
    }
    auto ring = std::make_unique<Bitmap>(size, size, PixelFormat32bppPARGB);
    Graphics g(ring.get());
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.DrawImage(&big, Rect(0, 0, size, size));
    return ring;
}

inline int barWidth(size_t count, float scale, float size) { return max(1, int(std::lround((count * 42 * size + 4) * scale))); }

// The whole strip: a row of rings with the text underneath.
inline std::unique_ptr<Bitmap> drawBar(const std::vector<Battery>& items, int height, float screen, Style style) {
    const float scale = screen * style.size;
    const int width = barWidth(items.size(), screen, style.size), q = kSuperSample;
    const float pitch = 42 * scale, first = width / 2.f - (items.size() - 1) * pitch / 2;
    const float middle = height / 2.f - (style.text ? 5.5f * scale : 0), diameter = (style.text ? 28 : 34) * scale;
    const float textY = height / 2.f + 16.5f * scale, fontSize = 11.5f * scale;

    Bitmap big(width * q, height * q, PixelFormat32bppPARGB);
    {
        Graphics g(&big);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        for (size_t i = 0; i < items.size(); ++i) {
            g.ResetTransform();
            g.TranslateTransform((first + i * pitch) * q, middle * q);
            g.ScaleTransform(diameter * q, diameter * q);
            drawRing(g, items[i], style);
        }
    }
    auto bar = std::make_unique<Bitmap>(width, height, PixelFormat32bppARGB);
    Graphics g(bar.get());
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.DrawImage(&big, Rect(0, 0, width, height));
    if (!style.text) return bar;

    g.SetPixelOffsetMode(PixelOffsetModeDefault);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    const Font font(L"Segoe UI Semibold", fontSize, FontStyleRegular, UnitPixel);
    StringFormat format(StringFormat::GenericTypographic());
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetFormatFlags(format.GetFormatFlags() | StringFormatFlagsNoWrap | StringFormatFlagsNoClip);
    for (size_t i = 0; i < items.size(); ++i) {
        const BYTE alpha = items[i].live ? 255 : 140;
        const RectF place(first + (i - 0.5f) * pitch, textY - fontSize, pitch, fontSize * 2);
        const RectF shadow(place.X, place.Y + 1, place.Width, place.Height);
        const SolidBrush black(Color(alpha / 2, 0, 0, 0)), ink(Color(alpha, style.shade, style.shade, style.shade));
        const std::wstring words = text::level(items[i].text);
        if (style.shade) g.DrawString(words.c_str(), -1, &font, shadow, &format, &black);
        g.DrawString(words.c_str(), -1, &font, place, &format, &ink);
    }
    return bar;
}

// Shows a picture in a layered window.
inline void present(HWND window, Bitmap& image, POINT to) {
    HBITMAP bitmap = nullptr;
    if (image.GetHBITMAP(Color(0, 0, 0, 0), &bitmap) != Ok) return;
    const HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    const auto previous = SelectObject(memory, bitmap);
    POINT from{};
    SIZE size{LONG(image.GetWidth()), LONG(image.GetHeight())};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(window, screen, &to, &size, memory, &from, 0, &blend, ULW_ALPHA);
    SelectObject(memory, previous);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
}

// BattRing's own sign for the notification area: a ring around a bolt.
inline HICON trayIcon(BYTE shade) {
    Bitmap image(32, 32, PixelFormat32bppARGB);
    Graphics g(&image);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    Pen ring(Color(255, shade, shade, shade), 3.6f);
    ring.SetStartCap(LineCapRound);
    ring.SetEndCap(LineCapRound);
    g.DrawArc(&ring, 3.f, 3.f, 26.f, 26.f, -90.f, 290.f);
    const SolidBrush ink(Color(255, shade, shade, shade));
    const PointF bolt[]{{18.f, 5.5f}, {9.f, 18.f}, {15.f, 18.f}, {13.8f, 26.5f}, {23.f, 13.8f}, {16.8f, 13.8f}};
    g.FillPolygon(&ink, bolt, 6);
    HICON icon = nullptr;
    image.GetHICON(&icon);
    return icon;
}
} // namespace rings
