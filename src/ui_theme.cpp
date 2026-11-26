#include "ui_theme.hpp"

#include <dwmapi.h>
#include <uxtheme.h>

#include <algorithm>

namespace mt::ui {

int dpi_scale(HWND hwnd, int px) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    if (dpi == 0) dpi = 96;
    return MulDiv(px, static_cast<int>(dpi), 96);
}

void ThemeResources::init(HWND hwnd) {
    destroy();
    bg_brush = CreateSolidBrush(Palette::kBg);
    surface_brush = CreateSolidBrush(Palette::kSurface);

    auto make_font = [&](int px, int weight, const wchar_t* face) {
        return CreateFontW(
            -dpi_scale(hwnd, px), 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face);
    };

    font_body = make_font(15, FW_NORMAL, L"Segoe UI");
    font_ui = make_font(13, FW_SEMIBOLD, L"Segoe UI");
    font_small = make_font(12, FW_NORMAL, L"Segoe UI");
    font_mono = make_font(12, FW_NORMAL, L"Consolas");
}

void ThemeResources::destroy() {
    auto del = [](auto& obj) {
        if (obj) {
            DeleteObject(obj);
            obj = nullptr;
        }
    };
    del(bg_brush);
    del(surface_brush);
    del(font_body);
    del(font_ui);
    del(font_small);
    del(font_mono);
}

void apply_dark_window_chrome(HWND hwnd) {
    BOOL dark = TRUE;
    DWORD corner = 2;
    COLORREF caption = Palette::kBg;
    COLORREF text = Palette::kTextSecondary;
    COLORREF border = Palette::kBorder;

    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    DwmSetWindowAttribute(hwnd, 33, &corner, sizeof(corner));
    DwmSetWindowAttribute(hwnd, 34, &border, sizeof(border));
    DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption));
    DwmSetWindowAttribute(hwnd, 36, &text, sizeof(text));
}

void apply_dark_scrollbar(HWND hwnd) {
    SetWindowTheme(hwnd, L"DarkMode_Explorer", nullptr);
}

void fill_rounded_rect(
    HDC hdc,
    const RECT& rc,
    int radius,
    COLORREF fill,
    COLORREF border) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_br = SelectObject(hdc, br);
    HGDIOBJ old_pen = SelectObject(hdc, pen);

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);

    SelectObject(hdc, old_pen);
    SelectObject(hdc, old_br);
    DeleteObject(pen);
    DeleteObject(br);
}

namespace {

void draw_swap_icon(HDC hdc, const RECT& rc, int s, COLORREF color) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int hw = std::max(5, s * 6 / 10);
    const int dy = std::max(3, s * 3 / 10);
    const int ah = std::max(3, s * 3 / 10);

    HPEN pen = CreatePen(PS_SOLID, std::max(1, s / 8), color);
    HGDIOBJ old = SelectObject(hdc, pen);

    MoveToEx(hdc, cx - hw, cy - dy, nullptr);
    LineTo(hdc, cx + hw, cy - dy);
    MoveToEx(hdc, cx + hw - ah, cy - dy - ah, nullptr);
    LineTo(hdc, cx + hw, cy - dy);
    LineTo(hdc, cx + hw - ah, cy - dy + ah);

    MoveToEx(hdc, cx + hw, cy + dy, nullptr);
    LineTo(hdc, cx - hw, cy + dy);
    MoveToEx(hdc, cx - hw + ah, cy + dy - ah, nullptr);
    LineTo(hdc, cx - hw, cy + dy);
    LineTo(hdc, cx - hw + ah, cy + dy + ah);

    SelectObject(hdc, old);
    DeleteObject(pen);
}

void draw_sliders_icon(HDC hdc, const RECT& rc, int s, COLORREF color) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int hw = std::max(6, s * 6 / 10);
    const int gap = std::max(4, s * 4 / 10);
    const int r = std::max(2, s / 6);

    HPEN pen = CreatePen(PS_SOLID, std::max(1, s / 8), color);
    HBRUSH br = CreateSolidBrush(Palette::kSurface);
    HGDIOBJ old_p = SelectObject(hdc, pen);
    HGDIOBJ old_b = SelectObject(hdc, br);

    const int ys[3] = {cy - gap, cy, cy + gap};
    const int kx[3] = {cx - hw / 3, cx + hw / 3, cx - hw / 6};
    for (int i = 0; i < 3; ++i) {
        MoveToEx(hdc, cx - hw, ys[i], nullptr);
        LineTo(hdc, cx + hw, ys[i]);
        Ellipse(hdc, kx[i] - r, ys[i] - r, kx[i] + r + 1, ys[i] + r + 1);
    }

    SelectObject(hdc, old_b);
    SelectObject(hdc, old_p);
    DeleteObject(br);
    DeleteObject(pen);
}

void draw_chevron_down(HDC hdc, int cx, int cy, int size, COLORREF color) {
    HPEN pen = CreatePen(PS_SOLID, std::max(1, size / 5), color);
    HGDIOBJ old = SelectObject(hdc, pen);
    MoveToEx(hdc, cx - size / 2, cy - size / 4, nullptr);
    LineTo(hdc, cx, cy + size / 4);
    LineTo(hdc, cx + size / 2, cy - size / 4);
    SelectObject(hdc, old);
    DeleteObject(pen);
}

