// start_menu.hpp - Start Menu popup: User apps on top, System apps below, scrollable, bottom search + settings.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "settings_ui.hpp"
#include "gpu_launcher.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class StartMenuPopup : public PopupBase {
    struct SettingsAnimBridge : public ui::Widget {
        StartMenuPopup* owner = nullptr;
        void draw(cairo_t*, double) override {}
        bool step(double now, double& due) override {
            if (!owner || !owner->open_ || !owner->in_settings) return false;
            return owner->settings.step(now, due);
        }
    };

    Window w_ = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_ = false;
    bool in_settings = false;

    int pw = 390, ph = 480;
    static constexpr int SEARCH_BAR_H = 50;
    static constexpr int ROW_H = 38;
    static constexpr int HDR_H = 26;

    std::vector<sysutil::AppEntry> all_apps;
    struct Row {
        bool is_header = false;
        std::string header_text;
        int app_idx = -1;
        int y = 0, h = 0;
    };
    std::vector<Row> rows;
    int total_list_h = 0;
    int scroll_y = 0;
    int hover_row = -1;
    bool hover_gear = false;

    struct GpuMenuOption {
        std::string label;
        xlight::graphics::AppGpuPreference preference;
        bool enabled = false;
    };
    xlight::graphics::AppPreferenceStore gpu_preferences;
    std::vector<xlight::graphics::GpuDevice> gpu_devices;
    xlight::graphics::SwitcherooStatus switcheroo_status;
    std::vector<GpuMenuOption> gpu_options;
    std::vector<ui::Rect> gpu_option_rects;
    ui::Rect gpu_menu_rect{};
    bool gpu_menu_open = false;
    int gpu_context_app = -1;
    int hover_gpu_option = -1;
    std::string launch_notice;
    std::shared_ptr<int> lifetime = std::make_shared<int>(0);
    unsigned long long gpu_probe_generation = 0;

    fw::InputBox search;
    SettingsView settings;
    ui::Rect r_search{}, r_gear{};

