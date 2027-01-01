// settings_drivers.hpp - Devices & Drivers detection, status checking, and install/update panel.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "framework.hpp"
#include "graphics_manager.hpp"
#include "sys_utils.hpp"
#include "privilege.hpp"
#include "wm_types.hpp"

class DevicesPanel {
public:
    enum class DriverState {
        Installed,
        UpdateAvailable,
        DriverAvailable,
        MissingDriver,
        BuiltIn
    };

    struct DeviceItem {
        std::string bus_type;   // "PCI" or "USB"
        std::string bus_id;     // e.g. "00:02.0 [8086:5917]"
        std::string category;   // GPU, Network, Audio, Storage, Bluetooth, Input, USB, System
        std::string name;
        std::string driver;     // currently bound driver
        std::string version;    // driver/kernel version
        std::string modules;    // available kernel modules
        std::string pkg;        // owning or target package
        DriverState state = DriverState::BuiltIn;
        std::string candidate;  // new version, recommended pkg, or "modprobe:<mod>"
    };

    std::function<void()> on_redraw;
    std::function<void()> on_wake_anim;
    std::function<void(const std::string& desc, const std::string& inner_cmd,
                       std::function<void(int exit_code, const std::string& out)>)> on_run_privileged;

    DevicesPanel() {
        search_box.set_placeholder("Filter devices, drivers, or packages...");
        search_box.on_redraw = [this]() { redraw(); };
        search_box.on_change = [this](const std::string&) {
            scroll_y = 0;
            rebuild_filter();
            redraw();
        };
    }

    void reset() {
        search_box.set_focused(false);
        hover_code = -1;
        scroll_y = 0;
    }

    void open() {
        reset();
        if (!has_scanned && !busy) {
            start_scan(false);
        } else {
            rebuild_filter();
            redraw();
        }
    }

    bool is_busy() const { return busy; }

    bool step(double now, double& due) {
        if (!busy) return false;
        spinner_angle = std::fmod(spinner_angle + 0.22, 2.0 * M_PI);
        due = now + anim::kFrameMs;
        redraw();
        return true;
    }

    bool handle_xevent(Window win, XEvent& ev) {
        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            return search_box.handle_xevent(wm().dpy, win, ev);
        }
        if (ev.type == KeyPress) {
            if (search_box.is_focused() && search_box.handle_xevent(wm().dpy, win, ev)) return true;
            return false;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win) {
            if (search_box.handle_xevent(wm().dpy, win, ev)) return true;
            return on_motion(ev.xmotion.x, ev.xmotion.y);
        }
        if (ev.type == ButtonRelease && ev.xbutton.window == win) {
            return search_box.handle_xevent(wm().dpy, win, ev);
        }
        if (ev.type == ButtonPress && ev.xbutton.window == win) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (fw::copy_text_on_right_click(wm().dpy, win, ev, status_rect_, status_msg,
                    [this]() { status_msg = "copied to clipboard"; redraw(); })) return true;
            if (search_box.rect().contains(x, y)) {
                return search_box.handle_xevent(wm().dpy, win, ev);
            }
            if (ev.xbutton.button == Button1) search_box.set_focused(false);

