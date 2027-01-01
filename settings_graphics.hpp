#pragma once
// settings_graphics.hpp - Device-agnostic Graphics & GPU Preferences panel for Xlight Settings.
// Manages the global session GPU policy (environment.d + D-Bus/systemd + launched apps,
// keeping Xorg/Picom isolated) and per-application GPU overrides stored in gpu-preferences.conf.

#include <X11/Xlib.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "framework.hpp"
#include "gpu_launcher.hpp"
#include "wm_types.hpp"

class GraphicsPanel {
public:
    std::function<void()> on_redraw;

    ~GraphicsPanel() { lifetime_.reset(); }

    void reset() {
        hover_code_ = -1;
        override_scroll_ = 0;
        gpu_scroll_ = 0;
    }

    void open() {
        reset();
        refresh();
    }

    void refresh() {
        store_.load();
        gpus_ = xlight::graphics::discover_gpus();
        desktop_entries_ = xlight::graphics::launcher::load_desktop_gpu_entries();
        auto& cache = xlight::graphics::launcher::cached_gpu_state();
        sw_ = cache.switcheroo;
        xlight::graphics::apply_switcheroo_roles(gpus_, sw_);
        (void)xlight::graphics::ensure_auto_gpu_preferences(store_, gpus_, sw_, false);
        cache.gpus = gpus_;
        cache.store = store_;
        rebuild_override_rows();
        start_probes();
        redraw();
    }

