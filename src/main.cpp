#include "config.hpp"
#include "languages.hpp"
#include "resource.h"
#include "translate_client.hpp"
#include "ui_theme.hpp"
#include "updater.hpp"
#include "version.hpp"
#include "win32_util.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

namespace {

using mt::ui::ButtonKind;
using mt::ui::Palette;
using mt::ui::StatusTone;
using mt::ui::dpi_scale;

constexpr wchar_t kMainClass[] = L"MeTranslateMainWnd";
constexpr wchar_t kSettingsClass[] = L"MeTranslateSettingsWnd";
constexpr wchar_t kPickerClass[] = L"MeTranslatePickerWnd";
constexpr wchar_t kMutexName[] = L"Local\\MeTranslate_SingleInstance";

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT WM_STREAM_DELTA = WM_APP + 2;
constexpr UINT WM_STREAM_STATUS = WM_APP + 3;
constexpr UINT WM_STREAM_DONE = WM_APP + 4;
constexpr UINT WM_UPDATE_DONE = WM_APP + 5;

constexpr UINT_PTR TIMER_AUTO_TRANSLATE = 1;
constexpr UINT_PTR TIMER_GHOST_SCROLL = 2;

constexpr int HK_TRANSLATE_SEL = 1;
constexpr int HK_OPEN_POPUP = 2;
constexpr int HK_SWAP_LANGS = 3;

constexpr UINT ID_TRAY_OPEN = 1001;
constexpr UINT ID_TRAY_CLIPBOARD = 1002;
constexpr UINT ID_TRAY_SWAP = 1003;
constexpr UINT ID_TRAY_SETTINGS = 1004;
constexpr UINT ID_TRAY_UPDATES = 1005;
constexpr UINT ID_TRAY_EXIT = 1006;

constexpr int IDC_SRC_BTN = 2001;
constexpr int IDC_SWAP_BTN = 2002;
constexpr int IDC_DST_BTN = 2003;
constexpr int IDC_SETTINGS_BTN = 2004;
constexpr int IDC_INPUT_EDIT = 2005;
constexpr int IDC_OUTPUT_EDIT = 2006;
constexpr int IDC_TRANSLATE_BTN = 2007;
constexpr int IDC_COPY_BTN = 2008;
constexpr int IDC_REPLACE_BTN = 2009;
constexpr int IDC_COPY_SRC_BTN = 2010;
constexpr int IDC_COPY_DST_BTN = 2011;

constexpr int IDC_PICKER_LIST = 2501;

constexpr int IDC_SET_APIKEY = 3001;
constexpr int IDC_SET_ENDPOINT = 3002;
constexpr int IDC_SET_MAXTOK = 3003;
constexpr int IDC_SET_STREAM = 3004;
constexpr int IDC_SET_PIVOT = 3005;
constexpr int IDC_SET_AUTOCOPY = 3006;
constexpr int IDC_SET_AUTOTYPE = 3007;
constexpr int IDC_SET_HK_TR = 3008;
constexpr int IDC_SET_HK_POP = 3009;
constexpr int IDC_SET_HK_SWP = 3010;
constexpr int IDC_SET_CHECKUPD = 3011;
constexpr int IDC_SET_SAVE = 3012;
constexpr int IDC_SET_CANCEL = 3013;

struct StreamTextMsg {
    uint64_t generation;
    std::wstring text;
};

struct StreamDoneMsg {
    uint64_t generation;
    mt::TranslateResult result;
};

struct UpdateDoneMsg {
    bool open_on_available;
    mt::UpdateCheckResult result;
};

struct TranslateJob {
    uint64_t generation;
    mt::AppConfig config;
    std::string input_utf8;
};

struct ButtonMeta {
    ButtonKind kind{ButtonKind::Secondary};
    bool hovered{false};
    bool checked{false};
};

struct AppState {
    HINSTANCE hinst{nullptr};
    HWND hwnd{nullptr};
    HWND prev_foreground{nullptr};
    HWND settings_hwnd{nullptr};
    HWND picker_hwnd{nullptr};
    HWND picker_list{nullptr};
    bool picker_for_source{true};
    int picker_hover_idx{-1};

    HWND src_btn{nullptr};
    HWND swap_btn{nullptr};
    HWND dst_btn{nullptr};
    HWND settings_btn{nullptr};
    HWND input_edit{nullptr};
    HWND output_edit{nullptr};
    HWND translate_btn{nullptr};
    HWND copy_btn{nullptr};
    HWND replace_btn{nullptr};
    HWND copy_src_btn{nullptr};
    HWND copy_dst_btn{nullptr};

    RECT rc_input_card{};
    RECT rc_output_card{};
    RECT rc_status_area{};
    bool input_focused{false};
    bool show_input_ghost_scroll{false};
    bool show_output_ghost_scroll{false};

    mt::ui::ThemeResources theme;
    std::unordered_map<HWND, ButtonMeta> btn_meta;

    std::wstring status_text{L"Ready · Ctrl+Alt+T"};
    StatusTone status_tone{StatusTone::Ready};

    NOTIFYICONDATAW nid{};
    bool tray_added{false};
    bool suppress_input_change{false};

    std::filesystem::path config_path;
    mt::AppConfig config;
    mt::TranslateClient client;

    std::mutex job_mutex;
    std::condition_variable job_cv;
    std::optional<TranslateJob> pending_job;
    bool worker_stop{false};
    std::thread worker;