            if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) && r_list.contains(x, y)) {
                int max_s = std::max(0, (int)filtered.size() * ROW_H + 8 - r_list.h);
                scroll_y = std::clamp(scroll_y + (ev.xbutton.button == Button4 ? -38 : 38), 0, max_s);
                hover_code = hit_test(x, y);
                redraw();
                return true;
            }
            if (ev.xbutton.button == Button1) return on_click(x, y);
        }
        return false;
    }

    bool on_motion(int x, int y) {
        int nh = (x < 0 || y < 0) ? -1 : hit_test(x, y);
        if (nh != hover_code) {
            hover_code = nh;
            redraw();
            return true;
        }
        return false;
    }

    void draw(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);

        // Top filter chips + Scan / Check Updates buttons
        int issues = count_issues();
        int updates = count_updates();
        std::string f_labels[5] = {
            "All",
            issues > 0 ? ("Issues (" + std::to_string(issues) + ")") : "Issues",
            "PCI",
            "USB",
            "Components"
        };
        int f_widths[5] = {38, issues > 0 ? 74 : 52, 36, 38, 76};
        int cx = 14, cy = 54;
        for (int i = 0; i < 5; i++) {
            r_filters[i] = {cx, cy, f_widths[i], 24};
            bool act = (filter_idx == i);
            bool hov = (hover_code == 10 + i);
            ui::Color bg = act ? theme::accent
                               : (hov ? theme::btn_neutral : ui::Color::hex(0x191B22));
            c.fill_rounded_rect(r_filters[i].x, r_filters[i].y, r_filters[i].w, r_filters[i].h, 5, bg);
            ui::Color tc = act ? ui::Color::hex(0x0D1117)
                               : ((i == 1 && issues > 0) ? ui::Color::hex(0xF5B841)
                                                         : (hov ? theme::text_active : theme::text_inactive));
            c.text_centered(r_filters[i], f_labels[i], 10.5, tc, act || (i == 1 && issues > 0));
            cx += f_widths[i] + 4;
        }

        r_sync_btn = {w - 14 - 72, cy, 72, 24};
        r_scan_btn = {r_sync_btn.x - 52, cy, 48, 24};
        draw_small_btn(cr, r_scan_btn, "Scan", false, hover_code == 20, busy);
        draw_small_btn(cr, r_sync_btn, "Check Upd", false, hover_code == 21, busy);

        // Filter search input
        search_box.set_rect({14, 84, w - 28, 28});
        search_box.draw(cr);

        // Device list container
        int list_top = 118;
        int bottom_h = 68;
        int list_h = std::max(80, h - list_top - bottom_h);
        r_list = {14, list_top, w - 28, list_h};
        c.fill_stroke_rounded_rect(r_list.x, r_list.y, r_list.w, r_list.h, 7,
                                   ui::Color::hex(0x161820), theme::border_inactive, 1.0);

        row_btn_rects.assign(filtered.size(), ui::Rect{});
        row_rects.assign(filtered.size(), ui::Rect{});

        cairo_save(cr);
        cairo_rectangle(cr, r_list.x + 2, r_list.y + 2, r_list.w - 4, r_list.h - 4);
        cairo_clip(cr);

        if (filtered.empty()) {
            const char* empty_txt = busy ? "Scanning hardware devices & drivers..."
                                         : (has_scanned ? "No matching devices found" : "Click Scan to detect devices");
            c.text(r_list.x + 14, r_list.y + 28, empty_txt, 11.5, theme::text_inactive, false);
        }

        for (size_t fi = 0; fi < filtered.size(); fi++) {
            int idx = filtered[fi];
            const auto& d = devices[(size_t)idx];
            int ry = r_list.y + 4 + (int)fi * ROW_H - scroll_y;
            if (ry + ROW_H < r_list.y || ry > r_list.y + r_list.h) continue;

            ui::Rect rr = {r_list.x + 4, ry, r_list.w - 12, ROW_H - 4};
            row_rects[fi] = rr;
            bool row_sel = (selected_idx == idx);
            bool row_hov = (hover_code == 1000 + (int)fi);

            ui::Color row_bg = row_sel ? ui::Color::hex(0x212736)
                                       : (row_hov ? ui::Color::hex(0x20232E) : ui::Color::hex(0x1C1F29));
            c.fill_stroke_rounded_rect(rr.x, rr.y, rr.w, rr.h, 6, row_bg,
                                       row_sel ? theme::accent : ui::Color::hex(0x252836),
                                       row_sel ? 1.1 : 0.7);

            // Category badge
            ui::Rect badge = {rr.x + 7, rr.y + 10, 28, 28};
            draw_cat_badge(cr, badge, d.category, d.state);

            // Status pill (top-right)
            const char* st_lbl = "Built-in";
            ui::Color st_col = theme::text_inactive;
            ui::Color st_bg  = ui::Color::hex(0x232632);
            if (d.state == DriverState::Installed) {
                st_lbl = "Installed";
                st_col = ui::Color::hex(0x62D18A);
                st_bg  = ui::Color::hex(0x1B2E26);
            } else if (d.state == DriverState::UpdateAvailable) {
                st_lbl = "Update";
                st_col = ui::Color::hex(0x7AB0FF);
                st_bg  = ui::Color::hex(0x1D2B42);
            } else if (d.state == DriverState::DriverAvailable) {
                st_lbl = "Available";
                st_col = ui::Color::hex(0xF5B841);
                st_bg  = ui::Color::hex(0x332A19);
            } else if (d.state == DriverState::MissingDriver) {
                st_lbl = "Missing";
                st_col = ui::Color::hex(0xF26B6B);
                st_bg  = ui::Color::hex(0x381D22);
            }

            int pill_w = 64;
            ui::Rect st_r = {rr.x + rr.w - pill_w - 6, rr.y + 6, pill_w, 17};
            c.fill_rounded_rect(st_r.x, st_r.y, st_r.w, st_r.h, 4, st_bg);
            c.text_centered(st_r, st_lbl, 9.5, st_col, true);

            // Action button (bottom-right when installable/updatable)
            bool has_action = can_act_on(d);
            int right_reserve = pill_w + 14;
            if (has_action) {
                ui::Rect ab = {rr.x + rr.w - pill_w - 6, rr.y + 29, pill_w, 20};
                row_btn_rects[fi] = ab;
                const char* act_lbl = (d.state == DriverState::UpdateAvailable) ? "Update" : action_label(d);
                bool primary = (d.state == DriverState::MissingDriver || d.state == DriverState::UpdateAvailable);
                draw_small_btn(cr, ab, act_lbl, primary, hover_code == 2000 + (int)fi, busy);
            }

            // Device title + subtitle lines
            int tx = rr.x + 42;
            int tw = std::max(40, rr.w - 42 - right_reserve);
            cairo_save(cr);
            cairo_rectangle(cr, tx, rr.y + 2, tw, rr.h - 4);
            cairo_clip(cr);

            c.text(tx, rr.y + 18, d.name, 11.5, theme::text_active, true);

            std::string sub1;
            if (d.bus_type == "SYS") {
                if (d.state == DriverState::MissingDriver || d.state == DriverState::DriverAvailable) {
                    sub1 = "Recommended system component missing";
                } else {
                    sub1 = "Component: " + d.pkg;
                    if (!d.version.empty()) sub1 += " (" + d.version + ")";
                }
            } else if (!d.driver.empty()) {
                sub1 = "Driver: " + d.driver;
                if (!d.version.empty()) sub1 += " (" + d.version + ")";
            } else if (!d.modules.empty()) {
                sub1 = "Unbound  \xE2\x80\xA2  Mod: " + d.modules;
            } else {
                sub1 = (d.state == DriverState::BuiltIn) ? "Platform / Built-in" : "No driver installed";
            }
            c.text(tx, rr.y + 34, sub1, 10.0,
                   d.state == DriverState::MissingDriver ? ui::Color::hex(0xEA8F8F) : theme::text_inactive,
                   false);

            std::string sub2 = d.bus_type + " " + d.bus_id;
            if (d.state == DriverState::UpdateAvailable && !d.pkg.empty()) {
                sub2 = "Pkg: " + d.pkg + (!d.candidate.empty() ? (" \xE2\x86\x92 " + d.candidate) : "");
            } else if (d.state == DriverState::DriverAvailable && !d.candidate.empty()) {
                sub2 = "Recommended: " + d.candidate;
            } else if (d.state == DriverState::MissingDriver && !d.candidate.empty()) {
                if (d.candidate.rfind("modprobe:", 0) == 0) sub2 = "Available module: " + d.candidate.substr(9);
                else sub2 = "Suggested pkg: " + d.candidate;
            } else if (!d.pkg.empty()) {
                sub2 += "  \xE2\x80\xA2  " + d.pkg;
            }
            c.text(tx, rr.y + 49, sub2, 9.5,
                   (d.state == DriverState::UpdateAvailable || d.state == DriverState::DriverAvailable)
                       ? theme::accent
                       : ui::Color::hex(0x6D7280),
                   false);

            cairo_restore(cr);
        }

        int total_h = (int)filtered.size() * ROW_H + 8;
        if (total_h > r_list.h) {
            double ratio = (double)r_list.h / total_h;
            double th = std::max(20.0, r_list.h * ratio);
            double ty = r_list.y + (r_list.h - th) * ((double)scroll_y / (total_h - r_list.h));
            c.fill_rounded_rect(r_list.x + r_list.w - 6, ty + 2, 3.5, th - 4, 2, theme::btn_neutral);
        }
        cairo_restore(cr);

        // Bottom summary + Update All bar
        int bar_y = list_top + list_h + 6;
        std::string sum = std::to_string(devices.size()) + " devices";
        if (issues > 0) sum += "  \xE2\x80\xA2  " + std::to_string(issues) + " need attention";
        else if (has_scanned) sum += "  \xE2\x80\xA2  All drivers OK";

        c.text(16, bar_y + 16, sum, 10.5,
               issues > 0 ? ui::Color::hex(0xF5B841) : theme::text_inactive, issues > 0);

        int missing_pkgs = count_missing_pkgs();
        int right_x = w - 14;
        if (updates > 0) {
            r_upd_all = {right_x - 102, bar_y, 102, 24};
            std::string ulbl = "Update All (" + std::to_string(updates) + ")";
            draw_small_btn(cr, r_upd_all, ulbl.c_str(), true, hover_code == 22, busy);
            right_x -= 108;
        } else {
            r_upd_all = {};
        }
        if (missing_pkgs > 0) {
            r_install_all = {right_x - 122, bar_y, 122, 24};
            std::string ilbl = "Install Missing (" + std::to_string(missing_pkgs) + ")";
            draw_small_btn(cr, r_install_all, ilbl.c_str(), true, hover_code == 23, busy);
        } else {
            r_install_all = {};
        }

        // Bottom status bar with optional spinner
        status_rect_ = {14, h - 34, w - 28, 24};
        c.fill_rounded_rect(status_rect_.x, status_rect_.y, status_rect_.w, status_rect_.h, 5, ui::Color::hex(0x13151B));
        cairo_save(cr);
        cairo_rectangle(cr, 18, h - 34, w - 36, 24);
        cairo_clip(cr);
        int st_x = 22;
        if (busy) {
            c.stroke_arc(28, h - 22, 5.5, spinner_angle, spinner_angle + 4.1, 1.8, theme::accent);
            st_x = 40;
        }
        c.text(st_x, h - 18, status_msg, 10.5, busy ? theme::accent : theme::text_inactive, false);
        cairo_restore(cr);
    }