    bool handle_xevent(Window win, XEvent& ev) {
        if (ev.type == MotionNotify) return on_motion(ev.xmotion.x, ev.xmotion.y);
        if (ev.type == ButtonPress) {
            const int x = ev.xbutton.x, y = ev.xbutton.y;
            const std::string footer_text = status_.empty()
                ? "Close & relaunch single-instance apps (e.g. Chrome) after changing GPU."
                : status_;
            if (fw::copy_text_on_right_click(wm().dpy, win, ev, status_rect_, footer_text,
                    [this]() { status_ = lang::translate("copied to clipboard"); redraw(); })) return true;
            if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                r_override_list_.contains(x, y)) {
                const int max_s = std::max(0, static_cast<int>(override_rows_.size()) * OVR_ROW_H + 8 - r_override_list_.h);
                override_scroll_ = std::clamp(override_scroll_ + (ev.xbutton.button == Button4 ? -28 : 28), 0, max_s);
                redraw();
                return true;
            }
            if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                r_gpu_list_.contains(x, y)) {
                const int max_s = std::max(0, static_cast<int>(gpus_.size()) * GPU_ROW_H + 6 - r_gpu_list_.h);
                gpu_scroll_ = std::clamp(gpu_scroll_ + (ev.xbutton.button == Button4 ? -28 : 28), 0, max_s);
                redraw();
                return true;
            }
            if (ev.xbutton.button == Button1) return on_click(x, y);
        }
        return false;
    }

    bool on_motion(int x, int y) {
        const int next = (x < 0 || y < 0) ? -1 : hit_test(x, y);
        if (next != hover_code_) {
            hover_code_ = next;
            redraw();
            return true;
        }
        return false;
    }

    bool on_click(int x, int y) {
        const int h = hit_test(x, y);
        if (h == 1) { refresh(); return true; }
        if (h >= 10 && h <= 13) { apply_default_policy_chip(h - 10); return true; }
        if (h >= 1000 && h < 2000) {
            const size_t idx = static_cast<size_t>(h - 1000);
            if (idx < override_rows_.size()) cycle_override(idx);
            return true;
        }
        if (h >= 2000 && h < 3000) {
            const size_t idx = static_cast<size_t>(h - 2000);
            if (idx < override_rows_.size()) reset_override(idx);
            return true;
        }
        return false;
    }

    void draw(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        const auto& t = theme::active_tokens();
        c.fill_rect(0, 0, w, h, t.window_bg);

        // Header + Refresh
        c.text(14, 24, "Graphics & GPU", 15.0, t.text_primary, true);
        r_refresh_ = {w - 90, 8, 76, 24};
        draw_chip(c, r_refresh_, "Refresh", false, hover_code_ == 1);

        // Compact session probe pills
        const int gap = 4;
        const int pill_w = std::max(54, (w - 28 - gap * 4) / 5);
        struct ProbePill { const char* name; xlight::graphics::CapabilityState state; bool sw; };
        const ProbePill pills[5] = {
            {"GLX", glx_rec_.state, glx_rec_.is_software},
            {"Vulkan", vk_rec_.state, vk_rec_.is_software},
            {"VA-API", va_rec_.state, false},
            {"switch", sw_.state, false},
            {"Picom", comp_rec_.backend_state, false}
        };
        for (int i = 0; i < 5; ++i) {
            const ui::Rect pr{14 + i * (pill_w + gap), 38, pill_w, 22};
            ui::Color fg = t.text_muted, bg = t.surface_sunken;
            std::string label = std::string(pills[i].name) + ": ";
            switch (pills[i].state) {
                case xlight::graphics::CapabilityState::Validated:
                    label += pills[i].sw ? "SW" : "OK";
                    fg = pills[i].sw ? t.warning : t.success;
                    bg = pills[i].sw ? t.warning_bg : t.success_bg;
                    break;
                case xlight::graphics::CapabilityState::Available:
                    label += "Avail";
                    fg = t.info; bg = t.info_bg;
                    break;
                case xlight::graphics::CapabilityState::Failed:
                    label += "Fail";
                    fg = t.error; bg = t.error_bg;
                    break;
                case xlight::graphics::CapabilityState::NotApplicable:
                    label += "N/A";
                    break;
                default:
                    label += "?";
                    break;
            }
            c.fill_rounded_rect(pr.x, pr.y, pr.w, pr.h, 5.0, bg);
            c.text_centered(pr, label, 9.0, fg, true);
        }

        // Detected GPUs section
        c.text(14, 78, "Detected GPUs", 11.0, t.text_secondary, true);
        const int gpu_list_h = std::min(92, std::max(54, static_cast<int>(gpus_.size()) * GPU_ROW_H + 6));
        r_gpu_list_ = {14, 84, w - 28, gpu_list_h};
        c.fill_stroke_rounded_rect(r_gpu_list_.x, r_gpu_list_.y, r_gpu_list_.w, r_gpu_list_.h,
                                   6.0, t.surface_card, t.border, 1.0);
        const std::string default_pci = xlight::graphics::find_default_gpu_pci(gpus_, sw_);
        cairo_save(cr);
        cairo_rectangle(cr, r_gpu_list_.x + 2, r_gpu_list_.y + 2, r_gpu_list_.w - 4, r_gpu_list_.h - 4);
        cairo_clip(cr);
        if (gpus_.empty()) {
            c.text(r_gpu_list_.x + 10, r_gpu_list_.y + 26, "No PCI graphics controllers detected.", 10.5, t.text_muted);
        } else {
            for (size_t i = 0; i < gpus_.size(); ++i) {
                const auto& g = gpus_[i];
                const int ry = r_gpu_list_.y + 3 + static_cast<int>(i) * GPU_ROW_H - gpu_scroll_;
                if (ry + GPU_ROW_H < r_gpu_list_.y || ry > r_gpu_list_.y + r_gpu_list_.h) continue;
                std::string title = g.model_name + "  [" + g.pci_address + "]";
                if (!default_pci.empty() && g.pci_address == default_pci) title += "  (default)";
                c.text_ellipsized_raw(r_gpu_list_.x + 10, ry + 1, r_gpu_list_.w - 20, 18,
                                      title, 10.5, t.text_primary, true);
                std::string meta = "driver: " + (g.bound_driver.empty() ? std::string("unbound") : g.bound_driver) +
                    " · role: " + xlight::graphics::to_string(g.role) +
                    " · display: " + (g.drives_display ? "yes" : "no") +
                    " · render: " + (!g.has_render_node ? "none" : (g.render_node_accessible ? "ok" : "denied"));
                c.text_ellipsized_raw(r_gpu_list_.x + 10, ry + 18, r_gpu_list_.w - 20, 16,
                                      meta, 9.2, t.text_muted, false);
            }
        }
        cairo_restore(cr);

        // Default policy section
        int py = r_gpu_list_.y + r_gpu_list_.h + 18;
        c.text(14, py, "Global session GPU policy (D-Bus/systemd + apps; X/Picom isolated)",
               10.2, t.text_secondary, true);
        py += 8;
        const size_t usable = usable_gpu_count();
        if (usable < 2) {
            for (int i = 0; i < 4; ++i) r_policy_[i] = {};
            c.fill_rounded_rect(14, py, w - 28, 28, 6.0, t.surface_sunken);
            c.text(24, py + 18, "Single usable GPU detected — system default applies.", 10.0, t.text_muted);
            py += 40;
        } else {
            const char* labels[4] = {"System", "Power save", "Discrete", "Specific"};
            const xlight::graphics::DefaultGpuPolicy pols[4] = {
                xlight::graphics::DefaultGpuPolicy::SystemDefault,
                xlight::graphics::DefaultGpuPolicy::PowerSaving,
                xlight::graphics::DefaultGpuPolicy::HighPerformance,
                xlight::graphics::DefaultGpuPolicy::SpecificGpu
            };
            const int cw = (w - 28 - gap * 3) / 4;
            for (int i = 0; i < 4; ++i) {
                r_policy_[i] = {14 + i * (cw + gap), py, cw, 26};
                const bool active = store_.default_policy() == pols[i];
                draw_chip(c, r_policy_[i], labels[i], active, hover_code_ == 10 + i);
            }
            py += 32;
            std::string pol_detail = "Current: ";
            if (store_.default_policy() == xlight::graphics::DefaultGpuPolicy::SpecificGpu)
                pol_detail += store_.default_policy_pci() + " (click Specific to cycle GPUs)";
            else
                pol_detail += xlight::graphics::to_string(store_.default_policy());
            c.text(14, py + 10, pol_detail, 9.2, t.text_muted);
            py += 20;
        }

        // Per-application overrides list
        c.text(14, py + 4, "Per-application GPU overrides", 11.0, t.text_secondary, true);
        py += 10;
        const int footer_h = 34;
        r_override_list_ = {14, py, w - 28, std::max(58, h - py - footer_h - 6)};
        c.fill_stroke_rounded_rect(r_override_list_.x, r_override_list_.y,
                                   r_override_list_.w, r_override_list_.h,
                                   6.0, t.surface_card, t.border, 1.0);
        cycle_rects_.assign(override_rows_.size(), ui::Rect{});
        reset_rects_.assign(override_rows_.size(), ui::Rect{});

        cairo_save(cr);
        cairo_rectangle(cr, r_override_list_.x + 2, r_override_list_.y + 2,
                        r_override_list_.w - 4, r_override_list_.h - 4);
        cairo_clip(cr);
        if (override_rows_.empty()) {
            c.text_ellipsized_raw(r_override_list_.x + 10, r_override_list_.y + 12,
                                  r_override_list_.w - 20, 20,
                                  "No per-app overrides. Right-click an app in Start Menu to assign one.",
                                  9.8, t.text_muted);
            c.text_ellipsized_raw(r_override_list_.x + 10, r_override_list_.y + 32,
                                  r_override_list_.w - 20, 20,
                                  "CLI check: xlight-gpu-launch --explain <app>",
                                  9.2, t.text_muted);
        } else {
            for (size_t i = 0; i < override_rows_.size(); ++i) {
                const auto& row = override_rows_[i];
                const int ry = r_override_list_.y + 4 + static_cast<int>(i) * OVR_ROW_H - override_scroll_;
                if (ry + OVR_ROW_H < r_override_list_.y || ry > r_override_list_.y + r_override_list_.h) continue;
                const int rw = r_override_list_.w - 12;
                const int rx = r_override_list_.x + 6;
                c.fill_rounded_rect(rx, ry, rw, OVR_ROW_H - 4, 5.0, t.surface_elevated);
                const ui::Rect rb{rx + rw - 52, ry + 8, 46, 22};
                const ui::Rect cb{rb.x - 56, ry + 8, 52, 22};
                reset_rects_[i] = rb;
                cycle_rects_[i] = cb;
                draw_chip(c, cb, "Cycle", false, hover_code_ == 1000 + static_cast<int>(i));
                draw_chip(c, rb, "Reset", false, hover_code_ == 2000 + static_cast<int>(i));
                const int text_w = std::max(40, cb.x - rx - 14);
                c.text_ellipsized_raw(rx + 8, ry + 2, text_w, 18, row.display_name, 10.2, t.text_primary, true);
                c.text_ellipsized_raw(rx + 8, ry + 19, text_w, 16, row.detail, 8.9, t.text_muted);
            }
        }
        cairo_restore(cr);

        // Footer status / safety notice
        status_rect_ = {14, h - footer_h, w - 28, footer_h - 6};
        c.fill_rounded_rect(status_rect_.x, status_rect_.y, status_rect_.w, status_rect_.h, 5.0, t.surface_sunken);
        const std::string foot = status_.empty()
            ? "Close & relaunch single-instance apps (e.g. Chrome) after changing GPU."
            : status_;
        c.text_ellipsized_raw(22, h - footer_h, w - 44, footer_h - 6, foot, 9.2, t.text_secondary);
    }