public:
    StartMenuPopup() {
        search.set_placeholder("Search apps (right-click for GPU)...");
        search.on_change = [this](const std::string&) {
            scroll_y = 0;
            rebuild_rows();
            if (cv) cv->invalidate_all();
        };
        search.on_submit = [this](const std::string&) { launch_first(); };
        search.on_redraw = [this]() { if (cv) cv->invalidate_all(); };
    }

    std::function<void(TaskbarSide)> on_side_changed;
    std::function<void(int, int)> on_heights_changed;
    std::function<void()> on_time_changed;
    std::function<void()> on_closed;
    std::function<void()> on_open_settings;

    ~StartMenuPopup() override {
        lifetime.reset();
        close();
        free_app_icons();
    }

    void set_side(TaskbarSide s) { settings.current_side = s; }
    void set_heights(int fh, int mh) { settings.full_height = fh; settings.mini_height = mh; }

    const std::vector<sysutil::AppEntry>& apps() {
        ensure_apps_loaded();
        return all_apps;
    }

    Window win() const override { return w_; }
    bool is_open() const override { return open_; }

    void toggle(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (open_) { wm().close_popup(this); return; }
        open_at(anchor_cx, anchor_y, side);
    }

    void open_settings_at(int anchor_cx, int anchor_y, TaskbarSide side) {
        open_at(anchor_cx, anchor_y, side);
        in_settings = true;
        settings.reset();
        if (cv) cv->invalidate_all();
    }

    void open_at(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (open_) {
            if (wm().active_popup == this) wm().close_popup(this);
            else close();
        }
        ensure_apps_loaded();
        gpu_preferences.load();
        gpu_devices = xlight::graphics::discover_gpus();
        auto& gpu_cache = xlight::graphics::launcher::cached_gpu_state();
        switcheroo_status = gpu_cache.switcheroo;
        xlight::graphics::apply_switcheroo_roles(gpu_devices, switcheroo_status);
        (void)xlight::graphics::ensure_auto_gpu_preferences(gpu_preferences, gpu_devices, switcheroo_status, false);
        gpu_cache.gpus = gpu_devices;
        gpu_cache.store = gpu_preferences;
        gpu_menu_open = false;
        gpu_context_app = -1;
        launch_notice.clear();
        const auto probe_generation = ++gpu_probe_generation;
        std::weak_ptr<int> alive = lifetime;
        wm().async.run(
            "if command -v switcherooctl >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 2s switcherooctl list 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?",
            [this, alive, probe_generation](const std::string& output) {
                if (alive.expired() || probe_generation != gpu_probe_generation) return;
                switcheroo_status = xlight::graphics::parse_switcherooctl_probe_result(
                    xlight::graphics::make_shell_probe_result(output), gpu_devices);
                xlight::graphics::apply_switcheroo_roles(gpu_devices, switcheroo_status);
                (void)xlight::graphics::ensure_auto_gpu_preferences(gpu_preferences, gpu_devices, switcheroo_status, false);
                auto& cache = xlight::graphics::launcher::cached_gpu_state();
                cache.switcheroo = switcheroo_status;
                cache.gpus = gpu_devices;
                cache.store = gpu_preferences;
                if (gpu_menu_open) open_gpu_menu(gpu_context_app, gpu_menu_rect.x, gpu_menu_rect.y);
                if (cv) cv->invalidate_all();
            });
        in_settings = false;
        settings.reset();
        settings.current_side = side;
        settings.on_back_to_apps = [this]() { in_settings = false; if (cv) cv->invalidate_all(); };
        settings.on_side_changed = [this](TaskbarSide s) { if (on_side_changed) on_side_changed(s); };
        settings.on_heights_changed = [this](int fh, int mh) { if (on_heights_changed) on_heights_changed(fh, mh); };
        settings.on_time_changed = [this]() { if (on_time_changed) on_time_changed(); };
        settings.on_redraw = [this]() { if (cv) cv->invalidate_all(); };
        settings.on_wake_anim = [this]() { if (cv) cv->wake(); };

        search.clear(false);
        search.set_placeholder("Search apps (right-click for GPU)...");
        search.set_focused(true);
        scroll_y = 0;
        hover_row = -1;
        hover_gear = false;
        rebuild_rows();

        auto& api = wm();
        int x = std::clamp(anchor_cx - pw / 2, 8, std::max(8, api.scr_w - pw - 8));
        int y = (side == TaskbarSide::Bottom) ? (anchor_y - ph - 8) : (anchor_y + 8);
        y = std::clamp(y, 8, std::max(8, api.scr_h - ph - 8));

        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask;
        w_ = XCreateWindow(api.dpy, api.root, x, y, (unsigned)pw, (unsigned)ph, 1,
                           ui::ctx().depth, InputOutput, ui::ctx().vis,
                           CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        set_ewmh_window_type(api.dpy, w_, "_NET_WM_WINDOW_TYPE_POPUP_MENU");
        cv = std::make_unique<ui::Canvas>(w_, pw, ph);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        auto* bridge = cv->add<SettingsAnimBridge>();
        bridge->owner = this;
        bridge->r = {0, 0, 0, 0};

        XMapRaised(api.dpy, w_);
        open_ = true;
        api.open_popup(this, true);
    }

    void reposition_at(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (!open_ || !w_) return;
        settings.current_side = side;
        auto& api = wm();
        int x = std::clamp(anchor_cx - pw / 2, 8, std::max(8, api.scr_w - pw - 8));
        int y = (side == TaskbarSide::Bottom) ? (anchor_y - ph - 8) : (anchor_y + 8);
        y = std::clamp(y, 8, std::max(8, api.scr_h - ph - 8));
        XMoveWindow(api.dpy, w_, x, y);
        XRaiseWindow(api.dpy, w_);
        if (cv) cv->invalidate_all();
    }

    void close() override {
        if (!open_) return;
        settings.reset();
        open_ = false;
        cv.reset();
        if (w_) { XDestroyWindow(wm().dpy, w_); w_ = 0; }
        if (on_closed) on_closed();
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_) return false;
        if (ev.type == Expose && ev.xexpose.window == w_ && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if ((ev.type == SelectionRequest && ev.xselectionrequest.owner == w_) ||
            (ev.type == SelectionNotify && ev.xselection.requestor == w_) ||
            (ev.type == SelectionClear && ev.xselectionclear.window == w_)) {
            if (in_settings) return settings.handle_xevent(w_, ev);
            return search.handle_xevent(wm().dpy, w_, ev);
        }
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (!in_settings) {
                if (search.handle_xevent(wm().dpy, w_, ev)) return true;
                if (ks == XK_Escape) {
                    if (!search.text().empty()) search.clear(true);
                    else wm().close_popup(this);
                    return true;
                }
            } else {
                if (settings.handle_xevent(w_, ev)) return true;
                if (ks == XK_Escape) {
                    in_settings = false;
                    if (cv) cv->invalidate_all();
                    return true;
                }
            }
            return true;
        }
        if (ev.type == KeyRelease) {
            if (in_settings) return settings.handle_xevent(w_, ev);
            return false;
        }
        if (!in_settings &&
            (ev.type == ButtonPress || ev.type == ButtonRelease || ev.type == MotionNotify)) {
            if (search.handle_xevent(wm().dpy, w_, ev)) return true;
            if (ev.type == ButtonPress && ev.xbutton.button == Button1 &&
                !search.rect().contains(ev.xbutton.x, ev.xbutton.y)) search.set_focused(false);
        }
        if (ev.type == MotionNotify && ev.xmotion.window == w_) {
            int x = ev.xmotion.x, y = ev.xmotion.y;
            if (in_settings) {
                settings.handle_xevent(w_, ev);
                return true;
            }
            bool hg = r_gear.contains(x, y);
            int nr = hit_row(x, y);
            int ng = -1;
            if (gpu_menu_open) {
                for (size_t i = 0; i < gpu_option_rects.size(); ++i)
                    if (gpu_option_rects[i].contains(x, y)) { ng = static_cast<int>(i); break; }
            }
            if (hg != hover_gear || nr != hover_row || ng != hover_gpu_option) {
                hover_gear = hg;
                hover_row = nr;
                hover_gpu_option = ng;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == LeaveNotify && ev.xcrossing.window == w_) {
            if (in_settings) {
                settings.on_motion(-1, -1);
                return true;
            }
            if (hover_row != -1 || hover_gear || hover_gpu_option != -1) {
                hover_row = -1; hover_gear = false; hover_gpu_option = -1;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == ButtonRelease && ev.xbutton.window == w_) {
            if (in_settings) return settings.handle_xevent(w_, ev);
            return false;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == w_) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (x < 0 || y < 0 || x >= pw || y >= ph) {
                if (in_settings && (settings.is_recording_shortcut() || settings.has_auth_prompt())) {
                    settings.handle_xevent(w_, ev);
                    return true;
                }
                wm().close_popup(this);
                return true;
            }
            if (in_settings) {
                settings.handle_xevent(w_, ev);
                return true;
            }
            if (gpu_menu_open) {
                if (gpu_menu_rect.contains(x, y)) {
                    if (ev.xbutton.button == Button1) {
                        for (size_t i = 0; i < gpu_option_rects.size(); ++i) {
                            if (gpu_option_rects[i].contains(x, y)) {
                                if (gpu_options[i].enabled) select_gpu_option(static_cast<int>(i));
                                return true;
                            }
                        }
                    }
                    return true;
                }
                gpu_menu_open = false;
                gpu_context_app = -1;
                hover_gpu_option = -1;
                if (cv) cv->invalidate_all();
                if (ev.xbutton.button != Button3) return true;
            }
            if (ev.xbutton.button == Button3) {
                int idx = hit_row(x, y);
                if (idx >= 0 && !rows[(size_t)idx].is_header)
                    open_gpu_menu(rows[(size_t)idx].app_idx, x, y);
                return true;
            }
            if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                int list_h = ph - SEARCH_BAR_H - 8;
                int max_scroll = std::max(0, total_list_h - list_h);
                scroll_y = std::clamp(scroll_y + (ev.xbutton.button == Button4 ? -36 : 36), 0, max_scroll);
                hover_row = hit_row(x, y);
                if (cv) cv->invalidate_all();
                return true;
            }
            if (ev.xbutton.button == Button1) {
                if (r_gear.contains(x, y)) {
                    if (on_open_settings) on_open_settings();
                    return true;
                }
                int idx = hit_row(x, y);
                if (idx >= 0 && !rows[(size_t)idx].is_header) {
                    launch_app(rows[(size_t)idx].app_idx);
                    return true;
                }
            }
            return true;
        }
        return false;
    }