    std::atomic<uint64_t> generation{0};
    std::wstring accumulated_output;
    std::string last_submitted_key;
};

AppState* g_app = nullptr;

void layout_main_window(AppState* app, int cw, int ch);

std::wstring get_window_text_w(HWND hwnd) {
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
    return buf;
}

std::wstring format_lang_button_label(const std::string& code) {
    if (auto lang = mt::find_language(code)) {
        return mt::utf8_to_wide(std::string(lang->name) + "  ·  " + lang->bcp47);
    }
    return mt::utf8_to_wide(code);
}

void update_lang_buttons(AppState* app) {
    if (!app) return;
    SetWindowTextW(app->src_btn, format_lang_button_label(app->config.source_lang).c_str());
    SetWindowTextW(app->dst_btn, format_lang_button_label(app->config.target_lang).c_str());
    InvalidateRect(app->src_btn, nullptr, FALSE);
    InvalidateRect(app->dst_btn, nullptr, FALSE);
    InvalidateRect(app->hwnd, &app->rc_output_card, FALSE);
}

void set_status(AppState* app, const std::wstring& text, StatusTone tone) {
    if (!app) return;
    app->status_text = text;
    app->status_tone = tone;
    if (app->hwnd) InvalidateRect(app->hwnd, &app->rc_status_area, FALSE);
}

void set_input_text_silently(AppState* app, const std::wstring& text) {
    app->suppress_input_change = true;
    SetWindowTextW(app->input_edit, text.c_str());
    app->suppress_input_change = false;
    InvalidateRect(app->hwnd, &app->rc_input_card, FALSE);
}

LRESULT CALLBACK owner_btn_subclass_proc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref_data) {
    auto* app = reinterpret_cast<AppState*>(ref_data);
    auto it = app->btn_meta.find(hwnd);
    if (it != app->btn_meta.end()) {
        if (msg == WM_MOUSEMOVE) {
            if (!it->second.hovered) {
                it->second.hovered = true;
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (msg == WM_MOUSELEAVE) {
            if (it->second.hovered) {
                it->second.hovered = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (msg == WM_SETCURSOR) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

HWND create_dark_button(
    AppState* app,
    HWND parent,
    const wchar_t* text,
    int id,
    ButtonKind kind,
    bool checked = false) {
    HWND btn = CreateWindowExW(
        0, L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 10, 10,
        parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), app->hinst, nullptr);
    app->btn_meta[btn] = ButtonMeta{kind, false, checked};
    SetWindowSubclass(btn, owner_btn_subclass_proc, 10, reinterpret_cast<DWORD_PTR>(app));
    return btn;
}

void worker_loop(AppState* app) {
    while (true) {
        TranslateJob job;
        {
            std::unique_lock<std::mutex> lock(app->job_mutex);
            app->job_cv.wait(lock, [&]() { return app->worker_stop || app->pending_job.has_value(); });
            if (app->worker_stop) break;
            job = std::move(*app->pending_job);
            app->pending_job.reset();
        }

        HWND hwnd = app->hwnd;
        const uint64_t gen = job.generation;

        mt::TranslateCallbacks cbs;
        cbs.on_delta = [gen, hwnd](std::string_view delta) {
            auto* msg = new StreamTextMsg{gen, mt::utf8_to_wide(delta)};
            if (!PostMessageW(hwnd, WM_STREAM_DELTA, 0, reinterpret_cast<LPARAM>(msg))) delete msg;
        };
        cbs.on_status = [gen, hwnd](std::string_view st) {
            auto* msg = new StreamTextMsg{gen, mt::utf8_to_wide(st)};
            if (!PostMessageW(hwnd, WM_STREAM_STATUS, 0, reinterpret_cast<LPARAM>(msg))) delete msg;
        };

        mt::TranslateResult result = app->client.translate(job.config, job.input_utf8, cbs);
        auto* done_msg = new StreamDoneMsg{gen, std::move(result)};
        if (!PostMessageW(hwnd, WM_STREAM_DONE, 0, reinterpret_cast<LPARAM>(done_msg))) delete done_msg;
    }
}

void start_worker(AppState* app) {
    app->worker = std::thread(worker_loop, app);
}

void stop_worker(AppState* app) {
    app->generation.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(app->job_mutex);
        app->worker_stop = true;
        app->pending_job.reset();
    }
    app->client.cancel();
    app->job_cv.notify_all();
    if (app->worker.joinable()) app->worker.join();
}

void start_translation(AppState* app, bool force = true) {
    if (!app) return;
    KillTimer(app->hwnd, TIMER_AUTO_TRANSLATE);

    std::wstring input_w = get_window_text_w(app->input_edit);
    std::string input_utf8 = mt::wide_to_utf8(input_w);

    size_t first = input_utf8.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        app->generation.fetch_add(1, std::memory_order_acq_rel);
        app->client.cancel();
        app->last_submitted_key.clear();
        app->accumulated_output.clear();
        SetWindowTextW(app->output_edit, L"");
        set_status(app, L"Ready · Ctrl+Alt+T", StatusTone::Ready);
        return;
    }

    const std::string dedup_key = app->config.source_lang + "|" + app->config.target_lang + "|" + input_utf8;
    if (!force && dedup_key == app->last_submitted_key) return;
    app->last_submitted_key = dedup_key;

    app->accumulated_output.clear();
    SetWindowTextW(app->output_edit, L"");
    set_status(app, L"Translating", StatusTone::Busy);

    const uint64_t gen = app->generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    app->client.cancel();
    {
        std::lock_guard<std::mutex> lock(app->job_mutex);
        app->pending_job = TranslateJob{gen, app->config, std::move(input_utf8)};
    }
    app->job_cv.notify_one();
}

void show_popup_near_cursor(AppState* app, bool focus_input) {
    RECT rc{};
    GetWindowRect(app->hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    POINT pt{};
    GetCursorPos(&pt);
    POINT pos = mt::clamp_popup_to_monitor(pt, w, h);

    SetWindowPos(app->hwnd, HWND_TOPMOST, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    ShowWindow(app->hwnd, IsIconic(app->hwnd) ? SW_RESTORE : SW_SHOW);

    RECT crc{};
    GetClientRect(app->hwnd, &crc);
    if (crc.right > 0 && crc.bottom > 0) layout_main_window(app, crc.right, crc.bottom);
    UpdateWindow(app->hwnd);

    SetForegroundWindow(app->hwnd);
    if (focus_input) {
        SetFocus(app->input_edit);
        SendMessageW(app->input_edit, EM_SETSEL, 0, -1);
    }
}

void hide_popup(AppState* app) {
    KillTimer(app->hwnd, TIMER_AUTO_TRANSLATE);
    if (app->picker_hwnd && IsWindow(app->picker_hwnd)) DestroyWindow(app->picker_hwnd);
    ShowWindow(app->hwnd, SW_HIDE);
}

void swap_languages(AppState* app) {
    std::swap(app->config.source_lang, app->config.target_lang);
    update_lang_buttons(app);
    mt::save_config(app->config_path, app->config);

    std::wstring current_out = get_window_text_w(app->output_edit);
    if (!current_out.empty()) {
        set_input_text_silently(app, current_out);
        app->accumulated_output.clear();
        SetWindowTextW(app->output_edit, L"");
    }

    std::wstring label = mt::utf8_to_wide(app->config.source_lang + " -> " + app->config.target_lang);
    set_status(app, label, StatusTone::Ready);

    if (IsWindowVisible(app->hwnd) && !get_window_text_w(app->input_edit).empty()) {
        start_translation(app, true);
    }
}

LRESULT CALLBACK picker_list_subclass_proc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref_data) {
    auto* app = reinterpret_cast<AppState*>(ref_data);
    if (msg == WM_MOUSEMOVE) {
        LRESULT res = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lp);
        int idx = HIWORD(res) == 0 ? LOWORD(res) : -1;
        if (idx != app->picker_hover_idx) {
            app->picker_hover_idx = idx;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (msg == WM_MOUSELEAVE) {
        if (app->picker_hover_idx != -1) {
            app->picker_hover_idx = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        DestroyWindow(GetParent(hwnd));
        return 0;
    } else if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDC_PICKER_LIST, LBN_DBLCLK), reinterpret_cast<LPARAM>(hwnd));
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK picker_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* app = g_app;
    switch (msg) {
        case WM_CREATE: {
            mt::ui::apply_dark_window_chrome(hwnd);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            app->picker_list = CreateWindowExW(
                0, L"LISTBOX", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                1, 1, rc.right - 2, rc.bottom - 2,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PICKER_LIST)), app->hinst, nullptr);
            mt::ui::apply_dark_scrollbar(app->picker_list);
            SendMessageW(app->picker_list, LB_SETITEMHEIGHT, 0, dpi_scale(hwnd, 30));
            SetWindowSubclass(app->picker_list, picker_list_subclass_proc, 11, reinterpret_cast<DWORD_PTR>(app));

            const std::string& active_code = app->picker_for_source ? app->config.source_lang : app->config.target_lang;
            auto langs = mt::supported_languages();
            int sel_idx = 0;
            for (size_t i = 0; i < langs.size(); ++i) {
                std::wstring label = mt::utf8_to_wide(langs[i].name);
                SendMessageW(app->picker_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
                if (active_code == langs[i].code) sel_idx = static_cast<int>(i);
            }
            SendMessageW(app->picker_list, LB_SETCURSEL, static_cast<WPARAM>(sel_idx), 0);
            SetFocus(app->picker_list);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            HBRUSH bg = CreateSolidBrush(Palette::kSurface);
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);
            HBRUSH br = CreateSolidBrush(Palette::kBorderFocus);
            FrameRect(hdc, &rc, br);
            DeleteObject(br);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetBkColor(hdc, Palette::kSurface);
            SetTextColor(hdc, Palette::kTextPrimary);
            return reinterpret_cast<LRESULT>(app->theme.surface_brush);
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (!dis || dis->CtlID != IDC_PICKER_LIST || dis->itemID == static_cast<UINT>(-1)) break;

            auto langs = mt::supported_languages();
            if (dis->itemID >= langs.size()) break;
            const auto& lang = langs[dis->itemID];
            const std::string& active_code = app->picker_for_source ? app->config.source_lang : app->config.target_lang;
            const bool is_active = (active_code == lang.code);
            const bool is_hover = (static_cast<int>(dis->itemID) == app->picker_hover_idx) || ((dis->itemState & ODS_SELECTED) != 0);

            COLORREF bg_col = is_hover ? Palette::kSurfaceHover : Palette::kSurface;
            HBRUSH bg = CreateSolidBrush(bg_col);
            FillRect(dis->hDC, &dis->rcItem, bg);
            DeleteObject(bg);

            SetBkMode(dis->hDC, TRANSPARENT);
            HGDIOBJ old_font = SelectObject(dis->hDC, app->theme.font_ui);

            RECT tr = dis->rcItem;
            tr.left += dpi_scale(hwnd, 24);
            tr.right -= dpi_scale(hwnd, 58);

            if (is_active) {
                int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
                mt::ui::draw_status_dot(dis->hDC, dis->rcItem.left + dpi_scale(hwnd, 12), cy, dpi_scale(hwnd, 6), StatusTone::Ready);
            }

            std::wstring name_w = mt::utf8_to_wide(lang.name);
            SetTextColor(dis->hDC, is_active || is_hover ? Palette::kTextPrimary : Palette::kTextSecondary);
            DrawTextW(dis->hDC, name_w.c_str(), static_cast<int>(name_w.size()), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

            SelectObject(dis->hDC, app->theme.font_mono);
            RECT cr = dis->rcItem;
            cr.right -= dpi_scale(hwnd, 10);
            std::wstring code_w = mt::utf8_to_wide(lang.bcp47);
            SetTextColor(dis->hDC, Palette::kTextMuted);
            DrawTextW(dis->hDC, code_w.c_str(), static_cast<int>(code_w.size()), &cr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

            SelectObject(dis->hDC, old_font);
            return TRUE;
        }
        case WM_COMMAND: {
            if (LOWORD(wp) == IDC_PICKER_LIST && (HIWORD(wp) == LBN_SELCHANGE || HIWORD(wp) == LBN_DBLCLK)) {
                LRESULT idx = SendMessageW(app->picker_list, LB_GETCURSEL, 0, 0);
                auto langs = mt::supported_languages();
                if (idx >= 0 && static_cast<size_t>(idx) < langs.size()) {
                    const std::string chosen = langs[static_cast<size_t>(idx)].code;
                    if (app->picker_for_source) app->config.source_lang = chosen;
                    else app->config.target_lang = chosen;
                    update_lang_buttons(app);
                    mt::save_config(app->config_path, app->config);
                    if (!get_window_text_w(app->input_edit).empty()) start_translation(app, true);
                }
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wp) == WA_INACTIVE) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_DESTROY:
            if (app) {
                app->picker_hwnd = nullptr;
                app->picker_list = nullptr;
                app->picker_hover_idx = -1;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void open_language_picker(AppState* app, bool for_source) {
    if (app->picker_hwnd && IsWindow(app->picker_hwnd)) {
        bool same = (app->picker_for_source == for_source);
        DestroyWindow(app->picker_hwnd);
        if (same) return;
    }

    app->picker_for_source = for_source;
    app->picker_hover_idx = -1;

    HWND anchor = for_source ? app->src_btn : app->dst_btn;
    RECT brc{};
    GetWindowRect(anchor, &brc);

    int w = std::max(static_cast<int>(brc.right - brc.left), dpi_scale(app->hwnd, 220));
    int h = dpi_scale(app->hwnd, 280);
    POINT pt{brc.left, brc.bottom + dpi_scale(app->hwnd, 4)};

    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        if (pt.y + h > mi.rcWork.bottom) pt.y = brc.top - h - dpi_scale(app->hwnd, 4);
        if (pt.x + w > mi.rcWork.right) pt.x = mi.rcWork.right - w - 8;
        if (pt.x < mi.rcWork.left) pt.x = mi.rcWork.left + 8;
    }

    app->picker_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kPickerClass, L"",
        WS_POPUP | WS_VISIBLE,
        pt.x, pt.y, w, h,
        app->hwnd, nullptr, app->hinst, nullptr);
}

void layout_main_window(AppState* app, int cw, int ch) {
    const int pad = dpi_scale(app->hwnd, 16);
    const int gap = dpi_scale(app->hwnd, 12);
    const int sm_gap = dpi_scale(app->hwnd, 8);
    const int top_h = dpi_scale(app->hwnd, 32);
    const int btn_h = dpi_scale(app->hwnd, 32);
    const int copy_icon_sz = dpi_scale(app->hwnd, 22);
    const int card_hdr = dpi_scale(app->hwnd, 28);
    const int card_pad = dpi_scale(app->hwnd, 12);

    const int swap_w = dpi_scale(app->hwnd, 36);
    const int set_w = dpi_scale(app->hwnd, 36);
    int sel_w = (cw - pad * 2 - sm_gap * 3 - swap_w - set_w) / 2;
    if (sel_w < 80) sel_w = 80;

    int x = pad;
    int y = pad;
    MoveWindow(app->src_btn, x, y, sel_w, top_h, TRUE);
    x += sel_w + sm_gap;
    MoveWindow(app->swap_btn, x, y, swap_w, top_h, TRUE);
    x += swap_w + sm_gap;
    MoveWindow(app->dst_btn, x, y, sel_w, top_h, TRUE);
    x += sel_w + sm_gap;
    MoveWindow(app->settings_btn, x, y, set_w, top_h, TRUE);

    y += top_h + gap;
    const int bottom_reserved = gap + btn_h + pad;
    int avail_h = ch - y - bottom_reserved;
    if (avail_h < 120) avail_h = 120;
    int in_card_h = (avail_h - gap) * 44 / 100;
    int out_card_h = avail_h - gap - in_card_h;

    app->rc_input_card = {pad, y, cw - pad, y + in_card_h};
    MoveWindow(
        app->copy_src_btn,
        app->rc_input_card.right - card_pad - copy_icon_sz + dpi_scale(app->hwnd, 4),
        app->rc_input_card.top + dpi_scale(app->hwnd, 4),
        copy_icon_sz, copy_icon_sz, TRUE);
    MoveWindow(
        app->input_edit,
        app->rc_input_card.left + card_pad,
        app->rc_input_card.top + card_hdr,
        (app->rc_input_card.right - app->rc_input_card.left) - card_pad * 2,
        std::max(24, in_card_h - card_hdr - dpi_scale(app->hwnd, 10)),
        TRUE);

    y += in_card_h + gap;
    app->rc_output_card = {pad, y, cw - pad, y + out_card_h};
    MoveWindow(
        app->copy_dst_btn,
        app->rc_output_card.right - card_pad - copy_icon_sz + dpi_scale(app->hwnd, 4),
        app->rc_output_card.top + dpi_scale(app->hwnd, 4),
        copy_icon_sz, copy_icon_sz, TRUE);
    MoveWindow(
        app->output_edit,
        app->rc_output_card.left + card_pad,
        app->rc_output_card.top + card_hdr,
        (app->rc_output_card.right - app->rc_output_card.left) - card_pad * 2,
        std::max(24, out_card_h - card_hdr - dpi_scale(app->hwnd, 10)),
        TRUE);

    y += out_card_h + gap;

    const int replace_w = dpi_scale(app->hwnd, 92);
    const int copy_w = dpi_scale(app->hwnd, 72);
    const int run_w = dpi_scale(app->hwnd, 84);
    const bool show_run = !app->config.auto_translate_on_type;

    int right_x = cw - pad;
    right_x -= replace_w;
    MoveWindow(app->replace_btn, right_x, y, replace_w, btn_h, TRUE);

    right_x -= (sm_gap + copy_w);
    MoveWindow(app->copy_btn, right_x, y, copy_w, btn_h, TRUE);

    if (show_run) {
        right_x -= (sm_gap + run_w);
        MoveWindow(app->translate_btn, right_x, y, run_w, btn_h, TRUE);
        ShowWindow(app->translate_btn, SW_SHOW);
    } else {
        ShowWindow(app->translate_btn, SW_HIDE);
    }

    app->rc_status_area = {pad, y, right_x - sm_gap, y + btn_h};
    InvalidateRect(app->hwnd, nullptr, FALSE);
}

void paint_main_window(AppState* app, HDC hdc, const RECT& client) {
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    HGDIOBJ old_bmp = SelectObject(mem, bmp);

    FillRect(mem, &client, app->theme.bg_brush);

    const int radius = dpi_scale(app->hwnd, 8);
    const int card_pad = dpi_scale(app->hwnd, 12);

    mt::ui::fill_rounded_rect(
        mem, app->rc_input_card, radius,
        Palette::kSurface, app->input_focused ? Palette::kBorderFocus : Palette::kBorder);

    mt::ui::fill_rounded_rect(
        mem, app->rc_output_card, radius,
        Palette::kSurface, Palette::kBorder);

    auto draw_ghost_thumb = [&](HWND edit, const RECT& card, bool visible) {
        if (!visible || !edit) return;
        int total_lines = static_cast<int>(SendMessageW(edit, EM_GETLINECOUNT, 0, 0));
        RECT erc{};
        GetClientRect(edit, &erc);
        int line_h = std::max(1, dpi_scale(app->hwnd, 19));
        int vis_lines = std::max(1, static_cast<int>(erc.bottom / line_h));
        if (total_lines <= vis_lines) return;

        int first_vis = static_cast<int>(SendMessageW(edit, EM_GETFIRSTVISIBLELINE, 0, 0));
        int track_top = card.top + dpi_scale(app->hwnd, 28);
        int track_bot = card.bottom - dpi_scale(app->hwnd, 10);
        int track_h = std::max(12, track_bot - track_top);
        int thumb_h = std::clamp(track_h * vis_lines / total_lines, dpi_scale(app->hwnd, 20), track_h);
        int max_scroll = std::max(1, total_lines - vis_lines);
        int thumb_y = track_top + (track_h - thumb_h) * std::clamp(first_vis, 0, max_scroll) / max_scroll;

        int pill_w = std::max(3, dpi_scale(app->hwnd, 3));
        RECT pill{
            card.right - dpi_scale(app->hwnd, 6) - pill_w,
            thumb_y,
            card.right - dpi_scale(app->hwnd, 6),
            thumb_y + thumb_h
        };
        mt::ui::fill_rounded_rect(mem, pill, pill_w / 2 + 1, Palette::kBorderFocus, Palette::kBorderFocus);
    };

    draw_ghost_thumb(app->input_edit, app->rc_input_card, app->show_input_ghost_scroll);
    draw_ghost_thumb(app->output_edit, app->rc_output_card, app->show_output_ghost_scroll);

    SetBkMode(mem, TRANSPARENT);
    HGDIOBJ old_font = SelectObject(mem, app->theme.font_small);
    SetTextColor(mem, Palette::kTextMuted);

    const int icon_reserve = dpi_scale(app->hwnd, 28);
    RECT src_lbl = {
        app->rc_input_card.left + card_pad,
        app->rc_input_card.top + dpi_scale(app->hwnd, 6),
        app->rc_input_card.right - card_pad - icon_reserve,
        app->rc_input_card.top + dpi_scale(app->hwnd, 24)
    };
    DrawTextW(mem, L"Source", -1, &src_lbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    int char_count = GetWindowTextLengthW(app->input_edit);
    if (char_count > 0) {
        SelectObject(mem, app->theme.font_mono);
        std::wstring cnt = std::to_wstring(char_count);
        DrawTextW(mem, cnt.c_str(), static_cast<int>(cnt.size()), &src_lbl, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(mem, app->theme.font_small);
    }

    RECT dst_lbl = {
        app->rc_output_card.left + card_pad,
        app->rc_output_card.top + dpi_scale(app->hwnd, 6),
        app->rc_output_card.right - card_pad - icon_reserve,
        app->rc_output_card.top + dpi_scale(app->hwnd, 24)
    };
    DrawTextW(mem, L"Translation", -1, &dst_lbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(mem, app->theme.font_mono);
    std::wstring pair_tag = mt::utf8_to_wide(app->config.source_lang + " -> " + app->config.target_lang);
    DrawTextW(mem, pair_tag.c_str(), static_cast<int>(pair_tag.size()), &dst_lbl, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    const int dot_d = dpi_scale(app->hwnd, 6);
    const int dot_cx = app->rc_status_area.left + dot_d / 2 + dpi_scale(app->hwnd, 2);
    const int dot_cy = (app->rc_status_area.top + app->rc_status_area.bottom) / 2;
    mt::ui::draw_status_dot(mem, dot_cx, dot_cy, dot_d, app->status_tone);

    RECT st_rc = app->rc_status_area;
    st_rc.left = dot_cx + dot_d + dpi_scale(app->hwnd, 8);
    SetTextColor(mem, app->status_tone == StatusTone::Error ? Palette::kAccentErr : Palette::kTextMuted);
    SelectObject(mem, app->theme.font_small);
    DrawTextW(mem, app->status_text.c_str(), static_cast<int>(app->status_text.size()), &st_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    SelectObject(mem, old_font);

    BitBlt(hdc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LRESULT CALLBACK edit_subclass_proc(
    HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref_data) {
    auto* app = reinterpret_cast<AppState*>(ref_data);
    if (msg == WM_MOUSEWHEEL) {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        SendMessageW(hwnd, EM_LINESCROLL, 0, (delta > 0) ? -3 : 3);
        if (hwnd == app->input_edit) {
            app->show_input_ghost_scroll = true;
            InvalidateRect(app->hwnd, &app->rc_input_card, FALSE);
        } else if (hwnd == app->output_edit) {
            app->show_output_ghost_scroll = true;
            InvalidateRect(app->hwnd, &app->rc_output_card, FALSE);
        }
        SetTimer(app->hwnd, TIMER_GHOST_SCROLL, 900, nullptr);
        return 0;
    }
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) {
            hide_popup(app);
            return 0;
        }
        if (wp == VK_RETURN && (GetKeyState(VK_CONTROL) & 0x8000)) {
            start_translation(app, true);
            return 0;
        }
        if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
    } else if (msg == WM_SETFOCUS && hwnd == app->input_edit) {
        app->input_focused = true;
        InvalidateRect(app->hwnd, &app->rc_input_card, FALSE);
    } else if (msg == WM_KILLFOCUS && hwnd == app->input_edit) {
        app->input_focused = false;
        InvalidateRect(app->hwnd, &app->rc_input_card, FALSE);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

bool register_global_hotkeys(AppState* app);

std::wstring vk_to_label(unsigned int vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    return L"T";
}

unsigned int parse_hotkey_vk(const std::wstring& s, unsigned int fallback) {
    for (wchar_t c : s) {
        if (c >= L'a' && c <= L'z') return static_cast<unsigned int>(c - L'a' + L'A');
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return static_cast<unsigned int>(c);
    }
    return fallback;
}

void start_update_check(AppState* app, bool interactive) {
    if (!app || !app->hwnd) return;
    if (interactive) set_status(app, L"Checking updates", StatusTone::Busy);
    std::string repo = app->config.update_repo;
    HWND hwnd = app->hwnd;
    std::thread([hwnd, repo, interactive]() {
        auto res = mt::check_for_updates(repo, mt::kAppVersion);
        auto* msg = new UpdateDoneMsg{interactive, std::move(res)};
        if (!PostMessageW(hwnd, WM_UPDATE_DONE, 0, reinterpret_cast<LPARAM>(msg))) delete msg;
    }).detach();
}

LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* app = g_app;
    switch (msg) {
        case WM_CREATE: {
            mt::ui::apply_dark_window_chrome(hwnd);

            auto mk_edit = [&](const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
                HWND c = CreateWindowExW(
                    0, L"EDIT", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                    dpi_scale(hwnd, x + 8), dpi_scale(hwnd, y + 6),
                    dpi_scale(hwnd, w - 16), dpi_scale(hwnd, h - 12),
                    hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), app->hinst, nullptr);
                SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(app->theme.font_body), TRUE);
                mt::ui::apply_dark_scrollbar(c);
                return c;
            };

            mk_edit(mt::utf8_to_wide(app->config.api_key).c_str(),
                    ES_AUTOHSCROLL | ES_PASSWORD, 16, 36, 416, 32, IDC_SET_APIKEY);
            mk_edit(mt::utf8_to_wide(app->config.endpoint_url).c_str(),
                    ES_AUTOHSCROLL, 16, 98, 416, 32, IDC_SET_ENDPOINT);
            mk_edit(std::to_wstring(app->config.max_tokens).c_str(),
                    ES_NUMBER | ES_AUTOHSCROLL, 16, 160, 100, 32, IDC_SET_MAXTOK);

            HWND hk1 = mk_edit(vk_to_label(app->config.hotkey_translate_vk).c_str(),
                               ES_CENTER | ES_UPPERCASE, 132, 160, 92, 32, IDC_SET_HK_TR);
            HWND hk2 = mk_edit(vk_to_label(app->config.hotkey_popup_vk).c_str(),
                               ES_CENTER | ES_UPPERCASE, 236, 160, 92, 32, IDC_SET_HK_POP);
            HWND hk3 = mk_edit(vk_to_label(app->config.hotkey_swap_vk).c_str(),
                               ES_CENTER | ES_UPPERCASE, 340, 160, 92, 32, IDC_SET_HK_SWP);
            SendMessageW(hk1, EM_SETLIMITTEXT, 1, 0);
            SendMessageW(hk2, EM_SETLIMITTEXT, 1, 0);
            SendMessageW(hk3, EM_SETLIMITTEXT, 1, 0);

            auto place_chk = [&](const wchar_t* label, int y, int id, bool checked) {
                HWND b = create_dark_button(app, hwnd, label, id, ButtonKind::Checkbox, checked);
                MoveWindow(b, dpi_scale(hwnd, 16), dpi_scale(hwnd, y),
                           dpi_scale(hwnd, 416), dpi_scale(hwnd, 26), TRUE);
                return b;
            };

            place_chk(L"Stream tokens live (SSE)", 206, IDC_SET_STREAM, app->config.stream);
            place_chk(L"Auto-pivot via English for non-English pairs", 236, IDC_SET_PIVOT, app->config.pivot_via_english);
            place_chk(L"Auto-copy finished translation", 266, IDC_SET_AUTOCOPY, app->config.auto_copy_result);
            place_chk(L"Auto-translate while typing (350 ms)", 296, IDC_SET_AUTOTYPE, app->config.auto_translate_on_type);

            HWND upd_btn = create_dark_button(app, hwnd, L"Check Updates", IDC_SET_CHECKUPD, ButtonKind::Secondary);
            HWND cancel_btn = create_dark_button(app, hwnd, L"Cancel", IDC_SET_CANCEL, ButtonKind::Secondary);
            HWND save_btn = create_dark_button(app, hwnd, L"Save", IDC_SET_SAVE, ButtonKind::Primary);
            MoveWindow(upd_btn, dpi_scale(hwnd, 16), dpi_scale(hwnd, 340), dpi_scale(hwnd, 124), dpi_scale(hwnd, 32), TRUE);
            MoveWindow(cancel_btn, dpi_scale(hwnd, 264), dpi_scale(hwnd, 340), dpi_scale(hwnd, 80), dpi_scale(hwnd, 32), TRUE);
            MoveWindow(save_btn, dpi_scale(hwnd, 352), dpi_scale(hwnd, 340), dpi_scale(hwnd, 80), dpi_scale(hwnd, 32), TRUE);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, app->theme.bg_brush);

            SetBkMode(hdc, TRANSPARENT);
            HGDIOBJ old_f = SelectObject(hdc, app->theme.font_small);
            SetTextColor(hdc, Palette::kTextSecondary);

            auto draw_lbl = [&](const wchar_t* txt, int x, int y, int r) {
                RECT lr{dpi_scale(hwnd, x), dpi_scale(hwnd, y), dpi_scale(hwnd, r), dpi_scale(hwnd, y + 18)};
                DrawTextW(hdc, txt, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            };
            auto draw_box = [&](int x, int y, int w, int h) {
                RECT br{dpi_scale(hwnd, x), dpi_scale(hwnd, y), dpi_scale(hwnd, x + w), dpi_scale(hwnd, y + h)};
                mt::ui::fill_rounded_rect(hdc, br, dpi_scale(hwnd, 6), Palette::kSurface, Palette::kBorder);
            };

            draw_lbl(L"NVIDIA API Key", 16, 14, 432);
            draw_box(16, 36, 416, 32);
            draw_lbl(L"NIM Endpoint URL", 16, 76, 432);
            draw_box(16, 98, 416, 32);
            draw_lbl(L"Max Tokens", 16, 138, 120);
            draw_box(16, 160, 100, 32);
            draw_lbl(L"Ctrl+Alt+ Translate", 132, 138, 228);
            draw_box(132, 160, 92, 32);
            draw_lbl(L"Ctrl+Alt+ Popup", 236, 138, 332);
            draw_box(236, 160, 92, 32);
            draw_lbl(L"Ctrl+Alt+ Swap", 340, 138, 436);
            draw_box(340, 160, 92, 32);

            SelectObject(hdc, old_f);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, Palette::kTextPrimary);
            SetBkColor(hdc, Palette::kSurface);
            return reinterpret_cast<LRESULT>(app->theme.surface_brush);
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (!dis) break;
            auto it = app->btn_meta.find(dis->hwndItem);
            if (it == app->btn_meta.end()) break;
            std::wstring text = get_window_text_w(dis->hwndItem);
            mt::ui::draw_button(
                dis->hDC, hwnd, dis->rcItem,
                it->second.kind, text,
                it->second.hovered,
                (dis->itemState & ODS_SELECTED) != 0,
                (dis->itemState & ODS_FOCUS) != 0,
                it->second.checked,
                it->second.kind == ButtonKind::Checkbox ? app->theme.font_small : app->theme.font_ui);
            return TRUE;
        }
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == IDC_SET_STREAM || id == IDC_SET_PIVOT || id == IDC_SET_AUTOCOPY || id == IDC_SET_AUTOTYPE) {
                HWND btn = GetDlgItem(hwnd, id);
                auto it = app->btn_meta.find(btn);
                if (it != app->btn_meta.end()) {
                    it->second.checked = !it->second.checked;
                    InvalidateRect(btn, nullptr, FALSE);
                }
                return 0;
            }
            if (id == IDC_SET_CHECKUPD) {
                start_update_check(app, true);
                return 0;
            }
            if (id == IDC_SET_SAVE) {
                app->config.api_key = mt::wide_to_utf8(get_window_text_w(GetDlgItem(hwnd, IDC_SET_APIKEY)));
                std::string ep = mt::wide_to_utf8(get_window_text_w(GetDlgItem(hwnd, IDC_SET_ENDPOINT)));
                if (!ep.empty()) app->config.endpoint_url = ep;

                app->config.hotkey_translate_vk = parse_hotkey_vk(
                    get_window_text_w(GetDlgItem(hwnd, IDC_SET_HK_TR)), app->config.hotkey_translate_vk);
                app->config.hotkey_popup_vk = parse_hotkey_vk(
                    get_window_text_w(GetDlgItem(hwnd, IDC_SET_HK_POP)), app->config.hotkey_popup_vk);
                app->config.hotkey_swap_vk = parse_hotkey_vk(
                    get_window_text_w(GetDlgItem(hwnd, IDC_SET_HK_SWP)), app->config.hotkey_swap_vk);

                std::wstring tok_w = get_window_text_w(GetDlgItem(hwnd, IDC_SET_MAXTOK));
                try {
                    int v = std::stoi(tok_w);
                    if (v >= 1 && v <= 4096) app->config.max_tokens = v;
                } catch (...) {}

                auto get_chk = [&](int cid) {
                    auto it = app->btn_meta.find(GetDlgItem(hwnd, cid));
                    return it != app->btn_meta.end() && it->second.checked;
                };
                app->config.stream = get_chk(IDC_SET_STREAM);
                app->config.pivot_via_english = get_chk(IDC_SET_PIVOT);
                app->config.auto_copy_result = get_chk(IDC_SET_AUTOCOPY);
                app->config.auto_translate_on_type = get_chk(IDC_SET_AUTOTYPE);

                mt::save_config(app->config_path, app->config);

                UnregisterHotKey(app->hwnd, HK_TRANSLATE_SEL);
                UnregisterHotKey(app->hwnd, HK_OPEN_POPUP);
                UnregisterHotKey(app->hwnd, HK_SWAP_LANGS);
                bool hk_ok = register_global_hotkeys(app);

                std::wstring tip = L"Me Translate · Ctrl+Alt+" + vk_to_label(app->config.hotkey_translate_vk);
                wcscpy_s(app->nid.szTip, tip.c_str());
                if (app->tray_added) Shell_NotifyIconW(NIM_MODIFY, &app->nid);

                RECT crc{};
                GetClientRect(app->hwnd, &crc);
                layout_main_window(app, crc.right, crc.bottom);
                set_status(app, hk_ok ? L"Settings saved" : L"Saved · hotkey conflict",
                           hk_ok ? StatusTone::Ready : StatusTone::Error);
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDC_SET_CANCEL) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (app) {
                for (int cid : {IDC_SET_STREAM, IDC_SET_PIVOT, IDC_SET_AUTOCOPY, IDC_SET_AUTOTYPE, IDC_SET_CHECKUPD, IDC_SET_SAVE, IDC_SET_CANCEL}) {
                    app->btn_meta.erase(GetDlgItem(hwnd, cid));
                }
                app->settings_hwnd = nullptr;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void open_settings_window(AppState* app) {
    if (app->settings_hwnd && IsWindow(app->settings_hwnd)) {
        SetForegroundWindow(app->settings_hwnd);
        return;
    }
    int w = dpi_scale(app->hwnd, 464);
    int h = dpi_scale(app->hwnd, 424);
    POINT pt{};
    GetCursorPos(&pt);
    POINT pos = mt::clamp_popup_to_monitor(pt, w, h);

    app->settings_hwnd = CreateWindowExW(
        WS_EX_TOPMOST,
        kSettingsClass,
        L"Me Translate - Settings",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | WS_VISIBLE,
        pos.x, pos.y, w, h,
        app->hwnd, nullptr, app->hinst, nullptr);
}

void show_tray_menu(AppState* app) {
    HMENU menu = CreatePopupMenu();
    std::wstring open_lbl = L"Open Me Translate (Ctrl+Alt+" + vk_to_label(app->config.hotkey_popup_vk) + L")";
    std::wstring swap_lbl = L"Swap Languages (Ctrl+Alt+" + vk_to_label(app->config.hotkey_swap_vk) + L")";
    AppendMenuW(menu, MF_STRING, ID_TRAY_OPEN, open_lbl.c_str());
    AppendMenuW(menu, MF_STRING, ID_TRAY_CLIPBOARD, L"Translate Clipboard");
    AppendMenuW(menu, MF_STRING, ID_TRAY_SWAP, swap_lbl.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_SETTINGS, L"Settings");
    AppendMenuW(menu, MF_STRING, ID_TRAY_UPDATES, L"Check for Updates");
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(app->hwnd);
    TrackPopupMenu(menu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, app->hwnd, nullptr);
    DestroyMenu(menu);
}

bool register_global_hotkeys(AppState* app) {
    bool ok1 = RegisterHotKey(app->hwnd, HK_TRANSLATE_SEL, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, app->config.hotkey_translate_vk) != 0;
    bool ok2 = RegisterHotKey(app->hwnd, HK_OPEN_POPUP, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, app->config.hotkey_popup_vk) != 0;
    bool ok3 = RegisterHotKey(app->hwnd, HK_SWAP_LANGS, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, app->config.hotkey_swap_vk) != 0;
    return ok1 && ok2 && ok3;
}

LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* app = g_app;
    switch (msg) {
        case WM_CREATE: {
            app->hwnd = hwnd;
            app->theme.init(hwnd);
            mt::ui::apply_dark_window_chrome(hwnd);

            app->src_btn = create_dark_button(app, hwnd, L"", IDC_SRC_BTN, ButtonKind::Selector);
            app->swap_btn = create_dark_button(app, hwnd, L"", IDC_SWAP_BTN, ButtonKind::IconSwap);
            app->dst_btn = create_dark_button(app, hwnd, L"", IDC_DST_BTN, ButtonKind::Selector);
            app->settings_btn = create_dark_button(app, hwnd, L"", IDC_SETTINGS_BTN, ButtonKind::IconSettings);

            app->input_edit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                0, 0, 10, 10, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INPUT_EDIT)), app->hinst, nullptr);
            SendMessageW(app->input_edit, WM_SETFONT, reinterpret_cast<WPARAM>(app->theme.font_body), TRUE);

            app->output_edit = CreateWindowExW(
                0, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                0, 0, 10, 10, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_OUTPUT_EDIT)), app->hinst, nullptr);
            SendMessageW(app->output_edit, WM_SETFONT, reinterpret_cast<WPARAM>(app->theme.font_body), TRUE);

            app->translate_btn = create_dark_button(app, hwnd, L"Translate", IDC_TRANSLATE_BTN, ButtonKind::Secondary);
            app->copy_btn = create_dark_button(app, hwnd, L"Copy", IDC_COPY_BTN, ButtonKind::Secondary);
            app->replace_btn = create_dark_button(app, hwnd, L"Replace", IDC_REPLACE_BTN, ButtonKind::Primary);
            app->copy_src_btn = create_dark_button(app, hwnd, L"", IDC_COPY_SRC_BTN, ButtonKind::IconCopy);
            app->copy_dst_btn = create_dark_button(app, hwnd, L"", IDC_COPY_DST_BTN, ButtonKind::IconCopy);

            SetWindowSubclass(app->input_edit, edit_subclass_proc, 1, reinterpret_cast<DWORD_PTR>(app));
            SetWindowSubclass(app->output_edit, edit_subclass_proc, 2, reinterpret_cast<DWORD_PTR>(app));

            update_lang_buttons(app);

            app->nid.cbSize = sizeof(app->nid);
            app->nid.hWnd = hwnd;
            app->nid.uID = 1;
            app->nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
            app->nid.uCallbackMessage = WM_TRAYICON;
            app->nid.hIcon = static_cast<HICON>(LoadImageW(
                app->hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
            if (!app->nid.hIcon) app->nid.hIcon = LoadIconW(app->hinst, MAKEINTRESOURCEW(IDI_APP_ICON));
            wcscpy_s(app->nid.szTip, L"Me Translate · Ctrl+Alt+T");
            app->tray_added = (Shell_NotifyIconW(NIM_ADD, &app->nid) != FALSE);

            start_worker(app);

            if (!register_global_hotkeys(app)) {
                set_status(app, L"Hotkey conflict detected", StatusTone::Error);
            }

            RECT init_rc{};
            GetClientRect(hwnd, &init_rc);
            if (init_rc.right > 0 && init_rc.bottom > 0) layout_main_window(app, init_rc.right, init_rc.bottom);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            paint_main_window(app, hdc, rc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, Palette::kTextPrimary);
            SetBkColor(hdc, Palette::kSurface);
            return reinterpret_cast<LRESULT>(app->theme.surface_brush);
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (!dis) break;
            auto it = app->btn_meta.find(dis->hwndItem);
            if (it == app->btn_meta.end()) break;
            std::wstring text = get_window_text_w(dis->hwndItem);
            mt::ui::draw_button(
                dis->hDC, hwnd, dis->rcItem,
                it->second.kind, text,
                it->second.hovered,
                (dis->itemState & ODS_SELECTED) != 0,
                (dis->itemState & ODS_FOCUS) != 0,
                it->second.checked,
                app->theme.font_ui);
            return TRUE;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = dpi_scale(hwnd, 420);
            mmi->ptMinTrackSize.y = dpi_scale(hwnd, 320);
            return 0;
        }
        case WM_SIZE: {
            if (wp == SIZE_MINIMIZED) {
                hide_popup(app);
                return 0;
            }
            layout_main_window(app, LOWORD(lp), HIWORD(lp));
            return 0;
        }
        case WM_DPICHANGED: {
            app->theme.init(hwnd);
            SendMessageW(app->input_edit, WM_SETFONT, reinterpret_cast<WPARAM>(app->theme.font_body), TRUE);
            SendMessageW(app->output_edit, WM_SETFONT, reinterpret_cast<WPARAM>(app->theme.font_body), TRUE);
            const auto* suggested = reinterpret_cast<const RECT*>(lp);
            if (suggested) {
                SetWindowPos(
                    hwnd, nullptr,
                    suggested->left, suggested->top,
                    suggested->right - suggested->left,
                    suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            RECT crc{};
            GetClientRect(hwnd, &crc);
            layout_main_window(app, crc.right, crc.bottom);
            return 0;
        }
        case WM_TIMER: {
            if (wp == TIMER_AUTO_TRANSLATE) {
                KillTimer(hwnd, TIMER_AUTO_TRANSLATE);
                start_translation(app, false);
                return 0;
            }
            if (wp == TIMER_GHOST_SCROLL) {
                KillTimer(hwnd, TIMER_GHOST_SCROLL);
                app->show_input_ghost_scroll = false;
                app->show_output_ghost_scroll = false;
                InvalidateRect(hwnd, &app->rc_input_card, FALSE);
                InvalidateRect(hwnd, &app->rc_output_card, FALSE);
                return 0;
            }
            break;
        }
        case WM_HOTKEY: {
            if (wp == HK_TRANSLATE_SEL) {
                app->prev_foreground = GetForegroundWindow();
                auto selected = mt::capture_selected_text(hwnd);
                show_popup_near_cursor(app, false);
                if (selected && !selected->empty()) {
                    set_input_text_silently(app, *selected);
                    start_translation(app, true);
                } else {
                    set_status(app, L"No selection · type to translate", StatusTone::Ready);
                    SetFocus(app->input_edit);
                }
            } else if (wp == HK_OPEN_POPUP) {
                if (IsWindowVisible(hwnd)) {
                    hide_popup(app);
                } else {
                    app->prev_foreground = GetForegroundWindow();
                    show_popup_near_cursor(app, true);
                }
            } else if (wp == HK_SWAP_LANGS) {
                swap_languages(app);
            }
            return 0;
        }
        case WM_TRAYICON: {
            if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
                show_tray_menu(app);
            } else if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) {
                app->prev_foreground = GetForegroundWindow();
                show_popup_near_cursor(app, true);
            }
            return 0;
        }
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);
            if (id == IDC_INPUT_EDIT && code == EN_CHANGE) {
                RECT hdr{
                    app->rc_input_card.left,
                    app->rc_input_card.top,
                    app->rc_input_card.right,
                    app->rc_input_card.top + dpi_scale(hwnd, 28)
                };
                InvalidateRect(hwnd, &hdr, FALSE);
                if (!app->suppress_input_change && app->config.auto_translate_on_type) {
                    KillTimer(hwnd, TIMER_AUTO_TRANSLATE);
                    SetTimer(hwnd, TIMER_AUTO_TRANSLATE,
                             static_cast<UINT>(app->config.auto_translate_delay_ms), nullptr);
                }
                return 0;
            }
            if (id == IDC_SRC_BTN) {
                open_language_picker(app, true);
            } else if (id == IDC_DST_BTN) {
                open_language_picker(app, false);
            } else if (id == IDC_SWAP_BTN || id == ID_TRAY_SWAP) {
                swap_languages(app);
            } else if (id == IDC_SETTINGS_BTN || id == ID_TRAY_SETTINGS) {
                open_settings_window(app);
            } else if (id == ID_TRAY_UPDATES) {
                start_update_check(app, true);
            } else if (id == IDC_TRANSLATE_BTN) {
                start_translation(app, true);
            } else if (id == IDC_COPY_SRC_BTN) {
                std::wstring src = get_window_text_w(app->input_edit);
                if (!src.empty() && mt::set_clipboard_text(hwnd, src)) {
                    set_status(app, L"Source copied", StatusTone::Ready);
                }
            } else if (id == IDC_COPY_BTN || id == IDC_COPY_DST_BTN) {
                std::wstring out = get_window_text_w(app->output_edit);
                if (!out.empty() && mt::set_clipboard_text(hwnd, out)) {
                    set_status(app, L"Translation copied", StatusTone::Ready);
                }
            } else if (id == IDC_REPLACE_BTN) {
                std::wstring out = get_window_text_w(app->output_edit);
                if (!out.empty()) {
                    mt::set_clipboard_text(hwnd, out);
                    hide_popup(app);
                    if (app->prev_foreground && IsWindow(app->prev_foreground)) {
                        SetForegroundWindow(app->prev_foreground);
                        Sleep(40);
                    }
                    mt::send_ctrl_v();
                }
            } else if (id == ID_TRAY_OPEN) {
                app->prev_foreground = GetForegroundWindow();
                show_popup_near_cursor(app, true);
            } else if (id == ID_TRAY_CLIPBOARD) {
                auto clip = mt::get_clipboard_text(hwnd);
                show_popup_near_cursor(app, false);
                if (clip && !clip->empty()) {
                    set_input_text_silently(app, *clip);
                    start_translation(app, true);
                } else {
                    set_status(app, L"Clipboard empty", StatusTone::Ready);
                }
            } else if (id == ID_TRAY_EXIT) {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_STREAM_DELTA: {
            std::unique_ptr<StreamTextMsg> m(reinterpret_cast<StreamTextMsg*>(lp));
            if (m && m->generation == app->generation.load(std::memory_order_acquire)) {
                app->accumulated_output.append(m->text);
                SetWindowTextW(app->output_edit, app->accumulated_output.c_str());
                int len = static_cast<int>(app->accumulated_output.size());
                SendMessageW(app->output_edit, EM_SETSEL, len, len);
                SendMessageW(app->output_edit, EM_SCROLLCARET, 0, 0);
            }
            return 0;
        }
        case WM_STREAM_STATUS: {
            std::unique_ptr<StreamTextMsg> m(reinterpret_cast<StreamTextMsg*>(lp));
            if (m && m->generation == app->generation.load(std::memory_order_acquire)) {
                set_status(app, m->text, StatusTone::Busy);
            }
            return 0;
        }
        case WM_STREAM_DONE: {
            std::unique_ptr<StreamDoneMsg> m(reinterpret_cast<StreamDoneMsg*>(lp));
            if (m && m->generation == app->generation.load(std::memory_order_acquire)) {
                if (m->result.ok) {
                    std::wstring final_w = mt::utf8_to_wide(m->result.translated_utf8);
                    SetWindowTextW(app->output_edit, final_w.c_str());
                    if (app->config.auto_copy_result && !final_w.empty()) {
                        mt::set_clipboard_text(hwnd, final_w);
                    }
                    std::wstring st;
                    if (m->result.from_cache) {
                        st = L"Cached · 0 ms";
                    } else if (m->result.first_token_ms > 0) {
                        st = std::to_wstring(m->result.first_token_ms) + L" ms TTFT · " +
                             std::to_wstring(m->result.elapsed_ms) + L" ms";
                    } else {
                        st = std::to_wstring(m->result.elapsed_ms) + L" ms";
                    }
                    if (m->result.used_pivot) st += L" · pivot";
                    if (app->config.auto_copy_result) st += L" · copied";
                    set_status(app, st, StatusTone::Ready);
                } else if (!m->result.cancelled) {
                    set_status(app, mt::utf8_to_wide(m->result.error_message), StatusTone::Error);
                }
            }
            return 0;
        }
        case WM_UPDATE_DONE: {
            std::unique_ptr<UpdateDoneMsg> m(reinterpret_cast<UpdateDoneMsg*>(lp));
            if (m) {
                if (m->result.ok && m->result.update_available) {
                    set_status(app, mt::utf8_to_wide("Update v" + m->result.latest.version + " available"), StatusTone::Busy);
                    if (m->open_on_available) {
                        const std::string& url = m->result.latest.asset_url.empty()
                            ? m->result.latest.html_url
                            : m->result.latest.asset_url;
                        if (!url.empty()) {
                            std::wstring wurl = mt::utf8_to_wide(url);
                            ShellExecuteW(hwnd, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        }
                    }
                } else if (m->result.ok && m->open_on_available) {
                    set_status(app, mt::utf8_to_wide(std::string("Up to date · v") + mt::kAppVersion), StatusTone::Ready);
                } else if (!m->result.ok && m->open_on_available) {
                    set_status(app, mt::utf8_to_wide(m->result.error_message), StatusTone::Error);
                }
            }
            return 0;
        }
        case WM_CLOSE:
            hide_popup(app);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, TIMER_AUTO_TRANSLATE);
            KillTimer(hwnd, TIMER_GHOST_SCROLL);
            UnregisterHotKey(hwnd, HK_TRANSLATE_SEL);
            UnregisterHotKey(hwnd, HK_OPEN_POPUP);
            UnregisterHotKey(hwnd, HK_SWAP_LANGS);
            stop_worker(app);
            if (app->tray_added) {
                Shell_NotifyIconW(NIM_DELETE, &app->nid);
                app->tray_added = false;
            }
            app->theme.destroy();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HANDLE single_mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (single_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kMainClass, nullptr)) {
            ShowWindow(existing, IsIconic(existing) ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(existing);
        }
        CloseHandle(single_mutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    AppState app;
    g_app = &app;
    app.hinst = hinst;
    app.config_path = mt::default_config_path();
    app.config = mt::load_config(app.config_path);

    HICON app_icon_lg = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON));
    HICON app_icon_sm = static_cast<HICON>(LoadImageW(
        hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = app_icon_lg;
    wc.hIconSm = app_icon_sm ? app_icon_sm : app_icon_lg;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);

    WNDCLASSEXW swc{};
    swc.cbSize = sizeof(swc);
    swc.lpfnWndProc = settings_wnd_proc;
    swc.hInstance = hinst;
    swc.hIcon = app_icon_lg;
    swc.hIconSm = app_icon_sm ? app_icon_sm : app_icon_lg;
    swc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    swc.hbrBackground = nullptr;
    swc.lpszClassName = kSettingsClass;
    RegisterClassExW(&swc);

    WNDCLASSEXW pwc{};
    pwc.cbSize = sizeof(pwc);
    pwc.lpfnWndProc = picker_wnd_proc;
    pwc.hInstance = hinst;
    pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pwc.hbrBackground = nullptr;
    pwc.lpszClassName = kPickerClass;
    RegisterClassExW(&pwc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST,
        kMainClass,
        L"Me Translate",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 540, 420,
        nullptr, nullptr, hinst, nullptr);
    if (!hwnd) {
        if (single_mutex) CloseHandle(single_mutex);
        return 1;
    }

    if (mt::resolve_api_key(app.config).empty()) {
        show_popup_near_cursor(&app, true);
        set_status(&app, L"Add NVIDIA API key in Settings", StatusTone::Busy);
    } else if (app.config.auto_check_updates && !app.config.update_repo.empty()) {
        start_update_check(&app, false);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (single_mutex) CloseHandle(single_mutex);
    return static_cast<int>(msg.wParam);
}