private:
    static constexpr int GPU_ROW_H = 38;
    static constexpr int OVR_ROW_H = 42;

    struct OverrideRow {
        std::string app_id;
        std::string display_name;
        std::string detail;
    };

    xlight::graphics::AppPreferenceStore store_;
    std::vector<xlight::graphics::GpuDevice> gpus_;
    std::vector<xlight::graphics::launcher::DesktopGpuEntry> desktop_entries_;
    xlight::graphics::SwitcherooStatus sw_;
    xlight::graphics::CapabilityRecord glx_rec_{"OpenGL/GLX", xlight::graphics::CapabilityState::NotTested, false, {}, {}, {}},
        vk_rec_{"Vulkan", xlight::graphics::CapabilityState::NotTested, false, {}, {}, {}},
        va_rec_{"VA-API", xlight::graphics::CapabilityState::NotTested, false, {}, {}, {}};
    xlight::graphics::CompositorStatus comp_rec_;
    std::vector<OverrideRow> override_rows_;
    std::vector<ui::Rect> cycle_rects_, reset_rects_;
    ui::Rect r_refresh_{}, r_gpu_list_{}, r_override_list_{}, r_policy_[4]{};
    int hover_code_ = -1, gpu_scroll_ = 0, override_scroll_ = 0;
    std::string status_;
    ui::Rect status_rect_{};
    unsigned long long generation_ = 0;
    std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
    bool picom_done_ = false, picom_running_ = false;
    std::string picom_args_, picom_ver_;

    void redraw() { if (on_redraw) on_redraw(); }

    size_t usable_gpu_count() const {
        return static_cast<size_t>(std::count_if(gpus_.begin(), gpus_.end(),
            [](const xlight::graphics::GpuDevice& g) {
                return !g.bound_driver.empty() && g.has_render_node && g.render_node_accessible;
            }));
    }

    static void draw_chip(fw::Cairo& c, const ui::Rect& r, const std::string& label,
                          bool active, bool hovered) {
        const auto& t = theme::active_tokens();
        c.fill_stroke_rounded_rect(r.x, r.y, r.w, r.h, 5.0,
            active ? t.surface_selected : (hovered ? t.surface_hover : t.surface_elevated),
            active ? t.accent : t.border, active ? 1.4 : 1.0);
        c.text_centered(r, label, 9.2, active ? t.accent : t.text_primary, active);
    }

    int hit_test(int x, int y) const {
        if (r_refresh_.contains(x, y)) return 1;
        for (int i = 0; i < 4; ++i) {
            if (!r_policy_[i].empty() && r_policy_[i].contains(x, y)) return 10 + i;
        }
        if (r_override_list_.contains(x, y)) {
            for (size_t i = 0; i < cycle_rects_.size(); ++i) {
                if (!cycle_rects_[i].empty() && cycle_rects_[i].contains(x, y)) return 1000 + static_cast<int>(i);
                if (!reset_rects_[i].empty() && reset_rects_[i].contains(x, y)) return 2000 + static_cast<int>(i);
            }
        }
        return -1;
    }

    void sync_session_environment() {
        const auto sess = xlight::graphics::build_session_env_plan(
            store_.default_policy(), store_.default_policy_pci(), gpus_, sw_);
        (void)xlight::graphics::sync_environment_d_file(sess);
        const std::string cmd = xlight::graphics::build_dbus_systemd_sync_command(sess);
        wm().async.run(cmd, nullptr);
    }

    void save_and_sync_store(const std::string& msg, bool sync_session = false) {
        if (!store_.save()) {
            status_ = "Could not save GPU preferences.";
            redraw();
            return;
        }
        xlight::graphics::launcher::cached_gpu_state().store = store_;
        if (sync_session) sync_session_environment();
        rebuild_override_rows();
        status_ = msg;
        redraw();
    }

    void apply_default_policy_chip(int idx) {
        if (usable_gpu_count() < 2) return;
        if (idx == 0) store_.set_default_policy(xlight::graphics::DefaultGpuPolicy::SystemDefault);
        else if (idx == 1) store_.set_default_policy(xlight::graphics::DefaultGpuPolicy::PowerSaving);
        else if (idx == 2) store_.set_default_policy(xlight::graphics::DefaultGpuPolicy::HighPerformance);
        else if (idx == 3) {
            std::vector<std::string> usable_pcis;
            for (const auto& g : gpus_) {
                if (!g.bound_driver.empty() && g.has_render_node && g.render_node_accessible)
                    usable_pcis.push_back(g.pci_address);
            }
            if (usable_pcis.empty()) return;
            size_t next = 0;
            if (store_.default_policy() == xlight::graphics::DefaultGpuPolicy::SpecificGpu) {
                auto it = std::find(usable_pcis.begin(), usable_pcis.end(), store_.default_policy_pci());
                if (it != usable_pcis.end()) next = (static_cast<size_t>(it - usable_pcis.begin()) + 1) % usable_pcis.size();
            }
            store_.set_default_policy(xlight::graphics::DefaultGpuPolicy::SpecificGpu, usable_pcis[next]);
        }
        save_and_sync_store("Saved global session GPU policy: " +
                            std::string(xlight::graphics::to_string(store_.default_policy())) +
                            (store_.default_policy_pci().empty() ? "" : " (" + store_.default_policy_pci() + ")") +
                            ". Reopen running apps to apply.",
                            true);
    }

    void cycle_override(size_t row_idx) {
        const std::string app_id = override_rows_[row_idx].app_id;
        std::vector<std::string> usable_pcis;
        for (const auto& g : gpus_) {
            if (!g.bound_driver.empty() && g.has_render_node && g.render_node_accessible)
                usable_pcis.push_back(g.pci_address);
        }
        if (usable_pcis.empty()) return;
        const auto cur = store_.get(app_id);
        int cur_idx = -1;
        if (cur.method != xlight::graphics::OffloadMethod::SystemDefault) {
            auto it = std::find(usable_pcis.begin(), usable_pcis.end(), cur.target_pci_address);
            if (it != usable_pcis.end()) cur_idx = static_cast<int>(it - usable_pcis.begin());
        }
        if (cur_idx + 1 >= static_cast<int>(usable_pcis.size())) {
            store_.set_pinned_default(app_id);
            save_and_sync_store("Pinned " + override_rows_[row_idx].display_name + " to System default. Restart if open.");
            return;
        }
        const std::string next_pci = usable_pcis[static_cast<size_t>(cur_idx + 1)];
        xlight::graphics::AppGpuPreference pref;
        pref.app_id = app_id;
        pref.target_pci_address = next_pci;
        for (const auto& g : gpus_) {
            if (g.pci_address == next_pci) {
                pref.method = xlight::graphics::preferred_offload_method_for_gpu(g, sw_);
                break;
            }
        }
        if (pref.method == xlight::graphics::OffloadMethod::Unsupported) {
            status_ = "Selected GPU " + next_pci + " has no supported offload method.";
            redraw();
            return;
        }
        store_.set(pref);
        save_and_sync_store("Updated " + override_rows_[row_idx].display_name + " -> " + next_pci + ". Restart app if running.");
    }

    void reset_override(size_t row_idx) {
        const std::string name = override_rows_[row_idx].display_name;
        store_.reset(override_rows_[row_idx].app_id);
        save_and_sync_store("Removed override for " + name + " (inherits default policy).");
    }

    void rebuild_override_rows() {
        override_rows_.clear();
        for (const auto& kv : store_.entries()) {
            const auto& pref = kv.second;
            OverrideRow row;
            row.app_id = pref.app_id;
            row.display_name = pref.app_id;
            const size_t colon = pref.app_id.find(':');
            const std::string did = (colon == std::string::npos) ? pref.app_id : pref.app_id.substr(colon + 1);
            for (const auto& d : desktop_entries_) {
                if (d.desktop_id == did && !d.name.empty()) {
                    row.display_name = d.name + " (" + did + ")";
                    break;
                }
            }
            if (pref.method == xlight::graphics::OffloadMethod::SystemDefault) {
                row.detail = "System default (explicitly pinned)";
            } else {
                row.detail = std::string(xlight::graphics::to_string(pref.method)) +
                             " -> " + pref.target_pci_address;
            }
            override_rows_.push_back(std::move(row));
        }
    }

    void recompute_picom() {
        if (!picom_done_) return;
        const auto cli = xlight::graphics::detail::parse_picom_cli_args(picom_args_);
        std::string path = cli.config_path;
        std::ostringstream cfg;
        if (path != "/dev/null" && !path.empty()) {
            std::ifstream f(path); if (f) cfg << f.rdbuf();
        } else if (path.empty()) {
            const char* xdg = std::getenv("XDG_CONFIG_HOME");
            const char* home = std::getenv("HOME");
            const std::string user_p = (xdg && *xdg) ? std::string(xdg) + "/picom/picom.conf"
                : ((home && *home) ? std::string(home) + "/.config/picom/picom.conf" : std::string());
            std::ifstream uf(user_p);
            if (uf) { path = user_p; cfg << uf.rdbuf(); }
            else {
                std::ifstream sf("/etc/xdg/picom.conf");
                if (sf) { path = "/etc/xdg/picom.conf"; cfg << sf.rdbuf(); }
            }
        }
        const bool glx_known = glx_rec_.state == xlight::graphics::CapabilityState::Validated ||
                               glx_rec_.state == xlight::graphics::CapabilityState::Failed;
        const bool glx_ok = glx_rec_.state == xlight::graphics::CapabilityState::Validated && !glx_rec_.is_software;
        comp_rec_ = xlight::graphics::evaluate_picom_config(
            cfg.str(), path, picom_running_, glx_ok, picom_ver_, picom_args_, glx_known);
    }

    void start_probes() {
        const auto gen = ++generation_;
        picom_done_ = false;
        std::weak_ptr<int> alive = lifetime_;
        wm().async.run("if command -v glxinfo >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s glxinfo -B 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?",
            [this, alive, gen](const std::string& out) {
                if (alive.expired() || gen != generation_) return;
                glx_rec_ = xlight::graphics::parse_glxinfo_output(xlight::graphics::make_shell_probe_result(out));
                recompute_picom(); redraw();
            });
        wm().async.run("if command -v vulkaninfo >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s vulkaninfo --summary 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?",
            [this, alive, gen](const std::string& out) {
                if (alive.expired() || gen != generation_) return;
                vk_rec_ = xlight::graphics::parse_vulkaninfo_output(xlight::graphics::make_shell_probe_result(out));
                redraw();
            });
        wm().async.run("if command -v vainfo >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s vainfo 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?",
            [this, alive, gen](const std::string& out) {
                if (alive.expired() || gen != generation_) return;
                va_rec_ = xlight::graphics::parse_vainfo_output(xlight::graphics::make_shell_probe_result(out));
                redraw();
            });
        wm().async.run("if command -v switcherooctl >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s switcherooctl list 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?",
            [this, alive, gen](const std::string& out) {
                if (alive.expired() || gen != generation_) return;
                sw_ = xlight::graphics::parse_switcherooctl_probe_result(xlight::graphics::make_shell_probe_result(out), gpus_);
                xlight::graphics::apply_switcheroo_roles(gpus_, sw_);
                (void)xlight::graphics::ensure_auto_gpu_preferences(store_, gpus_, sw_, false);
                auto& cache = xlight::graphics::launcher::cached_gpu_state();
                cache.switcheroo = sw_;
                cache.gpus = gpus_;
                cache.store = store_;
                redraw();
            });
        static const char* kPicomProbe = R"SH(
uid=$(id -u)
pid=""
if command -v pgrep >/dev/null 2>&1; then
    for p in $(pgrep -u "$uid" -x picom 2>/dev/null); do
        if [ -n "${DISPLAY:-}" ] && [ -r "/proc/$p/environ" ]; then
            if tr '\0' '\n' < "/proc/$p/environ" 2>/dev/null | grep -Fxq "DISPLAY=$DISPLAY"; then pid="$p"; break; fi
        elif [ -z "$pid" ]; then pid="$p"; fi
    done
fi
if [ -n "$pid" ]; then
    printf 'STATE=RUNNING\n'
    if [ -r "/proc/$pid/cmdline" ]; then printf 'ARGS='; tr '\0' '\037' < "/proc/$pid/cmdline" 2>/dev/null; printf '\n'; fi
else printf 'STATE=STOPPED\n'; fi
if command -v picom >/dev/null 2>&1 && command -v timeout >/dev/null 2>&1; then
    printf 'VERSION=%s\n' "$(timeout 2s picom --version 2>/dev/null | head -n 1 || true)"
fi
)SH";
        wm().async.run(kPicomProbe, [this, alive, gen](const std::string& out) {
            if (alive.expired() || gen != generation_) return;
            picom_done_ = true; picom_running_ = false; picom_args_.clear(); picom_ver_.clear();
            std::istringstream iss(out); std::string line;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line == "STATE=RUNNING") picom_running_ = true;
                else if (line.rfind("ARGS=", 0) == 0) picom_args_ = line.substr(5);
                else if (line.rfind("VERSION=", 0) == 0) picom_ver_ = sysutil::trim(line.substr(8));
            }
            recompute_picom(); redraw();
        });
    }
};