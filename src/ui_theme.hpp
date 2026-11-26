#pragma once

#include <windows.h>

#include <string_view>

namespace mt::ui {

struct Palette {
    static constexpr COLORREF kBg           = RGB(0x11, 0x12, 0x14);
    static constexpr COLORREF kSurface      = RGB(0x18, 0x1A, 0x1D);
    static constexpr COLORREF kSurfaceHover = RGB(0x21, 0x24, 0x29);
    static constexpr COLORREF kSurfacePress = RGB(0x2A, 0x2E, 0x35);
    static constexpr COLORREF kBorder       = RGB(0x27, 0x2B, 0x31);
    static constexpr COLORREF kBorderFocus  = RGB(0x43, 0x4A, 0x54);

    static constexpr COLORREF kTextPrimary   = RGB(0xEA, 0xEC, 0xEF);
    static constexpr COLORREF kTextSecondary = RGB(0x9A, 0xA1, 0xAC);
    static constexpr COLORREF kTextMuted     = RGB(0x66, 0x6E, 0x7A);

    static constexpr COLORREF kPrimaryBg      = RGB(0xEA, 0xEC, 0xEF);
    static constexpr COLORREF kPrimaryBgHover = RGB(0xFF, 0xFF, 0xFF);
    static constexpr COLORREF kPrimaryBgPress = RGB(0xD3, 0xD7, 0xDD);
    static constexpr COLORREF kPrimaryInk     = RGB(0x11, 0x12, 0x14);

    static constexpr COLORREF kAccentOk   = RGB(0x84, 0xC9, 0x14);
    static constexpr COLORREF kAccentBusy = RGB(0xD9, 0xA0, 0x43);
    static constexpr COLORREF kAccentErr  = RGB(0xD9, 0x5C, 0x5C);
};

enum class ButtonKind {
    Primary,
    Secondary,
    Selector,
    IconSwap,
    IconSettings,
    IconCopy,
    Checkbox,
};

enum class StatusTone {
    Ready,
    Busy,
    Error,
};

struct ThemeResources {
    HBRUSH bg_brush{nullptr};
    HBRUSH surface_brush{nullptr};
    HFONT font_body{nullptr};
    HFONT font_ui{nullptr};
    HFONT font_small{nullptr};
    HFONT font_mono{nullptr};

    void init(HWND hwnd);
    void destroy();
};

int dpi_scale(HWND hwnd, int px);
void apply_dark_window_chrome(HWND hwnd);
void apply_dark_scrollbar(HWND hwnd);

void fill_rounded_rect(
    HDC hdc,
    const RECT& rc,
    int radius,
    COLORREF fill,
    COLORREF border);

void draw_button(
    HDC hdc,
    HWND hwnd,
    const RECT& rc,
    ButtonKind kind,
    std::wstring_view text,
    bool hovered,
    bool pressed,
    bool focused,
    bool checked,
    HFONT font);

void draw_status_dot(HDC hdc, int cx, int cy, int diameter, StatusTone tone);

} // namespace mt::ui