void draw_copy_icon(HDC hdc, const RECT& rc, int s, COLORREF color, COLORREF fill_bg) {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int w = std::max(7, s * 7 / 10);
    const int h = std::max(8, s * 8 / 10);
    const int off = std::max(2, s / 4);

    HPEN pen = CreatePen(PS_SOLID, std::max(1, s / 9), color);
    HBRUSH br = CreateSolidBrush(fill_bg);
    HGDIOBJ old_p = SelectObject(hdc, pen);
    HGDIOBJ old_b = SelectObject(hdc, br);

    int bx = cx - w / 2 - off / 2;
    int by = cy - h / 2 - off / 2;
    RoundRect(hdc, bx, by, bx + w, by + h, 3, 3);

    int fx = cx - w / 2 + off / 2;
    int fy = cy - h / 2 + off / 2;
    RoundRect(hdc, fx, fy, fx + w, fy + h, 3, 3);

    SelectObject(hdc, old_b);
    SelectObject(hdc, old_p);
    DeleteObject(br);
    DeleteObject(pen);
}

} // namespace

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
    HFONT font) {
    const COLORREF parent_bg = (kind == ButtonKind::IconCopy) ? Palette::kSurface : Palette::kBg;
    HBRUSH bg = CreateSolidBrush(parent_bg);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    const int radius = dpi_scale(hwnd, 6);
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ old_font = SelectObject(hdc, font);

    if (kind == ButtonKind::IconCopy) {
        COLORREF fill = pressed ? Palette::kSurfacePress : (hovered ? Palette::kSurfaceHover : Palette::kSurface);
        COLORREF border = (hovered || pressed) ? Palette::kBorder : Palette::kSurface;
        fill_rounded_rect(hdc, rc, dpi_scale(hwnd, 4), fill, border);
        COLORREF ink = (hovered || pressed) ? Palette::kTextPrimary : Palette::kTextMuted;
        draw_copy_icon(hdc, rc, dpi_scale(hwnd, 12), ink, fill);
        SelectObject(hdc, old_font);
        return;
    }

    if (kind == ButtonKind::Checkbox) {
        const int box_sz = dpi_scale(hwnd, 16);
        const int by = (rc.top + rc.bottom - box_sz) / 2;
        RECT box{rc.left, by, rc.left + box_sz, by + box_sz};

        COLORREF fill = checked ? Palette::kPrimaryBg : (hovered ? Palette::kSurfaceHover : Palette::kSurface);
        COLORREF border = checked ? Palette::kPrimaryBg : (hovered ? Palette::kBorderFocus : Palette::kBorder);
        fill_rounded_rect(hdc, box, dpi_scale(hwnd, 4), fill, border);

        if (checked) {
            HPEN pen = CreatePen(PS_SOLID, std::max(2, dpi_scale(hwnd, 2)), Palette::kPrimaryInk);
            HGDIOBJ old_p = SelectObject(hdc, pen);
            MoveToEx(hdc, box.left + box_sz * 24 / 100, box.top + box_sz * 52 / 100, nullptr);
            LineTo(hdc, box.left + box_sz * 44 / 100, box.top + box_sz * 72 / 100);
            LineTo(hdc, box.left + box_sz * 78 / 100, box.top + box_sz * 30 / 100);
            SelectObject(hdc, old_p);
            DeleteObject(pen);
        }

        RECT tr = rc;
        tr.left += box_sz + dpi_scale(hwnd, 10);
        SetTextColor(hdc, hovered ? Palette::kTextPrimary : Palette::kTextSecondary);
        DrawTextW(hdc, text.data(), static_cast<int>(text.size()), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(hdc, old_font);
        return;
    }

    COLORREF fill = Palette::kSurface;
    COLORREF border = focused ? Palette::kBorderFocus : Palette::kBorder;
    COLORREF ink = Palette::kTextPrimary;

    if (kind == ButtonKind::Primary) {
        fill = pressed ? Palette::kPrimaryBgPress : (hovered ? Palette::kPrimaryBgHover : Palette::kPrimaryBg);
        border = fill;
        ink = Palette::kPrimaryInk;
    } else {
        fill = pressed ? Palette::kSurfacePress : (hovered ? Palette::kSurfaceHover : Palette::kSurface);
        if (hovered || focused) border = Palette::kBorderFocus;
        ink = (kind == ButtonKind::IconSwap || kind == ButtonKind::IconSettings)
                  ? (hovered ? Palette::kTextPrimary : Palette::kTextSecondary)
                  : Palette::kTextPrimary;
    }

    fill_rounded_rect(hdc, rc, radius, fill, border);

    if (kind == ButtonKind::IconSwap) {
        draw_swap_icon(hdc, rc, dpi_scale(hwnd, 12), ink);
    } else if (kind == ButtonKind::IconSettings) {
        draw_sliders_icon(hdc, rc, dpi_scale(hwnd, 12), ink);
    } else if (kind == ButtonKind::Selector) {
        RECT tr = rc;
        tr.left += dpi_scale(hwnd, 10);
        tr.right -= dpi_scale(hwnd, 24);
        SetTextColor(hdc, ink);
        DrawTextW(hdc, text.data(), static_cast<int>(text.size()), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        draw_chevron_down(hdc, rc.right - dpi_scale(hwnd, 13), (rc.top + rc.bottom) / 2, dpi_scale(hwnd, 8), Palette::kTextMuted);
    } else {
        RECT tr = rc;
        SetTextColor(hdc, ink);
        DrawTextW(hdc, text.data(), static_cast<int>(text.size()), &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, old_font);
}

void draw_status_dot(HDC hdc, int cx, int cy, int diameter, StatusTone tone) {
    COLORREF c = Palette::kAccentOk;
    if (tone == StatusTone::Busy) c = Palette::kAccentBusy;
    else if (tone == StatusTone::Error) c = Palette::kAccentErr;

    HBRUSH br = CreateSolidBrush(c);
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ old_b = SelectObject(hdc, br);
    HGDIOBJ old_p = SelectObject(hdc, pen);
    int r = diameter / 2;
    Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(hdc, old_p);
    SelectObject(hdc, old_b);
    DeleteObject(pen);
    DeleteObject(br);
}

} // namespace mt::ui
