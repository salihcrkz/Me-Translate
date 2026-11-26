#include "config.hpp"
#include "languages.hpp"
#include "translate_client.hpp"
#include "updater.hpp"
#include "version.hpp"

#include <gtk/gtk.h>

#include <atomic>
#include <string>
#include <thread>

namespace {

constexpr const char* kDarkCss = R"(
window { background-color: #111214; color: #EAECEF; }
combobox button, button {
    background: #181A1D; color: #EAECEF; border: 1px solid #272B31;
    border-radius: 6px; padding: 4px 10px;
}
button:hover { background: #212429; border-color: #434A54; }
button.primary { background: #EAECEF; color: #111214; border-color: #EAECEF; font-weight: 600; }
button.primary:hover { background: #FFFFFF; }
textview, textview text { background-color: #181A1D; color: #EAECEF; font-size: 14px; }
scrolledwindow { border: 1px solid #272B31; border-radius: 8px; background: #181A1D; }
label.muted { color: #666E7A; font-size: 12px; }
)";

struct LinuxApp {
    GtkWidget* window{nullptr};
    GtkWidget* src_combo{nullptr};
    GtkWidget* dst_combo{nullptr};
    GtkTextBuffer* input_buf{nullptr};
    GtkTextBuffer* output_buf{nullptr};
    GtkWidget* status_lbl{nullptr};

    std::filesystem::path config_path;
    mt::AppConfig config;
    mt::TranslateClient client;
    std::atomic<uint64_t> generation{0};
    guint debounce_id{0};
    bool suppress_change{false};
};

std::string get_buffer_text(GtkTextBuffer* buf) {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buf, &start, &end);
    gchar* raw = gtk_text_buffer_get_text(buf, &start, &end, FALSE);
    std::string out = raw ? raw : "";
    g_free(raw);
    return out;
}

void set_status(LinuxApp* app, const std::string& text) {
    gtk_label_set_text(GTK_LABEL(app->status_lbl), text.c_str());
}

void start_translation(LinuxApp* app) {
    std::string text = get_buffer_text(app->input_buf);
    if (text.empty()) {
        gtk_text_buffer_set_text(app->output_buf, "", 0);
        set_status(app, "Ready");
        return;
    }

    const uint64_t gen = app->generation.fetch_add(1) + 1;
    app->client.cancel();
    gtk_text_buffer_set_text(app->output_buf, "", 0);
    set_status(app, "Translating");

    mt::AppConfig cfg_copy = app->config;
    std::thread([app, cfg_copy, text, gen]() {
        struct DeltaPayload { LinuxApp* app; uint64_t gen; std::string chunk; };
        mt::TranslateCallbacks cbs;
        cbs.on_delta = [app, gen](std::string_view d) {
            auto* payload = new DeltaPayload{app, gen, std::string(d)};
            g_idle_add([](gpointer data) -> gboolean {
                auto* p = static_cast<DeltaPayload*>(data);
                if (p->app->generation.load() == p->gen) {
                    GtkTextIter end;
                    gtk_text_buffer_get_end_iter(p->app->output_buf, &end);
                    gtk_text_buffer_insert(p->app->output_buf, &end, p->chunk.c_str(), static_cast<gint>(p->chunk.size()));
                }
                delete p;
                return G_SOURCE_REMOVE;
            }, payload);
        };

        mt::TranslateResult res = app->client.translate(cfg_copy, text, cbs);
        struct DonePayload { LinuxApp* app; uint64_t gen; mt::TranslateResult res; };
        auto* dp = new DonePayload{app, gen, std::move(res)};
        g_idle_add([](gpointer data) -> gboolean {
            auto* p = static_cast<DonePayload*>(data);
            if (p->app->generation.load() == p->gen) {
                if (p->res.ok) {
                    gtk_text_buffer_set_text(p->app->output_buf, p->res.translated_utf8.c_str(), -1);
                    std::string st = p->res.from_cache
                        ? "Cached · 0 ms"
                        : (std::to_string(p->res.first_token_ms) + " ms TTFT · " + std::to_string(p->res.elapsed_ms) + " ms");
                    set_status(p->app, st);
                } else if (!p->res.cancelled) {
                    set_status(p->app, p->res.error_message);
                }
            }
            delete p;
            return G_SOURCE_REMOVE;
        }, dp);
    }).detach();
}

gboolean on_debounce_fire(gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    app->debounce_id = 0;
    start_translation(app);
    return G_SOURCE_REMOVE;
}

void on_input_changed(GtkTextBuffer*, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    if (app->suppress_change || !app->config.auto_translate_on_type) return;
    if (app->debounce_id != 0) g_source_remove(app->debounce_id);
    app->debounce_id = g_timeout_add(static_cast<guint>(app->config.auto_translate_delay_ms), on_debounce_fire, app);
}

void on_swap_clicked(GtkButton*, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    std::swap(app->config.source_lang, app->config.target_lang);
    auto langs = mt::supported_languages();
    for (size_t i = 0; i < langs.size(); ++i) {
        if (app->config.source_lang == langs[i].code) gtk_combo_box_set_active(GTK_COMBO_BOX(app->src_combo), static_cast<gint>(i));
        if (app->config.target_lang == langs[i].code) gtk_combo_box_set_active(GTK_COMBO_BOX(app->dst_combo), static_cast<gint>(i));
    }
    mt::save_config(app->config_path, app->config);

    std::string out = get_buffer_text(app->output_buf);
    if (!out.empty()) {
        app->suppress_change = true;
        gtk_text_buffer_set_text(app->input_buf, out.c_str(), -1);
        app->suppress_change = false;
        gtk_text_buffer_set_text(app->output_buf, "", 0);
    }
    if (!get_buffer_text(app->input_buf).empty()) start_translation(app);
}

void on_lang_changed(GtkComboBox*, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    auto langs = mt::supported_languages();
    gint si = gtk_combo_box_get_active(GTK_COMBO_BOX(app->src_combo));
    gint di = gtk_combo_box_get_active(GTK_COMBO_BOX(app->dst_combo));
    if (si >= 0 && static_cast<size_t>(si) < langs.size()) app->config.source_lang = langs[static_cast<size_t>(si)].code;
    if (di >= 0 && static_cast<size_t>(di) < langs.size()) app->config.target_lang = langs[static_cast<size_t>(di)].code;
    mt::save_config(app->config_path, app->config);
    if (!get_buffer_text(app->input_buf).empty()) start_translation(app);
}

void on_copy_src(GtkButton*, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    std::string txt = get_buffer_text(app->input_buf);
    if (!txt.empty()) {
        gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), txt.c_str(), -1);
        set_status(app, "Source copied");
    }
}

void on_copy_dst(GtkButton*, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    std::string txt = get_buffer_text(app->output_buf);
    if (!txt.empty()) {
        gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), txt.c_str(), -1);
        set_status(app, "Translation copied");
    }
}

unsigned int parse_key_letter(const char* s, unsigned int fallback) {
    if (!s || s[0] == '\0') return fallback;
    char c = s[0];
    if (c >= 'a' && c <= 'z') return static_cast<unsigned int>(c - 'a' + 'A');
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return static_cast<unsigned int>(c);
    return fallback;
}

void on_open_settings(GtkButton*, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    GtkWidget* dlg = gtk_dialog_new_with_buttons(
        "Me Translate - Settings", GTK_WINDOW(app->window),
        GTK_DIALOG_MODAL, "Cancel", GTK_RESPONSE_CANCEL, "Save", GTK_RESPONSE_ACCEPT, nullptr);

    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    gtk_box_set_spacing(GTK_BOX(box), 8);

    GtkWidget* key_entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(key_entry), FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(key_entry), "NVIDIA API Key (nvapi-...)");
    gtk_entry_set_text(GTK_ENTRY(key_entry), app->config.api_key.c_str());

    GtkWidget* hk_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    auto make_hk = [&](unsigned int vk, const char* ph) {
        GtkWidget* e = gtk_entry_new();
        gtk_entry_set_max_length(GTK_ENTRY(e), 1);
        gtk_entry_set_placeholder_text(GTK_ENTRY(e), ph);
        char b[2] = {static_cast<char>(vk), '\0'};
        gtk_entry_set_text(GTK_ENTRY(e), b);
        return e;
    };
    GtkWidget* e_tr = make_hk(app->config.hotkey_translate_vk, "Translate (T)");
    GtkWidget* e_pop = make_hk(app->config.hotkey_popup_vk, "Popup (Q)");
    GtkWidget* e_swp = make_hk(app->config.hotkey_swap_vk, "Swap (S)");
    gtk_box_pack_start(GTK_BOX(hk_row), e_tr, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hk_row), e_pop, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hk_row), e_swp, TRUE, TRUE, 0);

    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("NVIDIA API Key"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), key_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Shortcuts: Ctrl+Alt+ (Translate / Popup / Swap)"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hk_row, FALSE, FALSE, 0);
    gtk_widget_show_all(dlg);

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        app->config.api_key = gtk_entry_get_text(GTK_ENTRY(key_entry));
        app->config.hotkey_translate_vk = parse_key_letter(gtk_entry_get_text(GTK_ENTRY(e_tr)), app->config.hotkey_translate_vk);
        app->config.hotkey_popup_vk = parse_key_letter(gtk_entry_get_text(GTK_ENTRY(e_pop)), app->config.hotkey_popup_vk);
        app->config.hotkey_swap_vk = parse_key_letter(gtk_entry_get_text(GTK_ENTRY(e_swp)), app->config.hotkey_swap_vk);
        mt::save_config(app->config_path, app->config);
        set_status(app, "Settings saved");
    }
    gtk_widget_destroy(dlg);
}