private:
    static constexpr int ROW_H = 60;

    std::vector<DeviceItem> devices;
    std::vector<int> filtered;
    std::vector<ui::Rect> row_rects;
    std::vector<ui::Rect> row_btn_rects;

    fw::InputBox search_box;
    int filter_idx = 0; // 0: All, 1: Issues, 2: PCI, 3: USB, 4: Components
    int hover_code = -1;
    int selected_idx = -1;
    int scroll_y = 0;

    bool has_scanned = false;
    bool busy = false;
    double spinner_angle = 0.0;
    std::string pkg_mgr;
    std::string status_msg = "Scanning devices & drivers...";
    ui::Rect status_rect_{};
    xlight::graphics::GraphicsReport graphics_report;
    bool graphics_probes_started = false;
    bool picom_probe_done = false;
    unsigned long long graphics_probe_generation = 0;
    bool picom_running = false;
    std::string picom_process_args;
    std::string picom_version;

    ui::Rect r_filters[5]{}, r_scan_btn{}, r_sync_btn{}, r_list{}, r_upd_all{}, r_install_all{};

    void redraw() { if (on_redraw) on_redraw(); }
    void wake() { if (on_wake_anim) on_wake_anim(); }

    void refresh_graphics_report() {
        ++graphics_probe_generation;
        graphics_report = xlight::graphics::GraphicsReport{};
        graphics_report.gpus = xlight::graphics::discover_gpus();
        graphics_report.timestamp = xlight::graphics::detail::iso_timestamp_now();
        graphics_probes_started = false;
        picom_probe_done = false;
        picom_running = false;
        picom_process_args.clear();
        picom_version.clear();
    }

    void recompute_compositor_status() {
        if (!picom_probe_done) return;
        const auto cli = xlight::graphics::detail::parse_picom_cli_args(picom_process_args);
        std::string config_path = cli.config_path;
        std::ostringstream config;
        bool config_exists = false;
        if (config_path == "/dev/null") {
            config_exists = false;
        } else if (!config_path.empty()) {
            std::ifstream file(config_path);
            if (file) { config << file.rdbuf(); config_exists = true; }
        } else {
            const char* home = std::getenv("HOME");
            const char* xdg = std::getenv("XDG_CONFIG_HOME");
            const std::string user_path = xdg && *xdg ? std::string(xdg) + "/picom/picom.conf"
                : (home && *home ? std::string(home) + "/.config/picom/picom.conf" : std::string());
            std::ifstream user_file(user_path);
            if (user_file) { config_path = user_path; config << user_file.rdbuf(); config_exists = true; }
            else {
                const std::string sys_path = "/etc/xdg/picom.conf";
                std::ifstream sys_file(sys_path);
                if (sys_file) { config_path = sys_path; config << sys_file.rdbuf(); config_exists = true; }
                else config_path = user_path;
            }
        }
        const bool glx_probe_known = graphics_report.active_glx.state == xlight::graphics::CapabilityState::Validated || graphics_report.active_glx.state == xlight::graphics::CapabilityState::Failed;
        const bool glx_ok = graphics_report.active_glx.state == xlight::graphics::CapabilityState::Validated && !graphics_report.active_glx.is_software;
        graphics_report.compositor = xlight::graphics::evaluate_picom_config(config.str(), config_path, picom_running, glx_ok, picom_version, picom_process_args, glx_probe_known);
        graphics_report.compositor.config_exists = config_exists;
    }

    void start_graphics_probes() {
        if (graphics_probes_started) return;
        graphics_probes_started = true;
        const auto generation = graphics_probe_generation;
        wm().async.run("if command -v glxinfo >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s glxinfo -B 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?", [this, generation](const std::string& out) {
            if (generation != graphics_probe_generation) return;
            graphics_report.active_glx = xlight::graphics::parse_glxinfo_output(xlight::graphics::make_shell_probe_result(out));
            recompute_compositor_status(); update_selected_graphics_status(); redraw();
        });
        wm().async.run("if command -v vulkaninfo >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s vulkaninfo --summary 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?", [this, generation](const std::string& out) {
            if (generation != graphics_probe_generation) return;
            graphics_report.vulkan = xlight::graphics::parse_vulkaninfo_output(xlight::graphics::make_shell_probe_result(out));
            update_selected_graphics_status(); redraw();
        });
        wm().async.run("if command -v vainfo >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s vainfo 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?", [this, generation](const std::string& out) {
            if (generation != graphics_probe_generation) return;
            graphics_report.media_vaapi = xlight::graphics::parse_vainfo_output(xlight::graphics::make_shell_probe_result(out));
            update_selected_graphics_status(); redraw();
        });
        wm().async.run("if command -v switcherooctl >/dev/null 2>&1; then if command -v timeout >/dev/null 2>&1; then timeout 3s switcherooctl list 2>&1; else (exit 125); fi; else (exit 127); fi; printf '\\n__XL_EXIT__:%d\\n' $?", [this, generation](const std::string& out) {
            if (generation != graphics_probe_generation) return;
            graphics_report.switcheroo = xlight::graphics::parse_switcherooctl_probe_result(xlight::graphics::make_shell_probe_result(out), graphics_report.gpus);
            update_selected_graphics_status(); redraw();
        });
        static const char* kPicomProbe = R"SH(
uid=$(id -u)
pid=""
fallback_pid=""
if command -v pgrep >/dev/null 2>&1; then
    for p in $(pgrep -u "$uid" -x picom 2>/dev/null); do
        if [ -n "${DISPLAY:-}" ] && [ -r "/proc/$p/environ" ]; then
            if tr '\0' '\n' < "/proc/$p/environ" 2>/dev/null | grep -Fxq "DISPLAY=$DISPLAY"; then pid="$p"; break; fi
        elif [ -z "$fallback_pid" ]; then fallback_pid="$p"; fi
    done
fi
if [ -z "$pid" ] && [ -z "${DISPLAY:-}" ]; then pid="$fallback_pid"; fi
if [ -n "$pid" ]; then
    printf 'STATE=RUNNING\nPID=%s\n' "$pid"
    if [ -r "/proc/$pid/cmdline" ]; then printf 'ARGS='; tr '\0' '\037' < "/proc/$pid/cmdline" 2>/dev/null; printf '\n'; fi
else printf 'STATE=STOPPED\n'; fi
if command -v picom >/dev/null 2>&1; then
    if command -v timeout >/dev/null 2>&1; then ver=$(timeout 2s picom --version 2>/dev/null | head -n 1 || true); else ver=""; fi
    printf 'VERSION=%s\n' "$ver"
fi
)SH";
        wm().async.run(kPicomProbe, [this, generation](const std::string& out) {
            if (generation != graphics_probe_generation) return;
            picom_probe_done = true; picom_running = false; picom_process_args.clear(); picom_version.clear();
            std::istringstream iss(out); std::string line;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line == "STATE=RUNNING") picom_running = true;
                else if (line.rfind("ARGS=", 0) == 0) picom_process_args = line.substr(5);
                else if (line.rfind("VERSION=", 0) == 0) picom_version = sysutil::trim(line.substr(8));
            }
            recompute_compositor_status(); update_selected_graphics_status(); redraw();
        });
    }
    void append_graphics_device_status(const DeviceItem& item) {
        std::string pci = item.bus_id.substr(0, item.bus_id.find(' '));
        if (pci.size() == 7) pci = "0000:" + pci;
        pci = sysutil::lower_str(pci);
        auto it = std::find_if(graphics_report.gpus.begin(), graphics_report.gpus.end(),
            [&](const xlight::graphics::GpuDevice& gpu) { return gpu.pci_address == pci; });
        if (it == graphics_report.gpus.end()) {
            status_msg += "  •  GPU inventory details unavailable";
            return;
        }
        status_msg += "  •  " + it->bound_driver + " (" + xlight::graphics::to_string(it->driver_family) + ")";
        status_msg += it->has_render_node
            ? (it->render_node_accessible ? "  •  render node accessible" : "  •  render node permission denied")
            : "  •  no render node";
        status_msg += "  •  " + it->offload_reason;
        status_msg += "  •  session GLX: " + std::string(xlight::graphics::to_string(graphics_report.active_glx.state));
        status_msg += "  •  Vulkan: " + std::string(xlight::graphics::to_string(graphics_report.vulkan.state));
        status_msg += "  •  VA-API: " + std::string(xlight::graphics::to_string(graphics_report.media_vaapi.state));
        status_msg += "  •  switcheroo: " + std::string(xlight::graphics::to_string(graphics_report.switcheroo.state));
        const std::string comp_backend = !graphics_report.compositor.effective_backend.empty() ? graphics_report.compositor.effective_backend : (graphics_report.compositor.configured_backend.empty() ? std::string("unknown") : graphics_report.compositor.configured_backend);
        status_msg += "  •  picom: " + std::string(graphics_report.compositor.running ? "running" : "stopped") + " (" + comp_backend + ", " + xlight::graphics::to_string(graphics_report.compositor.backend_state) + ")";
    }

    void update_selected_graphics_status() {
        if (selected_idx < 0 || selected_idx >= static_cast<int>(devices.size())) return;
        const auto& item = devices[static_cast<size_t>(selected_idx)];
        if (item.category != "GPU") return;
        status_msg = item.name + " [" + item.bus_id + "]";
        if (!item.pkg.empty()) status_msg += "  •  " + item.pkg;
        append_graphics_device_status(item);
    }

    int count_issues() const {
        int n = 0;
        for (const auto& d : devices) {
            if (d.state == DriverState::MissingDriver ||
                d.state == DriverState::UpdateAvailable ||
                d.state == DriverState::DriverAvailable) n++;
        }
        return n;
    }

    int count_updates() const {
        int n = 0;
        for (const auto& d : devices) {
            if (d.state == DriverState::UpdateAvailable && !d.pkg.empty()) n++;
        }
        return n;
    }

    int count_missing_pkgs() const {
        int n = 0;
        for (const auto& d : devices) {
            if ((d.state == DriverState::MissingDriver || d.state == DriverState::DriverAvailable) &&
                !d.candidate.empty() && d.candidate.rfind("modprobe:", 0) != 0) {
                n++;
            }
        }
        return n;
    }

    static bool can_act_on(const DeviceItem& d) {
        if (d.state == DriverState::UpdateAvailable) return !d.pkg.empty();
        if (d.state == DriverState::DriverAvailable) return !d.candidate.empty();
        if (d.state == DriverState::MissingDriver) return !d.candidate.empty();
        return false;
    }

    static const char* action_label(const DeviceItem& d) {
        if (d.state == DriverState::UpdateAvailable) return "Update";
        if (d.state == DriverState::MissingDriver && d.candidate.rfind("modprobe:", 0) == 0) return "Load";
        return "Install";
    }

    void rebuild_filter() {
        filtered.clear();
        std::string q = sysutil::lower_str(sysutil::trim(search_box.text()));
        for (int i = 0; i < (int)devices.size(); i++) {
            const auto& d = devices[(size_t)i];
            if (filter_idx == 1) {
                if (d.state == DriverState::Installed || d.state == DriverState::BuiltIn) continue;
            } else if (filter_idx == 2 && d.bus_type != "PCI") {
                continue;
            } else if (filter_idx == 3 && d.bus_type != "USB") {
                continue;
            } else if (filter_idx == 4 && d.bus_type != "SYS") {
                continue;
            }
            if (!q.empty()) {
                if (sysutil::lower_str(d.name).find(q) == std::string::npos &&
                    sysutil::lower_str(d.driver).find(q) == std::string::npos &&
                    sysutil::lower_str(d.category).find(q) == std::string::npos &&
                    sysutil::lower_str(d.pkg).find(q) == std::string::npos &&
                    sysutil::lower_str(d.candidate).find(q) == std::string::npos &&
                    sysutil::lower_str(d.bus_id).find(q) == std::string::npos)
                    continue;
            }
            filtered.push_back(i);
        }
        int max_s = std::max(0, (int)filtered.size() * ROW_H + 8 - r_list.h);
        scroll_y = std::clamp(scroll_y, 0, max_s);
    }

    int hit_test(int x, int y) const {
        for (int i = 0; i < 5; i++) if (r_filters[i].contains(x, y)) return 10 + i;
        if (r_scan_btn.contains(x, y)) return 20;
        if (r_sync_btn.contains(x, y)) return 21;
        if (r_upd_all.w > 0 && r_upd_all.contains(x, y)) return 22;
        if (r_install_all.w > 0 && r_install_all.contains(x, y)) return 23;
        if (r_list.contains(x, y)) {
            for (size_t fi = 0; fi < row_rects.size(); fi++) {
                if (row_btn_rects[fi].w > 0 && row_btn_rects[fi].contains(x, y)) return 2000 + (int)fi;
                if (row_rects[fi].contains(x, y)) return 1000 + (int)fi;
            }
        }
        return -1;
    }

    bool on_click(int x, int y) {
        int h = hit_test(x, y);
        if (h >= 10 && h <= 14) {
            filter_idx = h - 10;
            scroll_y = 0;
            rebuild_filter();
            redraw();
            return true;
        }
        if (h == 20 && !busy) { start_scan(false); return true; }
        if (h == 21 && !busy) { start_scan(true); return true; }
        if (h == 22 && !busy) { update_all(); return true; }
        if (h == 23 && !busy) { install_missing(); return true; }
        if (h >= 2000 && h < 3000 && !busy) {
            int fi = h - 2000;
            if (fi >= 0 && fi < (int)filtered.size()) {
                act_on_device(devices[(size_t)filtered[(size_t)fi]]);
            }
            return true;
        }
        if (h >= 1000 && h < 2000) {
            int fi = h - 1000;
            if (fi >= 0 && fi < (int)filtered.size()) {
                selected_idx = filtered[(size_t)fi];
                const auto& d = devices[(size_t)selected_idx];
                if (!busy) {
                    status_msg = d.name + " [" + d.bus_id + "]";
                    if (!d.pkg.empty()) status_msg += "  \xE2\x80\xA2  " + d.pkg;
                    if (d.category == "GPU") append_graphics_device_status(d);
                }
                redraw();
            }
            return true;
        }
        return false;
    }

    void draw_small_btn(cairo_t* cr, const ui::Rect& r, const char* lbl, bool primary, bool hov, bool disabled) const {
        fw::Cairo c(cr);
        ui::Color bg = disabled ? ui::Color::hex(0x1C1E26)
                                : (primary ? (hov ? ui::Color::hex(0x4C8DF6) : theme::accent)
                                           : (hov ? theme::btn_neutral : ui::Color::hex(0x252834)));
        c.fill_rounded_rect(r.x, r.y, r.w, r.h, 5, bg);
        ui::Color tc = disabled ? theme::text_inactive
                                : (primary ? ui::Color::hex(0x0D1117) : theme::text_active);
        c.text_centered(r, lbl, 10.0, tc, primary);
    }

    void draw_cat_badge(cairo_t* cr, const ui::Rect& r, const std::string& cat, DriverState st) const {
        fw::Cairo c(cr);
        ui::Color col = theme::accent;
        const char* tag = "DEV";
        if (cat == "GPU")            { col = ui::Color::hex(0x8C7AE6); tag = "GPU"; }
        else if (cat == "Network")   { col = ui::Color::hex(0x4EA8DE); tag = "NET"; }
        else if (cat == "Audio")     { col = ui::Color::hex(0x52B788); tag = "AUD"; }
        else if (cat == "Storage")   { col = ui::Color::hex(0xE09F3E); tag = "DSK"; }
        else if (cat == "Bluetooth") { col = ui::Color::hex(0x5B8DEF); tag = "BT"; }
        else if (cat == "Input")     { col = ui::Color::hex(0xA3B18A); tag = "INP"; }
        else if (cat == "USB")       { col = ui::Color::hex(0x64DFDF); tag = "USB"; }
        else                         { col = theme::text_inactive;     tag = "SYS"; }

        if (st == DriverState::MissingDriver) col = ui::Color::hex(0xE5484D);
        c.fill_stroke_rounded_rect(r.x, r.y, r.w, r.h, 5, ui::Color::hex(0x13151C), col, 1.0, 1.0, 0.55);
        c.text_centered(r, tag, 8.5, col, true);
    }

    static std::string write_scan_script() {
        std::string path = "/tmp/xlight-drv-scan-" + std::to_string(getuid()) + ".sh";
        std::ofstream f(path);
        if (!f) return "";
        f << R"SH(#!/bin/sh
export LANG=C LC_ALL=C
PM=""
if command -v apt-get >/dev/null 2>&1 && command -v dpkg-query >/dev/null 2>&1; then PM="apt"
elif command -v pacman >/dev/null 2>&1; then PM="pacman"
elif command -v dnf >/dev/null 2>&1; then PM="dnf"
elif command -v zypper >/dev/null 2>&1; then PM="zypper"
fi
echo "__PM:$PM"

TMP_UPG="/tmp/xlight-upg-$$"
TMP_DRV="/tmp/xlight-drv-$$"
TMP_CACHE="/tmp/xlight-pkgc-$$"
: > "$TMP_UPG"
: > "$TMP_DRV"
: > "$TMP_CACHE"
trap 'rm -f "$TMP_UPG" "$TMP_DRV" "$TMP_CACHE"' EXIT

if [ "$PM" = "apt" ]; then
    apt list --upgradable 2>/dev/null | awk 'NR>1 && /\[upgradable/ { p=$1; sub(/\/.*/, "", p); print p "\t" $2 }' > "$TMP_UPG"
    if command -v ubuntu-drivers >/dev/null 2>&1; then
        ubuntu-drivers devices 2>/dev/null | awk '
            /^== / { mod=""; rec=""; alt="" }
            /^[[:space:]]*modalias[[:space:]]*:/ { mod=$3 }
            /^[[:space:]]*driver[[:space:]]*:/ {
                pkg=$3
                if ($0 ~ /recommended/ && $0 !~ /builtin/) rec=pkg
                else if ($0 ~ /non-free/ && $0 !~ /builtin/ && alt=="") alt=pkg
            }
            /^$/ { if (mod != "" && (rec != "" || alt != "")) print mod "\t" (rec != "" ? rec : alt); mod=""; rec=""; alt="" }
            END { if (mod != "" && (rec != "" || alt != "")) print mod "\t" (rec != "" ? rec : alt) }
        ' > "$TMP_DRV"
    fi
elif [ "$PM" = "pacman" ]; then
    (checkupdates 2>/dev/null || pacman -Qu 2>/dev/null) | awk '{ print $1 "\t" $NF }' > "$TMP_UPG"
elif [ "$PM" = "dnf" ]; then
    dnf -q check-update 2>/dev/null | awk 'NF>=3 && $1 !~ /^(Obsoleting|Last|Security)/ { p=$1; sub(/\.[^.]+$/, "", p); print p "\t" $2 }' > "$TMP_UPG"
elif [ "$PM" = "zypper" ]; then
    zypper -q list-updates 2>/dev/null | awk -F'|' 'NF>=5 && $1 ~ /v/ { gsub(/ /, "", $3); gsub(/ /, "", $5); print $3 "\t" $5 }' > "$TMP_UPG"
fi

is_pkg_installed() {
    case "$PM" in
        apt) dpkg-query -W -f='${Status}' "$1" 2>/dev/null | grep -q "install ok installed" ;;
        pacman) pacman -Qq "$1" >/dev/null 2>&1 ;;
        dnf) rpm -q "$1" >/dev/null 2>&1 ;;
        zypper) rpm -q "$1" >/dev/null 2>&1 ;;
        *) return 1 ;;
    esac
}

