#include "win32_util.hpp"

#include <cstring>
#include <vector>

namespace mt {

std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string wide_to_utf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::optional<std::wstring> get_clipboard_text(HWND owner) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner)) {
            std::optional<std::wstring> result;
            HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
            if (hdata) {
                const auto* ptr = static_cast<const wchar_t*>(GlobalLock(hdata));
                if (ptr) {
                    result = std::wstring(ptr);
                    GlobalUnlock(hdata);
                }
            }
            CloseClipboard();
            return result;
        }
        Sleep(15);
    }
    return std::nullopt;
}

bool set_clipboard_text(HWND owner, std::wstring_view text) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner)) {
            EmptyClipboard();
            const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
            HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (!hmem) {
                CloseClipboard();
                return false;
            }
            auto* dst = static_cast<wchar_t*>(GlobalLock(hmem));
            if (dst) {
                std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
                dst[text.size()] = L'\0';
                GlobalUnlock(hmem);
                SetClipboardData(CF_UNICODETEXT, hmem);
                CloseClipboard();
                return true;
            }
            GlobalFree(hmem);
            CloseClipboard();
            return false;
        }
        Sleep(15);
    }
    return false;
}

namespace {

INPUT make_key_input(WORD vk, bool key_up) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.dwFlags = key_up ? KEYEVENTF_KEYUP : 0;
    return in;
}

void release_held_modifiers() {
    std::vector<INPUT> events;
    constexpr WORD kMods[] = {
        VK_MENU, VK_LMENU, VK_RMENU,
        VK_CONTROL, VK_LCONTROL, VK_RCONTROL,
        VK_SHIFT, VK_LSHIFT, VK_RSHIFT,
        VK_LWIN, VK_RWIN
    };
    for (WORD vk : kMods) {
        if ((GetAsyncKeyState(vk) & 0x8000) != 0) {
            events.push_back(make_key_input(vk, true));
        }
    }
    if (!events.empty()) {
        SendInput(static_cast<UINT>(events.size()), events.data(), sizeof(INPUT));
        Sleep(20);
    }
}

} // namespace

std::optional<std::wstring> capture_selected_text(HWND owner) {
    const auto saved_clipboard = get_clipboard_text(owner);
    const DWORD seq_before = GetClipboardSequenceNumber();

    release_held_modifiers();

    INPUT inputs[4] = {
        make_key_input(VK_CONTROL, false),
        make_key_input('C', false),
        make_key_input('C', true),
        make_key_input(VK_CONTROL, true),
    };
    SendInput(4, inputs, sizeof(INPUT));

    bool changed = false;
    for (int i = 0; i < 18; ++i) {
        Sleep(15);
        if (GetClipboardSequenceNumber() != seq_before) {
            changed = true;
            break;
        }
    }

    if (!changed) return std::nullopt;

    auto captured = get_clipboard_text(owner);
    if (saved_clipboard.has_value()) {
        set_clipboard_text(owner, *saved_clipboard);
    }
    return captured;
}

void send_ctrl_v() {
    release_held_modifiers();
    INPUT inputs[4] = {
        make_key_input(VK_CONTROL, false),
        make_key_input('V', false),
        make_key_input('V', true),
        make_key_input(VK_CONTROL, true),
    };
    SendInput(4, inputs, sizeof(INPUT));
}

POINT clamp_popup_to_monitor(POINT anchor, int width, int height) {
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return anchor;

    const RECT& wa = mi.rcWork;
    int x = anchor.x + 12;
    int y = anchor.y + 16;

    if (x + width > wa.right) x = wa.right - width - 8;
    if (y + height > wa.bottom) y = anchor.y - height - 16;
    if (x < wa.left) x = wa.left + 8;
    if (y < wa.top) y = wa.top + 8;

    return {x, y};
}

} // namespace mt
