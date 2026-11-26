#pragma once

#include <windows.h>

#include <optional>
#include <string>
#include <string_view>

namespace mt {

std::wstring utf8_to_wide(std::string_view utf8);
std::string wide_to_utf8(std::wstring_view wide);
std::optional<std::wstring> get_clipboard_text(HWND owner);
bool set_clipboard_text(HWND owner, std::wstring_view text);
std::optional<std::wstring> capture_selected_text(HWND owner);
void send_ctrl_v();
POINT clamp_popup_to_monitor(POINT anchor, int width, int height);

} // namespace mt