pkg_exists() {
    case "$PM" in
        apt) apt-cache show "$1" >/dev/null 2>&1 ;;
        pacman) pacman -Si "$1" >/dev/null 2>&1 ;;
        dnf) dnf info -q "$1" >/dev/null 2>&1 ;;
        zypper) zypper -q info "$1" >/dev/null 2>&1 ;;
        *) return 1 ;;
    esac
}

pkg_installed_ver() {
    case "$PM" in
        apt) dpkg-query -W -f='${Version}' "$1" 2>/dev/null ;;
        pacman) pacman -Q "$1" 2>/dev/null | awk '{print $2}' ;;
        dnf|zypper) rpm -q --qf '%{VERSION}-%{RELEASE}' "$1" 2>/dev/null ;;
    esac
}

emit_component() {
    bid="$1"; cat="$2"; name="$3"; pkg="$4"
    [ -z "$pkg" ] && return
    [ -z "$PM" ] && return
    ver=""; st="MISSING"; cand=""
    if is_pkg_installed "$pkg"; then
        ver=$(pkg_installed_ver "$pkg")
        st="INSTALLED"
        uv=$(pkg_upgrade_ver "$pkg")
        if [ -n "$uv" ]; then
            st="UPDATE"
            cand="$uv"
        fi
    else
        if pkg_exists "$pkg"; then
            st="MISSING"
            cand="$pkg"
        else
            return
        fi
    fi
    printf 'SYS\t%s\t%s\t%s\t\t%s\t\t%s\t%s\t%s\n' \
        "$bid" "$cat" "$name" "$ver" "$pkg" "$st" "$cand"
}