private:
    void ensure_apps_loaded() {
        if (!all_apps.empty()) return;
        all_apps = sysutil::load_installed_apps();
        for (auto& a : all_apps) {
            if (!a.icon_name.empty()) a.icon = sysutil::load_icon_by_name(a.icon_name, 22);
        }
    }

    void free_app_icons() {
        for (auto& a : all_apps) {
            if (a.icon) { cairo_surface_destroy(a.icon); a.icon = nullptr; }
        }
    }

    void rebuild_rows() {
        rows.clear();
        std::string q = sysutil::lower_str(sysutil::trim(search.text()));
        std::vector<int> user_idx, sys_idx;
        for (int i = 0; i < (int)all_apps.size(); i++) {
            const auto& a = all_apps[(size_t)i];
            if (!q.empty()) {
                if (sysutil::lower_str(a.name).find(q) == std::string::npos &&
                    sysutil::lower_str(a.exec).find(q) == std::string::npos)
                    continue;
            }
            if (a.is_user) user_idx.push_back(i);
            else sys_idx.push_back(i);
        }

        int y = 6;
        if (!user_idx.empty()) {
            rows.push_back({true, "User Apps", -1, y, HDR_H});
            y += HDR_H;
            for (int id : user_idx) { rows.push_back({false, "", id, y, ROW_H}); y += ROW_H; }
        }
        if (!sys_idx.empty()) {
            rows.push_back({true, "System Apps", -1, y, HDR_H});
            y += HDR_H;
            for (int id : sys_idx) { rows.push_back({false, "", id, y, ROW_H}); y += ROW_H; }
        }
        total_list_h = y + 6;
    }

    int hit_row(int x, int y) const {
        int list_h = ph - SEARCH_BAR_H - 4;
        if (x < 8 || x > pw - 14 || y < 4 || y > list_h) return -1;
        int ly = y + scroll_y;
        for (int i = 0; i < (int)rows.size(); i++) {
            const auto& r = rows[(size_t)i];
            if (!r.is_header && ly >= r.y && ly < r.y + r.h) return i;
        }
        return -1;
    }

    std::string gpu_app_id(const sysutil::AppEntry& app) const {
        if (app.desktop_id.empty()) return {};
        return std::string(app.is_user ? "user:" : "system:") + app.desktop_id;
    }

    std::string build_gpu_launch_command(const xlight::graphics::LaunchPlan& plan) const {
        std::string cmd;
        if (!plan.env_unset.empty() || !plan.env_overrides.empty()) {
            cmd = "env";
            for (const auto& k : plan.env_unset)
                cmd += " -u " + sysutil::shell_quote(k);
            for (const auto& kv : plan.env_overrides)
                cmd += " " + kv.first + "=" + sysutil::shell_quote(kv.second);
            cmd += " ";
        }
        cmd += sysutil::shell_quote(plan.exec_path);
        for (const auto& arg : plan.args) cmd += " " + sysutil::shell_quote(arg);
        return cmd;
    }

    void build_gpu_options() {
        gpu_options.clear();
        gpu_option_rects.clear();
        if (gpu_context_app < 0 || gpu_context_app >= static_cast<int>(all_apps.size())) return;
        const auto& app = all_apps[static_cast<size_t>(gpu_context_app)];
        const std::string app_id = gpu_app_id(app);

        GpuMenuOption system;
        system.label = "System default";
        if (gpu_preferences.has_override(app_id) &&
            gpu_preferences.get(app_id).method == xlight::graphics::OffloadMethod::SystemDefault) {
            system.label += " (pinned)";
        }
        system.enabled = true;
        system.preference.app_id = app_id;
        system.preference.method = xlight::graphics::OffloadMethod::SystemDefault;
        gpu_options.push_back(system);

        const std::string active_default_pci =
            xlight::graphics::find_default_gpu_pci(gpu_devices, switcheroo_status);
        size_t shown_gpus = 0;
        for (const auto& gpu : gpu_devices) {
            if (shown_gpus++ >= 10) break;
            GpuMenuOption option;
            option.preference.app_id = app_id;
            option.preference.exec_path = "/bin/sh";
            option.preference.args = {"-c", app.exec};
            option.preference.target_pci_address = gpu.pci_address;
            option.preference.method =
                xlight::graphics::preferred_offload_method_for_gpu(gpu, switcheroo_status);

            const auto plan = xlight::graphics::build_launch_plan(option.preference, gpu_devices, switcheroo_status);
            option.enabled = plan.allowed;
            option.label = gpu.model_name + " [" + gpu.pci_address + "]";
            if (gpu.role != xlight::graphics::GpuRole::Unknown)
                option.label += std::string(" (") + xlight::graphics::to_string(gpu.role) + ")";
            if (!active_default_pci.empty() && gpu.pci_address == active_default_pci)
                option.label += " [default]";
            if (option.preference.method == xlight::graphics::OffloadMethod::SwitcherooControl)
                option.label += " — switcheroo";
            else if (option.preference.method == xlight::graphics::OffloadMethod::MesaDriPrime)
                option.label += " — Mesa PRIME";
            else if (option.preference.method == xlight::graphics::OffloadMethod::NvidiaPrimeOffload)
                option.label += " — NVIDIA PRIME";
            else
                option.label += " — unavailable";
            if (!option.enabled && option.preference.method != xlight::graphics::OffloadMethod::Unsupported)
                option.label += " (not available)";
            gpu_options.push_back(std::move(option));
        }
        if (gpu_devices.size() > 10) {
            GpuMenuOption more;
            more.label = "Additional GPUs omitted";
            more.enabled = false;
            gpu_options.push_back(std::move(more));
        }
        if (gpu_devices.empty()) {
            GpuMenuOption none;
            none.label = "No graphics devices detected";
            none.enabled = false;
            gpu_options.push_back(std::move(none));
        }
    }

    void open_gpu_menu(int app_idx, int x, int y) {
        gpu_context_app = app_idx;
        launch_notice.clear();
        build_gpu_options();
        const int menu_w = std::min(350, pw - 16);
        const int header_h = 28, option_h = 29;
        const int menu_h = header_h + option_h * static_cast<int>(gpu_options.size()) + 8;
        const int list_h = ph - SEARCH_BAR_H - 4;
        const int mx = std::clamp(x, 8, std::max(8, pw - menu_w - 8));
        const int my = std::clamp(y, 4, std::max(4, list_h - menu_h - 4));
        gpu_menu_rect = {mx, my, menu_w, menu_h};
        gpu_option_rects.clear();
        for (size_t i = 0; i < gpu_options.size(); ++i)
            gpu_option_rects.push_back({mx + 5, my + header_h + static_cast<int>(i) * option_h,
                                        menu_w - 10, option_h});
        gpu_menu_open = true;
        hover_gpu_option = -1;
        if (cv) cv->invalidate_all();
    }

    void select_gpu_option(int option_idx) {
        if (option_idx < 0 || option_idx >= static_cast<int>(gpu_options.size()) ||
            gpu_context_app < 0 || gpu_context_app >= static_cast<int>(all_apps.size())) return;
        const auto& app = all_apps[static_cast<size_t>(gpu_context_app)];
        const std::string app_id = gpu_app_id(app);
        if (app_id.empty()) {
            launch_notice = "This application has no stable desktop-file ID.";
            gpu_menu_open = false;
            if (cv) cv->invalidate_all();
            return;
        }
        const auto option = gpu_options[static_cast<size_t>(option_idx)];
        if (option.preference.method == xlight::graphics::OffloadMethod::SystemDefault) {
            if (gpu_preferences.default_policy() != xlight::graphics::DefaultGpuPolicy::SystemDefault ||
                app.prefers_non_default_gpu) {
                gpu_preferences.set_pinned_default(app_id);
            } else {
                gpu_preferences.reset(app_id);
            }
        } else {
            gpu_preferences.set(option.preference);
        }
        if (!gpu_preferences.save()) {
            launch_notice = "Could not save the per-application GPU preference.";
            gpu_menu_open = false;
            if (cv) cv->invalidate_all();
            return;
        }
        xlight::graphics::launcher::cached_gpu_state().store = gpu_preferences;
        gpu_menu_open = false;
        launch_notice.clear();
        launch_app(gpu_context_app);
    }

    void draw_gpu_menu(cairo_t* cr) {
        if (!gpu_menu_open) return;
        fw::Cairo c(cr);
        c.fill_stroke_rounded_rect(gpu_menu_rect.x, gpu_menu_rect.y, gpu_menu_rect.w, gpu_menu_rect.h,
                                   7, theme::title_inactive, theme::border_inactive, 1.0);
        std::string hdr = "Launch using GPU";
        if (gpu_context_app >= 0 && gpu_context_app < static_cast<int>(all_apps.size())) {
            const std::string bin = xlight::graphics::launcher::first_non_env_binary(
                all_apps[static_cast<size_t>(gpu_context_app)].exec);
            if (!bin.empty() && xlight::graphics::launcher::is_binary_running_for_user(bin))
                hdr += " (close app first to switch)";
        }
        c.text(gpu_menu_rect.x + 12, gpu_menu_rect.y + 19, hdr, 10.6, theme::text_active, true);
        for (size_t i = 0; i < gpu_option_rects.size(); ++i) {
            const auto& r = gpu_option_rects[i];
            if (static_cast<int>(i) == hover_gpu_option)
                c.fill_rounded_rect(r.x + 2, r.y + 2, r.w - 4, r.h - 4, 4, theme::title_active);
            cairo_save(cr);
            cairo_rectangle(cr, r.x + 6, r.y + 2, r.w - 12, r.h - 4);
            cairo_clip(cr);
            c.text(r.x + 8, r.y + 19, gpu_options[i].label, 9.4,
                   gpu_options[i].enabled ? theme::text_active : theme::text_inactive,
                   gpu_options[i].enabled && i == 0);
            cairo_restore(cr);
        }
    }

    void launch_app(int app_idx) {
        if (app_idx < 0 || app_idx >= (int)all_apps.size()) return;
        launch_notice.clear();
        const auto& app = all_apps[(size_t)app_idx];
        std::string cmd = app.exec;
        const std::string app_id = gpu_app_id(app);
        std::optional<xlight::graphics::AppGpuPreference> explicit_override;
        if (!app_id.empty()) explicit_override = gpu_preferences.find(app_id);
        if (explicit_override.has_value()) {
            const auto& pref = *explicit_override;
            if (pref.method == xlight::graphics::OffloadMethod::SwitcherooControl &&
                switcheroo_status.state == xlight::graphics::CapabilityState::Unknown &&
                !switcheroo_status.service_queried && !switcheroo_status.query_failed) {
                launch_notice = "GPU availability is still being checked. Try launching this application again in a moment.";
                gpu_menu_open = false;
                if (cv) cv->invalidate_all();
                return;
            }
        }
        const auto plan = xlight::graphics::build_effective_launch_plan(
            explicit_override, app.prefers_non_default_gpu,
            gpu_preferences.default_policy(), gpu_preferences.default_policy_pci(),
            gpu_devices, switcheroo_status, "/bin/sh", {"-c", app.exec}, true);
        if (!plan.allowed) {
            launch_notice = "GPU preference unavailable: " + plan.explanation;
            gpu_menu_open = false;
            if (cv) cv->invalidate_all();
            return;
        }
        if (!plan.env_overrides.empty() || !plan.env_unset.empty() ||
            plan.effective_method != xlight::graphics::OffloadMethod::SystemDefault) {
            const std::string bin = xlight::graphics::launcher::first_non_env_binary(app.exec);
            if (plan.effective_method != xlight::graphics::OffloadMethod::SystemDefault &&
                !bin.empty() && xlight::graphics::launcher::is_binary_running_for_user(bin)) {
                std::fprintf(stderr,
                    "xlight: warning: '%s' is already running; close all windows and relaunch for GPU '%s' to apply.\n",
                    xlight::graphics::launcher::path_basename_lower(bin).c_str(),
                    plan.target_pci_address.c_str());
            }
            cmd = build_gpu_launch_command(plan);
        }
        wm().close_popup(this);
        if (wm().spawn) wm().spawn(cmd.c_str());
    }

    void launch_first() {
        for (const auto& r : rows) {
            if (!r.is_header) { launch_app(r.app_idx); return; }
        }
    }

    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        if (in_settings) {
            settings.draw(cr, pw, ph);
            return;
        }

        int list_h = ph - SEARCH_BAR_H;
        cairo_save(cr);
        cairo_rectangle(cr, 0, 0, pw, list_h);
        cairo_clip(cr);

        if (rows.empty()) {
            c.text(18, 36, "No matching applications", 12.5, theme::text_inactive, false);
        } else {
            for (int i = 0; i < (int)rows.size(); i++) {
                const auto& row = rows[(size_t)i];
                int ry = row.y - scroll_y;
                if (ry + row.h < 0 || ry > list_h) continue;

                if (row.is_header) {
                    c.text(14, ry + 17, row.header_text, 11.0, theme::accent, true);
                } else {
                    const auto& app = all_apps[(size_t)row.app_idx];
                    if (i == hover_row) {
                        c.fill_rounded_rect(8, ry + 2, pw - 22, row.h - 4, 6, theme::title_active);
                    }
                    sysutil::draw_app_icon(cr, app.icon, app.name, 16, ry + (row.h - 22) / 2.0, 22);
                    cairo_save(cr);
                    cairo_rectangle(cr, 46, ry, pw - 64, row.h);
                    cairo_clip(cr);
                    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
                    cairo_set_font_size(cr, 12.5);
                    cairo_font_extents_t fe; cairo_font_extents(cr, &fe);
                    c.set_color(i == hover_row ? theme::active_tokens().text_primary
                                               : theme::active_tokens().text_secondary);
                    c.show_text_raw(46, ry + (row.h + fe.ascent - fe.descent) / 2.0, app.name);
                    cairo_restore(cr);
                }
            }
        }

        if (total_list_h > list_h) {
            double ratio = (double)list_h / total_list_h;
            double thumb_h = std::max(24.0, list_h * ratio);
            double max_scroll = total_list_h - list_h;
            double thumb_y = (list_h - thumb_h) * (scroll_y / max_scroll);
            c.fill_rounded_rect(pw - 7, thumb_y + 2, 4, thumb_h - 4, 2, theme::btn_neutral);
        }
        cairo_restore(cr);

        c.fill_rect(0, list_h, pw, SEARCH_BAR_H, theme::title_inactive);
        c.fill_rect(0, list_h, pw, 1, theme::border_inactive);

        r_gear   = {pw - 42, list_h + 9, 32, 32};
        r_search = {10, list_h + 9, pw - 60, 32};
        search.set_rect(r_search);
        search.draw(cr);

        c.fill_rounded_rect(r_gear.x, r_gear.y, r_gear.w, r_gear.h, 6,
                            hover_gear ? theme::active_tokens().surface_selected
                                       : theme::active_tokens().surface_card);
        SettingsView::draw_gear_icon(cr, r_gear.x + 16, r_gear.y + 16, 8.0,
                                     hover_gear ? theme::text_active : theme::text_inactive);

        if (!launch_notice.empty()) {
            const int ny = std::max(4, list_h - 32);
            c.fill_rounded_rect(8, ny, pw - 16, 26, 5, theme::btn_neutral);
            c.text(14, ny + 17, launch_notice, 9.0, theme::text_active, false);
        }
        draw_gpu_menu(cr);
    }
};