gboolean on_window_key_press(GtkWidget*, GdkEventKey* ev, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    const bool ctrl_alt = (ev->state & GDK_CONTROL_MASK) && (ev->state & GDK_MOD1_MASK);
    if (ctrl_alt) {
        guint upper = gdk_keyval_to_upper(ev->keyval);
        if (upper == app->config.hotkey_swap_vk) {
            on_swap_clicked(nullptr, app);
            return TRUE;
        }
        if (upper == app->config.hotkey_translate_vk) {
            start_translation(app);
            return TRUE;
        }
        if (upper == app->config.hotkey_popup_vk) {
            gtk_window_iconify(GTK_WINDOW(app->window));
            return TRUE;
        }
    }
    return FALSE;
}

void on_check_updates(GtkButton*, gpointer data) {
    auto* app = static_cast<LinuxApp*>(data);
    set_status(app, "Checking updates");
    std::string repo = app->config.update_repo;
    std::thread([app, repo]() {
        auto res = mt::check_for_updates(repo, mt::kAppVersion);
        struct UpdPayload { LinuxApp* app; mt::UpdateCheckResult res; };
        auto* p = new UpdPayload{app, std::move(res)};
        g_idle_add([](gpointer raw) -> gboolean {
            auto* u = static_cast<UpdPayload*>(raw);
            if (u->res.ok && u->res.update_available) {
                set_status(u->app, "Update v" + u->res.latest.version + " available");
                const std::string& url = u->res.latest.asset_url.empty() ? u->res.latest.html_url : u->res.latest.asset_url;
                if (!url.empty()) gtk_show_uri_on_window(GTK_WINDOW(u->app->window), url.c_str(), GDK_CURRENT_TIME, nullptr);
            } else if (u->res.ok) {
                set_status(u->app, std::string("Up to date · v") + mt::kAppVersion);
            } else {
                set_status(u->app, u->res.error_message);
            }
            delete u;
            return G_SOURCE_REMOVE;
        }, p);
    }).detach();
}

} // namespace