pkg_upgrade_ver() {
    awk -v p="$1" -F'\t' '$1 == p { print $2; exit }' "$TMP_UPG"
}

driver_info() {
    d="$1"
    [ -z "$d" ] && return
    cached=$(awk -v k="$d" -F'\t' '$1 == k { print $2 "\t" $3; exit }' "$TMP_CACHE")
    if [ -n "$cached" ]; then
        printf '%s\n' "$cached"
        return
    fi
    ver=$(modinfo -F version "$d" 2>/dev/null | head -n1)
    [ -z "$ver" ] && ver=$(uname -r | cut -d- -f1)
    modf=$(modinfo -F filename "$d" 2>/dev/null | head -n1)
    pkg=""
    if [ -n "$modf" ]; then
        case "$PM" in
            apt)
                pkg=$(dpkg-query -S "$modf" 2>/dev/null | head -n1 | cut -d: -f1)
                if [ -z "$pkg" ]; then
                    case "$modf" in
                        /lib/*) pkg=$(dpkg-query -S "/usr$modf" 2>/dev/null | head -n1 | cut -d: -f1) ;;
                        /usr/lib/*) pkg=$(dpkg-query -S "${modf#/usr}" 2>/dev/null | head -n1 | cut -d: -f1) ;;
                    esac
                fi
                ;;
            pacman) pkg=$(pacman -Qoq "$modf" 2>/dev/null | head -n1) ;;
            dnf|zypper) pkg=$(rpm -qf --qf '%{NAME}' "$modf" 2>/dev/null) ;;
        esac
    fi
    printf '%s\t%s\t%s\n' "$d" "$ver" "$pkg" >> "$TMP_CACHE"
    printf '%s\t%s\n' "$ver" "$pkg"
}

classify_pci() {
    case "$1" in
        *VGA*|*3D*|*Display*) echo "GPU" ;;
        *Network*|*Ethernet*|*Wireless*|*Wi-Fi*) echo "Network" ;;
        *Audio*|*Multimedia*|*Sound*) echo "Audio" ;;
        *SATA*|*NVMe*|*RAID*|*IDE*|*SCSI*|*storage*|*Non-Volatile*) echo "Storage" ;;
        *USB*) echo "USB" ;;
        *Bluetooth*) echo "Bluetooth" ;;
        *Input*|*Keyboard*|*Mouse*) echo "Input" ;;
        *) echo "System" ;;
    esac
}

extra_gpu_upg() {
    for p in nvidia-driver-* libgl1-mesa-dri mesa-vulkan-drivers mesa linux-firmware xserver-xorg-video-amdgpu xserver-xorg-video-intel; do
        v=$(awk -v pat="$p" -F'\t' '$1 == pat || (pat ~ /\*$/ && index($1, substr(pat, 1, length(pat)-1)) == 1) { print $1 "\t" $2; exit }' "$TMP_UPG")
        if [ -n "$v" ]; then echo "$v"; return; fi
    done
}

extra_net_upg() {
    for p in linux-firmware firmware-iwlwifi firmware-realtek firmware-atheros firmware-misc-nonfree bluez; do
        v=$(awk -v pat="$p" -F'\t' '$1 == pat { print $1 "\t" $2; exit }' "$TMP_UPG")
        if [ -n "$v" ]; then echo "$v"; return; fi
    done
}

emit_device() {
    bus="$1"; bid="$2"; cat="$3"; name="$4"; drv="$5"; mods="$6"; modalias="$7"
    ver=""; pkg=""; st="BUILTIN"; cand=""
    if [ -n "$drv" ]; then
        info=$(driver_info "$drv")
        ver=$(printf '%s' "$info" | cut -f1)
        pkg=$(printf '%s' "$info" | cut -f2)
        st="INSTALLED"
        if [ -n "$modalias" ] && [ -s "$TMP_DRV" ]; then
            rec=$(awk -v m="$modalias" -F'\t' '$1 == m { print $2; exit }' "$TMP_DRV")
            if [ -n "$rec" ] && ! is_pkg_installed "$rec"; then
                st="AVAILABLE"; cand="$rec"
            fi
        fi
        if [ "$st" = "INSTALLED" ] && [ -n "$pkg" ]; then
            uv=$(pkg_upgrade_ver "$pkg")
            if [ -n "$uv" ]; then st="UPDATE"; cand="$uv"; fi
        fi
        if [ "$st" = "INSTALLED" ] && [ "$cat" = "GPU" ]; then
            eu=$(extra_gpu_upg)
            if [ -n "$eu" ]; then
                pkg=$(printf '%s' "$eu" | cut -f1)
                cand=$(printf '%s' "$eu" | cut -f2)
                st="UPDATE"
            fi
        elif [ "$st" = "INSTALLED" ] && { [ "$cat" = "Network" ] || [ "$cat" = "Bluetooth" ]; }; then
            eu=$(extra_net_upg)
            if [ -n "$eu" ]; then
                pkg=$(printf '%s' "$eu" | cut -f1)
                cand=$(printf '%s' "$eu" | cut -f2)
                st="UPDATE"
            fi
        fi
    else
        rec=""
        if [ -n "$modalias" ] && [ -s "$TMP_DRV" ]; then
            rec=$(awk -v m="$modalias" -F'\t' '$1 == m { print $2; exit }' "$TMP_DRV")
        fi
        if [ -n "$rec" ] && ! is_pkg_installed "$rec"; then
            st="AVAILABLE"; cand="$rec"
        else
            case "$cat" in
                GPU|Network|Audio|Storage|USB|Bluetooth|Input)
                    st="MISSING"
                    first_mod=$(printf '%s' "$mods" | cut -d, -f1 | tr -d ' ')
                    if [ -n "$first_mod" ] && modinfo "$first_mod" >/dev/null 2>&1; then
                        cand="modprobe:$first_mod"
                    elif [ "$PM" = "apt" ] && ! is_pkg_installed "linux-firmware"; then
                        cand="linux-firmware"
                    fi
                    ;;
                *) st="BUILTIN" ;;
            esac
        fi
    fi
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
        "$bus" "$bid" "$cat" "$name" "$drv" "$ver" "$mods" "$pkg" "$st" "$cand"
}

if command -v lspci >/dev/null 2>&1; then
    lspci -vmm -nn -k 2>/dev/null | awk '
        BEGIN { RS=""; FS="\n" }
        {
            slot=""; cls=""; vend=""; dev=""; drv=""; mods=""
            for (i=1; i<=NF; i++) {
                if ($i ~ /^Slot:/)   { sub(/^Slot:[[:space:]]*/, "", $i); slot=$i }
                if ($i ~ /^Class:/)  { sub(/^Class:[[:space:]]*/, "", $i); cls=$i }
                if ($i ~ /^Vendor:/) { sub(/^Vendor:[[:space:]]*/, "", $i); vend=$i }
                if ($i ~ /^Device:/) { sub(/^Device:[[:space:]]*/, "", $i); dev=$i }
                if ($i ~ /^Driver:/) { sub(/^Driver:[[:space:]]*/, "", $i); drv=$i }
                if ($i ~ /^Module:/) { sub(/^Module:[[:space:]]*/, "", $i); mods=(mods=="" ? $i : mods "," $i) }
            }
            gsub(/\t/, " ", vend); gsub(/\t/, " ", dev); gsub(/\t/, " ", cls)
            if (slot != "") print slot "\t" cls "\t" vend "\t" dev "\t" drv "\t" mods
        }
    ' | while IFS='	' read -r slot cls vend dev drv mods; do
        vid=""; did=""
        if [ -f "/sys/bus/pci/devices/0000:$slot/vendor" ]; then
            vid=$(sed 's/^0x//' "/sys/bus/pci/devices/0000:$slot/vendor" 2>/dev/null)
            did=$(sed 's/^0x//' "/sys/bus/pci/devices/0000:$slot/device" 2>/dev/null)
        fi
        modalias=$(cat "/sys/bus/pci/devices/0000:$slot/modalias" 2>/dev/null)
        clean_v=$(printf '%s' "$vend" | sed -E 's/[[:space:]]*\[[0-9a-fA-F]{4}\]$//')
        clean_d=$(printf '%s' "$dev" | sed -E 's/[[:space:]]*\[[0-9a-fA-F]{4}\]$//')
        dname="$clean_v $clean_d"
        [ -z "$clean_v" ] && dname="$clean_d"
        bid="$slot"
        [ -n "$vid" ] && [ -n "$did" ] && bid="$slot [$vid:$did]"
        cat=$(classify_pci "$cls")
        emit_device "PCI" "$bid" "$cat" "$dname" "$drv" "$mods" "$modalias"
    done
fi

for udir in /sys/bus/usb/devices/[0-9]*; do
    [ -d "$udir" ] || continue
    uname_b=$(basename "$udir")
    case "$uname_b" in *:*) continue ;; esac
    [ -f "$udir/idVendor" ] || continue
    uvid=$(cat "$udir/idVendor" 2>/dev/null)
    udid=$(cat "$udir/idProduct" 2>/dev/null)
    bcls=$(cat "$udir/bDeviceClass" 2>/dev/null)
    uman=$(cat "$udir/manufacturer" 2>/dev/null | tr '\t\n\r' '   ')
    uprod=$(cat "$udir/product" 2>/dev/null | tr '\t\n\r' '   ')
    dname="$uman $uprod"
    dname=$(printf '%s' "$dname" | sed -E 's/^[[:space:]]+|[[:space:]]+$//g')
    [ -z "$dname" ] && dname="USB Device $uvid:$udid"

    udrv=""; ucat="USB"; has_if=0; umod=""
    for ifdir in "$udir/${uname_b}:"*; do
        [ -d "$ifdir" ] || continue
        has_if=1
        icls=$(cat "$ifdir/bInterfaceClass" 2>/dev/null)
        isub=$(cat "$ifdir/bInterfaceSubClass" 2>/dev/null)
        iprt=$(cat "$ifdir/bInterfaceProtocol" 2>/dev/null)
        if [ -L "$ifdir/driver" ]; then
            bd=$(basename "$(readlink "$ifdir/driver" 2>/dev/null)")
            case ",$udrv," in *",$bd,"*) ;; *) udrv="${udrv:+$udrv,}$bd" ;; esac
        fi
        if [ -z "$umod" ] && [ -f "$ifdir/modalias" ]; then
            umod=$(cat "$ifdir/modalias" 2>/dev/null)
        fi
        case "$icls" in
            03) [ "$ucat" = "USB" ] && ucat="Input" ;;
            01) [ "$ucat" = "USB" ] && ucat="Audio" ;;
            08) [ "$ucat" = "USB" ] && ucat="Storage" ;;
            02|0a) [ "$ucat" = "USB" ] && ucat="Network" ;;
            e0) [ "$isub" = "01" ] && [ "$iprt" = "01" ] && ucat="Bluetooth" ;;
        esac
    done
    [ "$bcls" = "09" ] && ucat="USB"
    first_drv=$(printf '%s' "$udrv" | cut -d, -f1)
    if [ "$has_if" -eq 0 ] && [ "$bcls" = "09" ]; then first_drv="hub"; fi
    emit_device "USB" "$uname_b [$uvid:$udid]" "$ucat" "$dname" "$first_drv" "" "$umod"
done