int main(int argc, char* argv[]) {
    gtk_init(&argc, &argv);

    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, kDarkCss, -1, nullptr);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    LinuxApp app;
    app.config_path = mt::default_config_path();
    app.config = mt::load_config(app.config_path);

    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app.window), mt::kAppName);
    gtk_window_set_default_size(GTK_WINDOW(app.window), 540, 420);
    gtk_window_set_keep_above(GTK_WINDOW(app.window), TRUE);
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
    g_signal_connect(app.window, "key-press-event", G_CALLBACK(on_window_key_press), &app);

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_container_set_border_width(GTK_CONTAINER(root), 16);
    gtk_container_add(GTK_CONTAINER(app.window), root);

    GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app.src_combo = gtk_combo_box_text_new();
    app.dst_combo = gtk_combo_box_text_new();
    auto langs = mt::supported_languages();
    for (size_t i = 0; i < langs.size(); ++i) {
        std::string label = std::string(langs[i].name) + " · " + langs[i].bcp47;
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.src_combo), label.c_str());
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app.dst_combo), label.c_str());
        if (app.config.source_lang == langs[i].code) gtk_combo_box_set_active(GTK_COMBO_BOX(app.src_combo), static_cast<gint>(i));
        if (app.config.target_lang == langs[i].code) gtk_combo_box_set_active(GTK_COMBO_BOX(app.dst_combo), static_cast<gint>(i));
    }
    g_signal_connect(app.src_combo, "changed", G_CALLBACK(on_lang_changed), &app);
    g_signal_connect(app.dst_combo, "changed", G_CALLBACK(on_lang_changed), &app);

    GtkWidget* swap_btn = gtk_button_new_with_label("⇄");
    g_signal_connect(swap_btn, "clicked", G_CALLBACK(on_swap_clicked), &app);
    GtkWidget* set_btn = gtk_button_new_with_label("Settings");
    g_signal_connect(set_btn, "clicked", G_CALLBACK(on_open_settings), &app);
    GtkWidget* upd_btn = gtk_button_new_with_label("Update");
    g_signal_connect(upd_btn, "clicked", G_CALLBACK(on_check_updates), &app);

    gtk_box_pack_start(GTK_BOX(top), app.src_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), swap_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), app.dst_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), set_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), upd_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), top, FALSE, FALSE, 0);

    GtkWidget* in_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(in_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_EXTERNAL);
    GtkWidget* in_tv = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(in_tv), GTK_WRAP_WORD_CHAR);
    app.input_buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(in_tv));
    g_signal_connect(app.input_buf, "changed", G_CALLBACK(on_input_changed), &app);
    gtk_container_add(GTK_CONTAINER(in_scroll), in_tv);
    gtk_box_pack_start(GTK_BOX(root), in_scroll, TRUE, TRUE, 0);

    GtkWidget* out_scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(out_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_EXTERNAL);
    GtkWidget* out_tv = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(out_tv), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(out_tv), FALSE);
    app.output_buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(out_tv));
    gtk_container_add(GTK_CONTAINER(out_scroll), out_tv);
    gtk_box_pack_start(GTK_BOX(root), out_scroll, TRUE, TRUE, 0);

    GtkWidget* bot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app.status_lbl = gtk_label_new("Ready");
    gtk_style_context_add_class(gtk_widget_get_style_context(app.status_lbl), "muted");
    gtk_label_set_xalign(GTK_LABEL(app.status_lbl), 0.0f);

    GtkWidget* copy_src = gtk_button_new_with_label("Copy Source");
    g_signal_connect(copy_src, "clicked", G_CALLBACK(on_copy_src), &app);
    GtkWidget* copy_dst = gtk_button_new_with_label("Copy Translation");
    gtk_style_context_add_class(gtk_widget_get_style_context(copy_dst), "primary");
    g_signal_connect(copy_dst, "clicked", G_CALLBACK(on_copy_dst), &app);

    gtk_box_pack_start(GTK_BOX(bot), app.status_lbl, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bot), copy_src, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bot), copy_dst, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), bot, FALSE, FALSE, 0);

    // Grab primary selection on launch if invoked via OS desktop shortcut.
    gchar* primary = gtk_clipboard_wait_for_text(gtk_clipboard_get(GDK_SELECTION_PRIMARY));
    if (primary && primary[0] != '\0') {
        app.suppress_change = true;
        gtk_text_buffer_set_text(app.input_buf, primary, -1);
        app.suppress_change = false;
        g_free(primary);
        start_translation(&app);
    }

    gtk_widget_show_all(app.window);
    gtk_main();
    return 0;
}