if [ -n "$PM" ]; then
    cpu_vendor=$(awk -F: '/^vendor_id/{gsub(/^[ \t]+|[ \t]+$/,"",$2); print $2; exit}' /proc/cpuinfo 2>/dev/null)
    case "$cpu_vendor" in
        GenuineIntel)
            case "$PM" in
                apt|dnf) emit_component "CPU Microcode" "System" "Intel CPU Microcode" "intel-microcode" ;;
                pacman)  emit_component "CPU Microcode" "System" "Intel CPU Microcode" "intel-ucode" ;;
                zypper)  emit_component "CPU Microcode" "System" "Intel CPU Microcode" "ucode-intel" ;;
            esac
            emit_component "Thermal Control" "System" "Intel Thermal Management Daemon" "thermald"
            ;;
        AuthenticAMD)
            case "$PM" in
                apt)    emit_component "CPU Microcode" "System" "AMD CPU Microcode" "amd64-microcode" ;;
                pacman) emit_component "CPU Microcode" "System" "AMD CPU Microcode" "amd-ucode" ;;
                dnf)    emit_component "CPU Microcode" "System" "AMD CPU Microcode" "amd-ucode-firmware" ;;
                zypper) emit_component "CPU Microcode" "System" "AMD CPU Microcode" "ucode-amd" ;;
            esac
            ;;
    esac

    case "$PM" in
        apt|pacman|dnf) emit_component "Firmware Blobs" "System" "Kernel Hardware Firmware" "linux-firmware" ;;
        zypper)         emit_component "Firmware Blobs" "System" "Kernel Hardware Firmware" "kernel-firmware" ;;
    esac

    has_intel_gpu=0; has_amd_gpu=0; has_nvidia_nouveau=0; gpu_count=0
    for pdir in /sys/bus/pci/devices/*; do
        [ -d "$pdir" ] || continue
        pcls=$(cat "$pdir/class" 2>/dev/null)
        case "$pcls" in
            0x03*)
                gpu_count=$((gpu_count + 1))
                pvid=$(cat "$pdir/vendor" 2>/dev/null)
                if [ "$pvid" = "0x8086" ]; then
                    has_intel_gpu=1
                elif [ "$pvid" = "0x1002" ]; then
                    has_amd_gpu=1
                elif [ "$pvid" = "0x10de" ]; then
                    if [ -L "$pdir/driver" ] && [ "$(basename "$(readlink "$pdir/driver" 2>/dev/null)")" = "nouveau" ]; then
                        has_nvidia_nouveau=1
                    fi
                fi
                ;;
        esac
    done

    if [ "$has_intel_gpu" -eq 1 ]; then
        intel_prefer_i965=0
        case "$PM" in
            apt)
                if is_pkg_installed "i965-va-driver-shaders" || is_pkg_installed "i965-va-driver"; then
                    intel_prefer_i965=1
                elif command -v vainfo >/dev/null 2>&1 && command -v timeout >/dev/null 2>&1; then
                    va_out=$(timeout 2s vainfo 2>&1 || true)
                    if printf '%s' "$va_out" | grep -qiE "iHD.*(failed|unsupported|not support)|vaInitialize failed"; then
                        intel_prefer_i965=1
                    fi
                fi
                if [ "$intel_prefer_i965" -eq 1 ]; then
                    ipkg="i965-va-driver"
                    if is_pkg_installed "i965-va-driver-shaders" || pkg_exists "i965-va-driver-shaders"; then
                        ipkg="i965-va-driver-shaders"
                    fi
                    emit_component "Onboard GPU VA-API" "GPU" "Intel GPU Video Acceleration (VA-API i965)" "$ipkg"
                else
                    ipkg="intel-media-va-driver"
                    if is_pkg_installed "intel-media-va-driver-non-free" || pkg_exists "intel-media-va-driver-non-free"; then
                        ipkg="intel-media-va-driver-non-free"
                    fi
                    emit_component "Onboard GPU VA-API" "GPU" "Intel GPU Video Acceleration (VA-API iHD)" "$ipkg"
                fi
                ;;
            pacman|dnf|zypper)
                if is_pkg_installed "libva-intel-driver"; then
                    intel_prefer_i965=1
                elif command -v vainfo >/dev/null 2>&1 && command -v timeout >/dev/null 2>&1; then
                    va_out=$(timeout 2s vainfo 2>&1 || true)
                    if printf '%s' "$va_out" | grep -qiE "iHD.*(failed|unsupported|not support)|vaInitialize failed"; then
                        intel_prefer_i965=1
                    fi
                fi
                if [ "$intel_prefer_i965" -eq 1 ]; then
                    emit_component "Onboard GPU VA-API" "GPU" "Intel GPU Video Acceleration (VA-API i965)" "libva-intel-driver"
                elif [ "$PM" = "zypper" ]; then
                    emit_component "Onboard GPU VA-API" "GPU" "Intel GPU Video Acceleration (VA-API iHD)" "libva-intel-media-driver"
                else
                    emit_component "Onboard GPU VA-API" "GPU" "Intel GPU Video Acceleration (VA-API iHD)" "intel-media-driver"
                fi
                ;;
        esac
    fi

    if [ "$has_amd_gpu" -eq 1 ] || [ "$has_nvidia_nouveau" -eq 1 ]; then
        case "$PM" in
            apt|dnf)
                emit_component "GPU VA-API" "GPU" "Mesa Video Acceleration (VA-API)" "mesa-va-drivers"
                emit_component "GPU VDPAU" "GPU" "Mesa Video Acceleration (VDPAU)" "mesa-vdpau-drivers"
                ;;
            pacman)
                emit_component "GPU VA-API" "GPU" "Mesa Video Acceleration (VA-API)" "libva-mesa-driver"
                emit_component "GPU VDPAU" "GPU" "Mesa Video Acceleration (VDPAU)" "mesa-vdpau"
                ;;
            zypper)
                emit_component "GPU VA-API" "GPU" "Mesa Video Acceleration (VA-API)" "Mesa-libva"
                emit_component "GPU VDPAU" "GPU" "Mesa Video Acceleration (VDPAU)" "Mesa-libvdpau"
                ;;
        esac
    fi

    if [ "$gpu_count" -ge 1 ]; then
        case "$PM" in
            apt)
                emit_component "GPU OpenGL" "GPU" "Mesa OpenGL Hardware Rendering (DRI)" "libgl1-mesa-dri"
                emit_component "GPU Diagnostics" "GPU" "VA-API Acceleration Info (vainfo)" "vainfo"
                emit_component "Media Pipeline" "GPU" "GStreamer Hardware Video Acceleration" "gstreamer1.0-vaapi"
                ;;
            pacman)
                emit_component "GPU OpenGL" "GPU" "Mesa OpenGL Hardware Rendering (DRI)" "mesa"
                emit_component "GPU Diagnostics" "GPU" "VA-API Acceleration Info (vainfo)" "libva-utils"
                emit_component "Media Pipeline" "GPU" "GStreamer Hardware Video Acceleration" "gstreamer-vaapi"
                ;;
            dnf)
                emit_component "GPU OpenGL" "GPU" "Mesa OpenGL Hardware Rendering (DRI)" "mesa-dri-drivers"
                emit_component "GPU Diagnostics" "GPU" "VA-API Acceleration Info (vainfo)" "libva-utils"
                emit_component "Media Pipeline" "GPU" "GStreamer Hardware Video Acceleration" "gstreamer1-vaapi"
                ;;
            zypper)
                emit_component "GPU OpenGL" "GPU" "Mesa OpenGL Hardware Rendering (DRI)" "Mesa-dri"
                emit_component "GPU Diagnostics" "GPU" "VA-API Acceleration Info (vainfo)" "libva-utils"
                emit_component "Media Pipeline" "GPU" "GStreamer Hardware Video Acceleration" "gstreamer-plugins-vaapi"
                ;;
        esac
    fi

    if [ "$gpu_count" -ge 2 ]; then
        emit_component "Dual-GPU Power" "GPU" "Hybrid GPU Power & Switching Control" "switcheroo-control"
    fi
fi
)SH";
        return path;
    }

    void start_scan(bool refresh_db) {
        if (busy) return;
        std::string script_path = write_scan_script();
        if (script_path.empty()) {
            status_msg = "Failed to create scan helper";
            redraw();
            return;
        }
        busy = true;
        status_msg = refresh_db ? "Refreshing package database & scanning..." : "Scanning devices & drivers...";
        wake();
        redraw();

        auto run_scan_script = [this, script_path]() {
            std::string cmd = "sh " + sysutil::shell_quote(script_path);
            wm().async.run(cmd, [this, script_path](const std::string& out) {
                unlink(script_path.c_str());
                busy = false;
                has_scanned = true;
                parse_scan_output(out);
                rebuild_filter();
                refresh_graphics_report();
                start_graphics_probes();
                int iss = count_issues();
                status_msg = "Scan complete: " + std::to_string(devices.size()) + " devices" +
                             (iss > 0 ? (" (" + std::to_string(iss) + " need attention)") : " (all OK)");
                redraw();
            });
        };

        if (refresh_db) {
            if (!on_run_privileged) {
                unlink(script_path.c_str());
                busy = false;
                status_msg = "Privileged runner unavailable";
                redraw();
                return;
            }
            std::string sync_inner =
                "if command -v apt-get >/dev/null 2>&1; then apt-get update -qq; "
                "elif command -v pacman >/dev/null 2>&1; then pacman -Sy --noconfirm; "
                "elif command -v dnf >/dev/null 2>&1; then dnf makecache -q; "
                "elif command -v zypper >/dev/null 2>&1; then zypper -q refresh; fi";
            on_run_privileged("Refreshing package database...", sync_inner,
                [this, script_path, run_scan_script](int code, const std::string&) {
                    if (code == 125) {
                        unlink(script_path.c_str());
                        busy = false;
                        status_msg = "Authentication cancelled";
                        redraw();
                        return;
                    }
                    status_msg = "Scanning devices & drivers...";
                    redraw();
                    run_scan_script();
                });
        } else {
            run_scan_script();
        }
    }

    void parse_scan_output(const std::string& out) {
        devices.clear();
        selected_idx = -1;
        std::istringstream ss(out);
        std::string line;
        while (std::getline(ss, line)) {
            if (line.rfind("__PM:", 0) == 0) {
                pkg_mgr = sysutil::trim(line.substr(5));
                continue;
            }
            std::vector<std::string> cols;
            size_t start = 0;
            while (true) {
                size_t tab = line.find('\t', start);
                if (tab == std::string::npos) {
                    cols.push_back(line.substr(start));
                    break;
                }
                cols.push_back(line.substr(start, tab - start));
                start = tab + 1;
            }
            if (cols.size() < 10) continue;
            if (cols[0] != "PCI" && cols[0] != "USB" && cols[0] != "SYS") continue;

            DeviceItem item;
            item.bus_type  = cols[0];
            item.bus_id    = cols[1];
            item.category  = cols[2];
            item.name      = sysutil::trim(cols[3]);
            item.driver    = sysutil::trim(cols[4]);
            item.version   = sysutil::trim(cols[5]);
            item.modules   = sysutil::trim(cols[6]);
            item.pkg       = sysutil::trim(cols[7]);
            item.candidate = sysutil::trim(cols[9]);

            const std::string& st = cols[8];
            if (st == "INSTALLED") item.state = DriverState::Installed;
            else if (st == "UPDATE") item.state = DriverState::UpdateAvailable;
            else if (st == "AVAILABLE") item.state = DriverState::DriverAvailable;
            else if (st == "MISSING") item.state = DriverState::MissingDriver;
            else item.state = DriverState::BuiltIn;

            devices.push_back(std::move(item));
        }

        auto rank = [](DriverState s) {
            if (s == DriverState::MissingDriver) return 0;
            if (s == DriverState::UpdateAvailable) return 1;
            if (s == DriverState::DriverAvailable) return 2;
            if (s == DriverState::Installed) return 3;
            return 4;
        };
        std::stable_sort(devices.begin(), devices.end(), [&](const DeviceItem& a, const DeviceItem& b) {
            return rank(a.state) < rank(b.state);
        });
    }

    std::string build_pkg_install_cmd(const std::vector<std::string>& pkgs, bool upgrade_only) const {
        std::string qpkgs;
        for (const auto& p : pkgs) qpkgs += " " + sysutil::shell_quote(p);
        if (pkg_mgr == "apt") {
            return std::string("DEBIAN_FRONTEND=noninteractive apt-get install -y") +
                   (upgrade_only ? " --only-upgrade" : "") + qpkgs;
        }
        if (pkg_mgr == "pacman") return "pacman -S --noconfirm" + qpkgs;
        if (pkg_mgr == "dnf") return std::string(upgrade_only ? "dnf upgrade -y" : "dnf install -y") + qpkgs;
        if (pkg_mgr == "zypper") return std::string(upgrade_only ? "zypper --non-interactive update" : "zypper --non-interactive install") + qpkgs;
        return "";
    }

    void act_on_device(const DeviceItem& d) {
        if (busy || !can_act_on(d)) return;

        std::string inner;
        std::string label;
        if (d.state == DriverState::MissingDriver && d.candidate.rfind("modprobe:", 0) == 0) {
            std::string mod = d.candidate.substr(9);
            inner = "modprobe " + sysutil::shell_quote(mod);
            label = "Loading module " + mod + "...";
        } else if (d.state == DriverState::UpdateAvailable) {
            inner = build_pkg_install_cmd({d.pkg}, true);
            label = "Updating " + d.pkg + "...";
        } else {
            inner = build_pkg_install_cmd({d.candidate}, false);
            label = "Installing " + d.candidate + "...";
        }

        if (inner.empty()) {
            status_msg = "No supported package manager detected";
            redraw();
            return;
        }
        run_priv_action(inner, label);
    }

    void update_all() {
        if (busy) return;
        std::set<std::string> uniq;
        std::vector<std::string> pkgs;
        for (const auto& d : devices) {
            if (d.state == DriverState::UpdateAvailable && !d.pkg.empty() && uniq.insert(d.pkg).second) {
                pkgs.push_back(d.pkg);
            }
        }
        if (pkgs.empty()) return;
        std::string inner = build_pkg_install_cmd(pkgs, true);
        if (inner.empty()) {
            status_msg = "No supported package manager detected";
            redraw();
            return;
        }
        run_priv_action(inner, "Updating " + std::to_string(pkgs.size()) + " driver package(s)...");
    }

    void install_missing() {
        if (busy) return;
        std::set<std::string> uniq;
        std::vector<std::string> pkgs;
        for (const auto& d : devices) {
            if ((d.state == DriverState::MissingDriver || d.state == DriverState::DriverAvailable) &&
                !d.candidate.empty() && d.candidate.rfind("modprobe:", 0) != 0 &&
                uniq.insert(d.candidate).second) {
                pkgs.push_back(d.candidate);
            }
        }
        if (pkgs.empty()) return;
        std::string inner = build_pkg_install_cmd(pkgs, false);
        if (inner.empty()) {
            status_msg = "No supported package manager detected";
            redraw();
            return;
        }
        run_priv_action(inner, "Installing " + std::to_string(pkgs.size()) + " missing component(s)...");
    }

    void run_priv_action(const std::string& inner, const std::string& busy_txt) {
        if (!on_run_privileged) {
            status_msg = "Privileged runner unavailable";
            redraw();
            return;
        }
        busy = true;
        status_msg = busy_txt;
        wake();
        redraw();
        on_run_privileged(busy_txt, inner, [this](int code, const std::string& out) {
            busy = false;
            if (code == 0) {
                status_msg = "Success! Re-scanning devices...";
                redraw();
                start_scan(false);
            } else if (code == 125) {
                status_msg = "Authentication cancelled";
                redraw();
            } else {
                std::string err = sysutil::trim(out);
                auto nl = err.find_last_of('\n');
                if (nl != std::string::npos) err = sysutil::trim(err.substr(nl + 1));
                status_msg = err.empty() ? "Action failed (check permissions)" : err;
                redraw();
            }
        });
    }
};