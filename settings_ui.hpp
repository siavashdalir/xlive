// settings_ui.hpp - Modular Settings view embedded inside the Start Menu window.
// Supports Appearance, Taskbar, Time/Region/Language, Shortcuts, Devices,
// Network/VPN, Remote Desktop, and WM Reload.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <memory>
#include <sys/stat.h>
#include <utility>
#include <set>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "framework.hpp"
#include "file_explorer.hpp"
#include "settings_drivers.hpp"
#include "settings_graphics.hpp"
#include "settings_connectivity.hpp"
#include "settings_shortcuts.hpp"
#include "settings_appearance.hpp"
#include "sys_utils.hpp"
#include "privilege.hpp"
#include "wm_types.hpp"

enum class TaskbarSide { Bottom, Top };

class SettingsView {
public:
    enum class Page { Main, Appearance, Taskbar, TimeRegion, Shortcuts, Devices, Network, RemoteDesktop, Graphics };
    enum class TrTab { Sync = 0, Manual = 1, Region = 2, Language = 3 };
    Page page = Page::Main;

    TaskbarSide current_side = TaskbarSide::Bottom;
    int full_height = 44;
    int mini_height = 18;
    std::function<void()> on_back_to_apps;
    std::function<void(TaskbarSide)> on_side_changed;
    std::function<void(int, int)> on_heights_changed;
    std::function<void()> on_time_changed;
    std::function<void()> on_redraw;
    std::function<void()> on_wake_anim;

    SettingsView() {
        appearance_accent_input.set_placeholder("#RRGGBB");
        appearance_accent_input.on_redraw = [this]() { redraw(); };
        appearance_accent_input.on_submit = [this](const std::string&) { apply_custom_accent(); };
        wallpaper_input.set_placeholder("/path/to/wallpaper.png");
        wallpaper_input.on_redraw=[this](){redraw();};
        wallpaper_input.on_submit=[this](const std::string&){apply_wallpaper();};
        ntp_input.set_placeholder("pool.ntp.org");
        ntp_input.on_redraw = [this]() { redraw(); };
        ntp_input.on_submit = [this](const std::string&) { apply_ntp_server(); };
        region_search.set_placeholder("Search timezone or region...");
        region_search.on_redraw = [this]() { redraw(); };
        region_search.on_change = [this](const std::string&) {
            reg_scroll = 0;
            rebuild_region_filter();
            redraw();
        };
        shortcuts_panel.on_redraw = [this]() { redraw(); };
        devices_panel.on_redraw = [this]() { redraw(); };
        devices_panel.on_wake_anim = [this]() { wake(); };
        graphics_panel.on_redraw = [this]() { redraw(); };
        connectivity_panel.on_redraw = [this]() { redraw(); };
        auth_modal.on_redraw = [this]() { redraw(); };
        devices_panel.on_run_privileged = [this](const std::string& desc, const std::string& inner,
                                                 std::function<void(int, const std::string&)> cb) {
            auth_modal.run_privileged(desc, inner, std::move(cb));
        };
    }

    void reset() {
        close_wallpaper_picker();
        auth_modal.reset();
        auth_modal.set_host_window(None);
        page = Page::Main;
        content_scroll_ = 0;
        hover_idx = -1;
        ntp_input.set_focused(false);
        region_search.set_focused(false);
        appearance_accent_input.set_focused(false);
        wallpaper_input.set_focused(false);
        shortcuts_panel.reset();
        devices_panel.reset();
        graphics_panel.reset();
        connectivity_panel.reset();
    }

    void open_page(Page next) {
        reset();
        page = next;
        if (next == Page::TimeRegion) {
            // SettingsApp enters every page through open_page(). Initialize the
            // timezone/locale providers here rather than relying on the legacy
            // TimeRegion sidebar click path.
            open_time_region();
            return;
        }
        if (next == Page::Appearance) wallpaper_input.set_text(theme::preferences().wallpaper_path,false);
        if (next == Page::Devices) devices_panel.open();
        if (next == Page::Graphics) graphics_panel.open();
        if (next == Page::Network) connectivity_panel.open(ConnectivityPanel::Mode::Vpn);
        if (next == Page::RemoteDesktop) connectivity_panel.open(ConnectivityPanel::Mode::RemoteDesktop);
        redraw();
    }

    bool has_wallpaper_picker() const {
        return wallpaper_picker_ && wallpaper_picker_->is_open();
    }

    bool has_auth_prompt() const {
        return auth_modal.is_open();
    }

    void close_wallpaper_picker() {
        if (!wallpaper_picker_) return;
        xfiles::ExplorerWindow* picker = wallpaper_picker_;
        wallpaper_picker_ = nullptr;
        xfiles::explorer_mgr().cancel_picker_window(picker);
    }

    bool is_recording_shortcut() const {
        return page == Page::Shortcuts && shortcuts_panel.is_recording();
    }

    bool can_handle_escape() const { return page != Page::Main; }

    void go_back() {
        close_wallpaper_picker();
        ntp_input.set_focused(false);
        region_search.set_focused(false);
        appearance_accent_input.set_focused(false);
        shortcuts_panel.reset();
        devices_panel.reset();
        graphics_panel.reset();
        connectivity_panel.reset();
        if (page == Page::Appearance || page == Page::Taskbar || page == Page::TimeRegion ||
            page == Page::Shortcuts || page == Page::Devices || page == Page::Graphics ||
            page == Page::Network || page == Page::RemoteDesktop) {
            page = Page::Main;
            content_scroll_ = 0;
            hover_idx = -1;
            redraw();
        } else if (on_back_to_apps) {
            on_back_to_apps();
        }
    }

    static void draw_gear_icon(cairo_t* cr, double cx, double cy, double r, const ui::Color& col) {
        fw::Cairo c(cr);
        c.stroke_circle(cx, cy, r * 0.42, 1.6, col);
        for (int i = 0; i < 8; i++) {
            double a = i * M_PI / 4.0;
            c.line(cx + std::cos(a) * r * 0.62, cy + std::sin(a) * r * 0.62,
                   cx + std::cos(a) * r * 0.92, cy + std::sin(a) * r * 0.92,
                   1.6, col);
        }
    }

    static void draw_reload_icon(cairo_t* cr, double cx, double cy, double r, const ui::Color& col) {
        fw::Cairo c(cr);
        double a0 = -0.35;
        double a1 = a0 + 1.55 * M_PI;
        c.stroke_arc(cx, cy, r, a0, a1, 1.7, col, 1.0, CAIRO_LINE_CAP_ROUND);
        double ax = cx + std::cos(a0) * r;
        double ay = cy + std::sin(a0) * r;
        cairo_new_path(cr);
        cairo_move_to(cr, ax - 4.0, ay - 2.0);
        cairo_line_to(cr, ax, ay);
        cairo_line_to(cr, ax + 1.2, ay - 4.2);
        c.set_color(col);
        cairo_set_line_width(cr, 1.7);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_stroke(cr);
    }

    bool step(double now, double& due) {
        if (page == Page::Devices) return devices_panel.step(now, due);
        if (page != Page::TimeRegion) return false;
        bool anim_active = false;
        auto step_a = [&](anim::Animated& a) {
            if (a.running) { a.step(now); anim_active = true; }
        };
        step_a(tab_anim);
        step_a(ntp_toggle_anim);
        step_a(reg_mode_anim);
        step_a(clock_h_anim);
        step_a(clock_m_anim);
        step_a(clock_s_anim);

        if (tr_busy) {
            spinner_angle = std::fmod(spinner_angle + 0.22, 2.0 * M_PI);
            anim_active = true;
        }
        time_t t = time(nullptr);
        bool sec_changed = (t != last_clock_sec);
        if (sec_changed) last_clock_sec = t;
        if (anim_active || sec_changed) redraw();

        due = anim_active ? (now + anim::kFrameMs) : (now + 1000.0);
        return true;
    }

    void draw(cairo_t* cr, int w, int h) {
        view_w = w; view_h = h;
        fw::Cairo c(cr);
        c.fill_rect(0, 0, w, 46, theme::title_active);
        c.fill_rect(0, 46, w, 1, theme::border_inactive);

        r_back   = {10, 9, 32, 28};
        r_reload = {w - 42, 9, 32, 28};
        if (hover_idx == 0) {
            c.fill_rounded_rect(r_back.x, r_back.y, r_back.w, r_back.h, 6, theme::btn_neutral);
        }
        double bx = r_back.x + 16, by = r_back.y + 14;
        c.line(bx + 5, by, bx - 5, by, 1.8, theme::text_active, 1.0, CAIRO_LINE_CAP_ROUND);
        cairo_new_path(cr);
        cairo_move_to(cr, bx - 1, by - 4); cairo_line_to(cr, bx - 5, by); cairo_line_to(cr, bx - 1, by + 4);
        c.set_color(theme::text_active);
        cairo_set_line_width(cr, 1.8);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_stroke(cr);

        draw_gear_icon(cr, 56, 23, 8.5, theme::accent);

        cairo_save(cr);
        cairo_rectangle(cr, 70, 0, std::max(0, r_reload.x - 76), 46);
        cairo_clip(cr);
        std::string title = "Settings";
        if (page == Page::Appearance) title = "Settings  /  Appearance";
        else if (page == Page::Taskbar) title = "Settings  /  Taskbar";
        else if (page == Page::TimeRegion) title = "Settings  /  Time, Region & Language";
        else if (page == Page::Shortcuts) title = "Settings  /  Shortcuts";
        else if (page == Page::Devices) title = "Settings  /  Devices & Drivers";
        else if (page == Page::Graphics) title = "Settings  /  Graphics & GPU";
        else if (page == Page::Network) title = "Settings  /  Network & Internet / VPN";
        else if (page == Page::RemoteDesktop) title = "Settings  /  Remote Desktop";
        c.text(72, 28, title, 14.0, theme::text_active, true);
        cairo_restore(cr);

        if (hover_idx == 5) {
            c.fill_rounded_rect(r_reload.x, r_reload.y, r_reload.w, r_reload.h, 6, theme::btn_neutral);
        }
        draw_reload_icon(cr, r_reload.x + 16, r_reload.y + 14.5, 6.5,
                         hover_idx == 5 ? theme::accent : theme::text_active);

        const int content_extent = page_content_height(w, h);
        const int virtual_h = std::max(h, content_extent);
        const int max_content_scroll = std::max(0, content_extent - h);
        content_scroll_ = std::clamp(content_scroll_, 0, max_content_scroll);

        cairo_save(cr);
        cairo_rectangle(cr, 0, 46, w, std::max(0, h - 46));
        cairo_clip(cr);
        cairo_translate(cr, 0, -content_scroll_);

        if (page == Page::Main) draw_main_page(cr, w);
        else if (page == Page::Appearance) draw_appearance_page(cr, w);
        else if (page == Page::Taskbar) draw_taskbar_page(cr, w);
        else if (page == Page::TimeRegion) draw_time_region_page(cr, w, virtual_h);
        else if (page == Page::Shortcuts) shortcuts_panel.draw(cr, w, h);
        else if (page == Page::Devices) devices_panel.draw(cr, w, h);
        else if (page == Page::Graphics) {
            cairo_save(cr);
            cairo_translate(cr, 0, 46);
            graphics_panel.draw(cr, w, std::max(1, h - 46));
            cairo_restore(cr);
        }
        else if (page == Page::Network || page == Page::RemoteDesktop) {
            cairo_save(cr);
            cairo_translate(cr, 0, 46);
            connectivity_panel.draw(cr, w, std::max(1, virtual_h - 46));
            cairo_restore(cr);
        }
        cairo_restore(cr);

        if (max_content_scroll > 0 && h > 52) {
            const int track_y = 50;
            const int track_h = std::max(1, h - track_y - 4);
            const int viewport_h = std::max(1, h - 46);
            const int thumb_h = std::clamp((int)((double)track_h * viewport_h /
                                                  std::max(viewport_h, content_extent - 46)),
                                           22, track_h);
            const int thumb_y = track_y + (int)((double)(track_h - thumb_h) *
                                                   content_scroll_ / max_content_scroll);
            c.fill_rounded_rect(w - 6, track_y, 3, track_h, 1.5, theme::active_tokens().surface_sunken);
            c.fill_rounded_rect(w - 6, thumb_y, 3, thumb_h, 1.5, theme::btn_neutral);
        }
        if (auth_modal.is_open()) auth_modal.draw(cr, w, h);
    }

    bool handle_xevent(Window win, XEvent& ev) {
        host_window_ = win;
        auth_modal.set_host_window(win);
        if (auth_modal.is_open()) {
            return auth_modal.handle_xevent(win, ev);
        }
        XEvent content_ev = ev;
        if (ev.type == MotionNotify && ev.xmotion.y >= 46) {
            content_ev.xmotion.y += content_scroll_;
        } else if ((ev.type == ButtonPress || ev.type == ButtonRelease) &&
                   ev.xbutton.y >= 46) {
            content_ev.xbutton.y += content_scroll_;
        }
        if (page == Page::Shortcuts) {
            if (!shortcuts_panel.is_recording() && ev.type == ButtonPress && ev.xbutton.button == Button1) {
                if (r_back.contains(ev.xbutton.x, ev.xbutton.y) || r_reload.contains(ev.xbutton.x, ev.xbutton.y))
                    return on_click(ev.xbutton.x, ev.xbutton.y, win);
            }
            if (shortcuts_panel.handle_xevent(win, content_ev)) return true;
            if (ev.type == KeyPress) {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape && can_handle_escape()) { go_back(); return true; }
            }
            return false;
        }
        if (page == Page::Devices) {
            if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
                if (r_back.contains(ev.xbutton.x, ev.xbutton.y) || r_reload.contains(ev.xbutton.x, ev.xbutton.y))
                    return on_click(ev.xbutton.x, ev.xbutton.y, win);
            }
            if (devices_panel.handle_xevent(win, content_ev)) return true;
            if (ev.type == KeyPress) {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape && can_handle_escape()) { go_back(); return true; }
            }
            return false;
        }
        if (page == Page::Graphics) {
            if (ev.type == ButtonPress && ev.xbutton.button == Button1 &&
                (r_back.contains(ev.xbutton.x, ev.xbutton.y) || r_reload.contains(ev.xbutton.x, ev.xbutton.y)))
                return on_click(ev.xbutton.x, ev.xbutton.y, win);
            XEvent local = content_ev;
            if (ev.type == MotionNotify) local.xmotion.y -= 46;
            else if (ev.type == ButtonPress || ev.type == ButtonRelease) local.xbutton.y -= 46;
            if (graphics_panel.handle_xevent(win, local)) return true;
            if (ev.type == ButtonPress &&
                (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                ev.xbutton.y >= 46 && page_content_height(view_w, view_h) > view_h) {
                content_scroll_ = std::clamp(content_scroll_ +
                    (ev.xbutton.button == Button4 ? -42 : 42), 0,
                    page_content_height(view_w, view_h) - view_h);
                redraw();
                return true;
            }
            if (ev.type == KeyPress && XLookupKeysym(&ev.xkey, 0) == XK_Escape) { go_back(); return true; }
            return false;
        }
        if (page == Page::Network || page == Page::RemoteDesktop) {
            if (ev.type == ButtonPress && ev.xbutton.button == Button1 &&
                (r_back.contains(ev.xbutton.x, ev.xbutton.y) || r_reload.contains(ev.xbutton.x, ev.xbutton.y)))
                return on_click(ev.xbutton.x, ev.xbutton.y, win);
            XEvent local = content_ev;
            if (ev.type == MotionNotify) local.xmotion.y -= 46;
            else if (ev.type == ButtonPress || ev.type == ButtonRelease) local.xbutton.y -= 46;
            if (connectivity_panel.handle_xevent(win, local)) return true;
            if (ev.type == ButtonPress &&
                (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                ev.xbutton.y >= 46 && page_content_height(view_w, view_h) > view_h) {
                content_scroll_ = std::clamp(content_scroll_ +
                    (ev.xbutton.button == Button4 ? -42 : 42), 0,
                    page_content_height(view_w, view_h) - view_h);
                redraw();
                return true;
            }
            if (ev.type == KeyPress && XLookupKeysym(&ev.xkey, 0) == XK_Escape) { go_back(); return true; }
            return false;
        }
        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            if (page == Page::Appearance &&
                appearance_accent_input.handle_xevent(wm().dpy, win, content_ev)) return true;
            if (page == Page::Appearance && wallpaper_input.handle_xevent(wm().dpy,win,content_ev)) return true;
            if (page == Page::TimeRegion) {
                if (tr_tab == TrTab::Sync && ntp_input.handle_xevent(wm().dpy, win, content_ev)) return true;
                if (tr_tab == TrTab::Region && region_search.handle_xevent(wm().dpy, win, content_ev)) return true;
            }
            return false;
        }
        if (ev.type == KeyPress) {
            if (page == Page::Appearance && appearance_accent_input.is_focused() &&
                appearance_accent_input.handle_xevent(wm().dpy, win, content_ev)) return true;
            if (page == Page::Appearance && wallpaper_input.is_focused() &&
                wallpaper_input.handle_xevent(wm().dpy,win,content_ev)) return true;
            if (page == Page::TimeRegion) {
                if (tr_tab == TrTab::Sync && ntp_input.is_focused() &&
                    ntp_input.handle_xevent(wm().dpy, win, content_ev)) return true;
                if (tr_tab == TrTab::Region && region_search.is_focused() &&
                    region_search.handle_xevent(wm().dpy, win, content_ev)) return true;
            }
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape && can_handle_escape()) { go_back(); return true; }
            return false;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win) {
            if (page == Page::Appearance &&
                appearance_accent_input.handle_xevent(wm().dpy, win, content_ev)) return true;
            if (page == Page::Appearance && wallpaper_input.handle_xevent(wm().dpy,win,content_ev)) return true;
            if (page == Page::TimeRegion) {
                if (tr_tab == TrTab::Sync && ntp_input.handle_xevent(wm().dpy, win, content_ev)) return true;
                if (tr_tab == TrTab::Region && region_search.handle_xevent(wm().dpy, win, content_ev)) return true;
            }
            return on_motion(ev.xmotion.x, ev.xmotion.y);
        }
        if (ev.type == ButtonRelease && ev.xbutton.window == win) {
            if (page == Page::Appearance &&
                appearance_accent_input.handle_xevent(wm().dpy, win, content_ev)) return true;
            if (page == Page::Appearance && wallpaper_input.handle_xevent(wm().dpy,win,content_ev)) return true;
            if (page == Page::TimeRegion) {
                if (tr_tab == TrTab::Sync && ntp_input.handle_xevent(wm().dpy, win, content_ev)) return true;
                if (tr_tab == TrTab::Region && region_search.handle_xevent(wm().dpy, win, content_ev)) return true;
            }
            return false;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == win) {
            int x = content_ev.xbutton.x, y = content_ev.xbutton.y;
            if (page == Page::Taskbar && (ev.xbutton.button == Button4 || ev.xbutton.button == Button5)) {
                int delta = (ev.xbutton.button == Button4) ? 1 : -1;
                if (r_fh_row.contains(x, y)) {
                    int nf = std::clamp(full_height + delta * 2, 26, 80);
                    if (nf != full_height) {
                        full_height = nf;
                        if (on_heights_changed) on_heights_changed(full_height, mini_height);
                        redraw();
                    }
                    return true;
                }
                if (r_mh_row.contains(x, y)) {
                    int nm = std::clamp(mini_height + delta, 6, 36);
                    if (nm != mini_height) {
                        mini_height = nm;
                        if (on_heights_changed) on_heights_changed(full_height, mini_height);
                        redraw();
                    }
                    return true;
                }
            }
            if (page == Page::Appearance) {
                if (wallpaper_input.rect().contains(x,y)) {
                    appearance_accent_input.set_focused(false); return wallpaper_input.handle_xevent(wm().dpy,win,content_ev);
                }
                if (appearance_accent_input.rect().contains(x, y)) {
                    wallpaper_input.set_focused(false);
                    ntp_input.set_focused(false);
                    region_search.set_focused(false);
                    return appearance_accent_input.handle_xevent(wm().dpy, win, content_ev);
                }
                if (ev.xbutton.button == Button1) { appearance_accent_input.set_focused(false); wallpaper_input.set_focused(false); }
            }
            if (page == Page::TimeRegion) {
                if (tr_tab == TrTab::Sync) {
                    if (ntp_input.rect().contains(x, y)) {
                        region_search.set_focused(false);
                        return ntp_input.handle_xevent(wm().dpy, win, content_ev);
                    }
                    if (ev.xbutton.button == Button1) ntp_input.set_focused(false);
                } else if (tr_tab == TrTab::Region) {
                    if (region_search.rect().contains(x, y)) {
                        ntp_input.set_focused(false);
                        return region_search.handle_xevent(wm().dpy, win, content_ev);
                    }
                    if (ev.xbutton.button == Button1) region_search.set_focused(false);
                    if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                        r_reg_list.contains(x, y)) {
                        int max_s = std::max(0, (int)filtered_items.size() * 30 - r_reg_list.h);
                        reg_scroll = std::clamp(reg_scroll + (ev.xbutton.button == Button4 ? -32 : 32), 0, max_s);
                        redraw();
                        return true;
                    }
                } else if (tr_tab == TrTab::Manual &&
                           (ev.xbutton.button == Button4 || ev.xbutton.button == Button5)) {
                    int delta = (ev.xbutton.button == Button4) ? 1 : -1;
                    for (int i = 0; i < 6; i++) {
                        if (r_man_box[i].contains(x, y)) { step_manual(i, delta); return true; }
                    }
                } else if (tr_tab == TrTab::Language &&
                           (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                           r_language_list.contains(x, y)) {
                    int max_scroll = std::max(0, (int)language_items.size() * 42 - r_language_list.h);
                    language_scroll = std::clamp(language_scroll + (ev.xbutton.button == Button4 ? -42 : 42),
                                                 0, max_scroll);
                    redraw();
                    return true;
                }
            }
            if (ev.xbutton.button == Button1) return on_click(x, y, win);
            if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                ev.xbutton.y >= 46) {
                const int max_scroll = std::max(0, page_content_height(view_w, view_h) - view_h);
                if (max_scroll > 0) {
                    content_scroll_ = std::clamp(content_scroll_ +
                        (ev.xbutton.button == Button4 ? -42 : 42), 0, max_scroll);
                    redraw();
                    return true;
                }
            }
        }
        return false;
    }

    bool on_motion(int x, int y) {
        if (y >= 46) y += content_scroll_;
        int nh = -1;
        if (r_back.contains(x, y)) nh = 0;
        else if (r_reload.contains(x, y)) nh = 5;
        else if (page == Page::Main) {
            if (r_appearance_item.contains(x, y)) nh = 1;
            else if (r_taskbar_item.contains(x, y)) nh = 2;
            else if (r_time_item.contains(x, y)) nh = 4;
            else if (r_shortcuts_item.contains(x, y)) nh = 6;
            else if (r_devices_item.contains(x, y)) nh = 7;
            else if (r_network_item.contains(x, y)) nh = 8;
            else if (r_remote_item.contains(x, y)) nh = 9;
            else if (r_graphics_item.contains(x, y)) nh = 10;
        } else if (page == Page::Appearance) {
            nh = hit_appearance(x, y);
        } else if (page == Page::Taskbar) {
            if (r_opt_bottom.contains(x, y)) nh = 2;
            else if (r_opt_top.contains(x, y)) nh = 3;
            else if (r_fh_minus.contains(x, y)) nh = 70;
            else if (r_fh_plus.contains(x, y)) nh = 71;
            else if (r_mh_minus.contains(x, y)) nh = 72;
            else if (r_mh_plus.contains(x, y)) nh = 73;
            else if (r_h_reset.contains(x, y)) nh = 74;
            else if (r_fh_val.contains(x, y)) nh = 75;
            else if (r_mh_val.contains(x, y)) nh = 76;
        } else if (page == Page::TimeRegion) {
            nh = hit_tr(x, y);
        } else if (page == Page::Shortcuts) {
            if (shortcuts_panel.on_motion(x, y)) return true;
        } else if (page == Page::Devices) {
            if (devices_panel.on_motion(x, y)) return true;
        } else if (page == Page::Graphics) {
            if (graphics_panel.on_motion(x, y - 46)) return true;
        } else if (page == Page::Network || page == Page::RemoteDesktop) {
            if (connectivity_panel.on_motion(x, y - 46)) return true;
        }
        if ((nh == 0 || nh == 5 || x < 0 || y < 0) && page == Page::Devices) {
            devices_panel.on_motion(-1, -1);
        }
        if (nh != hover_idx) { hover_idx = nh; redraw(); return true; }
        return false;
    }

    bool on_click(int x, int y, Window host_window = None) {
        if (r_back.contains(x, y)) { go_back(); return true; }
        if (r_reload.contains(x, y)) {
            wm().close_popup();
            if (wm().reload_wm) wm().reload_wm();
            return true;
        }
        if (page == Page::Main) {
            if (r_appearance_item.contains(x, y)) { open_appearance(); return true; }
            if (r_taskbar_item.contains(x, y)) { content_scroll_ = 0; page = Page::Taskbar; hover_idx = -1; redraw(); return true; }
            if (r_time_item.contains(x, y)) { open_time_region(); return true; }
            if (r_shortcuts_item.contains(x, y)) {
                content_scroll_ = 0;
                page = Page::Shortcuts;
                hover_idx = -1;
                shortcuts_panel.reset();
                redraw();
                return true;
            }
            if (r_devices_item.contains(x, y)) {
                content_scroll_ = 0;
                page = Page::Devices;
                hover_idx = -1;
                devices_panel.open();
                redraw();
                return true;
            }
            if (r_graphics_item.contains(x, y)) {
                content_scroll_ = 0;
                page = Page::Graphics;
                hover_idx = -1;
                graphics_panel.open();
                redraw();
                return true;
            }
            if (r_network_item.contains(x, y)) {
                content_scroll_ = 0;
                page = Page::Network;
                hover_idx = -1;
                connectivity_panel.open(ConnectivityPanel::Mode::Vpn);
                redraw();
                return true;
            }
            if (r_remote_item.contains(x, y)) {
                content_scroll_ = 0;
                page = Page::RemoteDesktop;
                hover_idx = -1;
                connectivity_panel.open(ConnectivityPanel::Mode::RemoteDesktop);
                redraw();
                return true;
            }
        } else if (page == Page::Appearance) {
            if (r_wallpaper_browse.contains(x, y)) { open_wallpaper_picker(host_window ? host_window : host_window_); return true; }
            if (r_wallpaper_apply.contains(x,y)) { apply_wallpaper(); return true; }
            for(int i=0;i<5;i++) if(r_wallpaper_fit[i].contains(x,y)) {
                static const char* values[]={"fill","fit","stretch","center","tile"};
                theme::preferences().wallpaper_fit=values[i]; theme::save(); redraw(); return true;
            }
            for (int i = 0; i < 4; ++i) {
                if (!r_mode[i].contains(x, y)) continue;
                static const theme::ColorMode modes[] = {
                    theme::ColorMode::Dark, theme::ColorMode::Light,
                    theme::ColorMode::Automatic, theme::ColorMode::HighContrast
                };
                appearance_accent_input.set_focused(false);
                theme::set_mode(modes[i]);
                redraw();
                return true;
            }
            for (int i = 0; i < 3; ++i) {
                if (!r_palette[i].contains(x, y)) continue;
                static const theme::Palette palettes[] = {
                    theme::Palette::Neutral, theme::Palette::Cool, theme::Palette::Warm
                };
                appearance_accent_input.set_focused(false);
                theme::set_palette(palettes[i]);
                redraw();
                return true;
            }
            static const ui::Color preset_colors[] = {
                ui::Color::hex(0x5B8DEF), ui::Color::hex(0x2FAFA1),
                ui::Color::hex(0x9476E8), ui::Color::hex(0xD28A58),
                ui::Color::hex(0xD36B83)
            };
            for (int i = 0; i < 5; ++i) {
                if (r_accent_preset[i].contains(x, y)) {
                    appearance_accent_input.set_focused(false);
                    theme::set_accent(preset_colors[i]);
                    appearance_accent_input.set_text(theme::color_hex(preset_colors[i]), false);
                    redraw();
                    return true;
                }
            }
            if (r_accent_default.contains(x, y)) {
                appearance_accent_input.set_focused(false);
                theme::clear_custom_accent();
                appearance_accent_input.clear(false);
                redraw();
                return true;
            }
            if (r_accent_apply.contains(x, y)) { apply_custom_accent(); return true; }
            if (r_auto_dark.contains(x, y)) {
                if (theme::preferences().mode == theme::ColorMode::Automatic)
                    theme::set_automatic_dark(!theme::preferences().automatic_dark);
                redraw();
                return true;
            }
            if (r_reduced_motion.contains(x, y)) {
                theme::set_reduced_motion(!theme::preferences().reduced_motion);
                redraw();
                return true;
            }
        } else if (page == Page::Taskbar) {
            if (r_opt_bottom.contains(x, y) && current_side != TaskbarSide::Bottom) {
                current_side = TaskbarSide::Bottom;
                if (on_side_changed) on_side_changed(current_side);
                redraw();
                return true;
            }
            if (r_opt_top.contains(x, y) && current_side != TaskbarSide::Top) {
                current_side = TaskbarSide::Top;
                if (on_side_changed) on_side_changed(current_side);
                redraw();
                return true;
            }
            if (r_fh_minus.contains(x, y)) {
                int nf = std::clamp(full_height - 2, 26, 80);
                if (nf != full_height) {
                    full_height = nf;
                    if (on_heights_changed) on_heights_changed(full_height, mini_height);
                    redraw();
                }
                return true;
            }
            if (r_fh_plus.contains(x, y)) {
                int nf = std::clamp(full_height + 2, 26, 80);
                if (nf != full_height) {
                    full_height = nf;
                    if (on_heights_changed) on_heights_changed(full_height, mini_height);
                    redraw();
                }
                return true;
            }
            if (r_mh_minus.contains(x, y)) {
                int nm = std::clamp(mini_height - 1, 6, 36);
                if (nm != mini_height) {
                    mini_height = nm;
                    if (on_heights_changed) on_heights_changed(full_height, mini_height);
                    redraw();
                }
                return true;
            }
            if (r_mh_plus.contains(x, y)) {
                int nm = std::clamp(mini_height + 1, 6, 36);
                if (nm != mini_height) {
                    mini_height = nm;
                    if (on_heights_changed) on_heights_changed(full_height, mini_height);
                    redraw();
                }
                return true;
            }
            if (r_h_reset.contains(x, y)) {
                if (full_height != 44 || mini_height != 18) {
                    full_height = 44;
                    mini_height = 18;
                    if (on_heights_changed) on_heights_changed(full_height, mini_height);
                    redraw();
                }
                return true;
            }
        } else if (page == Page::TimeRegion) {
            return click_tr(x, y);
        } else if (page == Page::Graphics) {
            return graphics_panel.on_click(x, y - 46);
        } else if (page == Page::Network || page == Page::RemoteDesktop) {
            return connectivity_panel.on_click(x, y - 46);
        }
        return false;
    }

private:
    int hover_idx = -1, view_w = 390, view_h = 480;
    int content_scroll_ = 0;

    int page_content_height(int w, int h) const {
        switch (page) {
            case Page::Main: return 460;
            case Page::Appearance: return 560;
            case Page::Taskbar: return 400;
            case Page::TimeRegion:
                if (tr_tab == TrTab::Manual) return 472;
                if (tr_tab == TrTab::Sync) return 392;
                return h; // Region and Language already have internal list scrollers.
            case Page::Network: return 46 + (w < 440 ? 592 : 532);
            case Page::RemoteDesktop: return 46 + (w < 440 ? 524 : 464);
            default: return h; // Remaining subpanels bound their long lists internally.
        }
    }
    ui::Rect r_back{}, r_reload{}, r_appearance_item{}, r_taskbar_item{}, r_time_item{}, r_shortcuts_item{}, r_devices_item{}, r_graphics_item{}, r_network_item{}, r_remote_item{};
    ui::Rect r_mode[4]{}, r_palette[3]{}, r_accent_preset[5]{};
    ui::Rect r_accent_input{}, r_accent_apply{}, r_accent_default{}, r_auto_dark{};
    ui::Rect r_reduced_motion{}, r_appearance_preview{};
    ui::Rect r_wallpaper_apply{}, r_wallpaper_browse{};
    ui::Rect r_wallpaper_fit[5]{};
    ui::Rect r_opt_bottom{}, r_opt_top{};
    ui::Rect r_fh_row{}, r_fh_minus{}, r_fh_val{}, r_fh_plus{};
    ui::Rect r_mh_row{}, r_mh_minus{}, r_mh_val{}, r_mh_plus{};
    ui::Rect r_h_reset{};

    ShortcutsPanel shortcuts_panel;
    DevicesPanel devices_panel;
    GraphicsPanel graphics_panel;
    ConnectivityPanel connectivity_panel;
    xlight::services::AuthModal auth_modal;
    fw::InputBox appearance_accent_input;
    fw::InputBox wallpaper_input;
    xfiles::ExplorerWindow* wallpaper_picker_ = nullptr;
    Window host_window_ = None;
    std::string wallpaper_status;

    TrTab tr_tab = TrTab::Sync;
    anim::Animated tab_anim, ntp_toggle_anim, reg_mode_anim;
    anim::Animated clock_h_anim, clock_m_anim, clock_s_anim;
    double spinner_angle = 0.0;
    time_t last_clock_sec = 0;

    bool ntp_enabled = true, ntp_synced = false, tr_busy = false;
    std::string tr_status = "Ready", cur_tz = "UTC", cur_locale = "en_US.UTF-8";
    fw::InputBox ntp_input, region_search;

    int man_yr = 2025, man_mon = 1, man_day = 1, man_h = 12, man_m = 0, man_s = 0;

    bool reg_is_locale = false;
    int reg_scroll = 0;
    std::vector<std::string> all_tzs, all_locales, filtered_items;

    ui::Rect r_tabs[4]{}, r_ntp_toggle{}, r_ntp_apply{}, r_ntp_sync{}, r_chips[4]{};
    ui::Rect r_language_list{};
    std::vector<lang::LanguageInfo> language_items;
    int language_scroll = 0;
    ui::Rect r_man_plus[6]{}, r_man_box[6]{}, r_man_minus[6]{}, r_man_now{}, r_man_apply{};
    ui::Rect r_reg_tz{}, r_reg_loc{}, r_reg_list{};

    void redraw() { if (on_redraw) on_redraw(); }
    void wake() { if (on_wake_anim) on_wake_anim(); }

    static std::string read_cur_timezone() {
        // /etc/localtime is the effective libc timezone source. Prefer its
        // zoneinfo symlink over /etc/timezone, which can be stale on upgraded
        // Ubuntu/Debian systems or when another tool changed the timezone.
        char buf[512];
        ssize_t n = readlink("/etc/localtime", buf, sizeof(buf) - 1);
        if (n > 0) {
            std::string p(buf, (size_t)n);
            const std::string k = "zoneinfo/";
            auto pos = p.find(k);
            if (pos != std::string::npos) return p.substr(pos + k.size());
        }
        std::ifstream f("/etc/timezone");
        std::string s;
        if (f && std::getline(f, s)) {
            s = sysutil::trim(s);
            if (!s.empty()) return s;
        }
        return "UTC";
    }

    static std::string read_cur_locale() {
        // Debian/Ubuntu and newer systemd distributions may use different
        // files. If both exist, the most recently updated LANG wins.
        const char* paths[] = {"/etc/default/locale", "/etc/locale.conf"};
        std::string configured;
        time_t configured_mtime = 0;
        for (const char* path : paths) {
            struct stat st{};
            if (stat(path, &st) != 0) continue;
            std::ifstream f(path);
            std::string line;
            while (f && std::getline(f, line)) {
                line = sysutil::trim(line);
                if (line.rfind("LANG=", 0) == 0) {
                    std::string v = sysutil::trim(line.substr(5));
                    if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'')) v = v.substr(1, v.size() - 2);
                    if (!v.empty() && (configured.empty() || st.st_mtime >= configured_mtime)) {
                        configured = v;
                        configured_mtime = st.st_mtime;
                    }
                    break;
                }
            }
        }
        if (!configured.empty()) return configured;
        const char* lc = getenv("LANG");
        if (!lc || !*lc) lc = getenv("LC_TIME");
        return (lc && *lc) ? std::string(lc) : "en_US.UTF-8";
    }

    static std::string read_cur_ntp_server() {
        const char* paths[] = {"/etc/systemd/timesyncd.conf.d/xlight.conf",
                               "/etc/systemd/timesyncd.conf", "/etc/chrony/chrony.conf", "/etc/ntp.conf"};
        for (const char* p : paths) {
            std::ifstream f(p);
            std::string line;
            while (f && std::getline(f, line)) {
                line = sysutil::trim(line);
                if (line.empty() || line[0] == '#') continue;
                if (line.rfind("NTP=", 0) == 0) {
                    std::istringstream ss(line.substr(4));
                    std::string tok;
                    if (ss >> tok) return tok;
                }
                if (line.rfind("pool ", 0) == 0 || line.rfind("server ", 0) == 0) {
                    std::istringstream ss(line);
                    std::string kw, srv;
                    if (ss >> kw >> srv) return srv;
                }
            }
        }
        return "pool.ntp.org";
    }

    void load_zoneinfo_list() {
        if (!all_tzs.empty()) return;
        std::set<std::string> uniq{"UTC"};
        const char* tabs[] = {"/usr/share/zoneinfo/zone1970.tab", "/usr/share/zoneinfo/zone.tab"};
        for (const char* tp : tabs) {
            std::ifstream f(tp);
            if (!f) continue;
            std::string line;
            while (std::getline(f, line)) {
                if (line.empty() || line[0] == '#') continue;
                std::istringstream ss(line);
                std::string cc, coords, tz;
                if (ss >> cc >> coords >> tz) uniq.insert(tz);
            }
            if (uniq.size() > 1) break;
        }
        // Minimal Ubuntu images may omit zone.tab even when timedatectl can
        // enumerate the installed timezone database.
        if (uniq.size() == 1) {
            wm().async.run("timedatectl list-timezones 2>/dev/null", [this](const std::string& out) {
                std::set<std::string> found{"UTC"};
                std::istringstream ss(out);
                std::string line;
                while (std::getline(ss, line)) {
                    line = sysutil::trim(line);
                    if (!line.empty()) found.insert(line);
                }
                if (found.size() > 1) {
                    all_tzs.assign(found.begin(), found.end());
                    if (page == Page::TimeRegion && tr_tab == TrTab::Region && !reg_is_locale) {
                        rebuild_region_filter();
                        redraw();
                    }
                }
            });
        }
        // Keep common choices available if the image has no timezone database
        // metadata at all; applying one will bootstrap tzdata first.
        if (uniq.size() == 1) {
            for (const char* zone : {"America/Sao_Paulo", "America/New_York", "Europe/London",
                                     "Europe/Berlin", "Asia/Tokyo", "Asia/Kolkata", "Australia/Sydney"})
                uniq.insert(zone);
        }
        all_tzs.assign(uniq.begin(), uniq.end());
    }

    void load_locales_async() {
        if (!all_locales.empty()) return;
        all_locales = {"en_US.UTF-8", "en_GB.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8",
                       "es_ES.UTF-8", "it_IT.UTF-8", "pt_BR.UTF-8", "ru_RU.UTF-8",
                       "ja_JP.UTF-8", "ko_KR.UTF-8", "zh_CN.UTF-8", "C.UTF-8"};
        wm().async.run("locale -a 2>/dev/null", [this](const std::string& out) {
            std::set<std::string> uniq(all_locales.begin(), all_locales.end());
            std::istringstream ss(out);
            std::string line;
            while (std::getline(ss, line)) {
                line = sysutil::trim(line);
                if (!line.empty() && line != "C" && line != "POSIX") uniq.insert(line);
            }
            all_locales.assign(uniq.begin(), uniq.end());
            if (page == Page::TimeRegion && tr_tab == TrTab::Region && reg_is_locale) {
                rebuild_region_filter();
                redraw();
            }
        });
    }

    void rebuild_region_filter() {
        filtered_items.clear();
        std::string q = sysutil::lower_str(sysutil::trim(region_search.text()));
        const auto& src = reg_is_locale ? all_locales : all_tzs;
        for (const auto& it : src) {
            if (q.empty() || sysutil::lower_str(it).find(q) != std::string::npos)
                filtered_items.push_back(it);
        }
    }

    void load_manual_from_now(bool animate) {
        time_t t = time(nullptr);
        tm lt; localtime_r(&t, &lt);
        man_yr = lt.tm_year + 1900; man_mon = lt.tm_mon + 1; man_day = lt.tm_mday;
        man_h = lt.tm_hour; man_m = lt.tm_min; man_s = lt.tm_sec;
        if (animate) {
            clock_h_anim.go((man_h % 12) + man_m / 60.0, 260, anim::Ease::OutCubic);
            clock_m_anim.go((double)man_m, 260, anim::Ease::OutCubic);
            clock_s_anim.go((double)man_s, 260, anim::Ease::OutCubic);
            wake();
        } else {
            clock_h_anim.set((man_h % 12) + man_m / 60.0);
            clock_m_anim.set((double)man_m);
            clock_s_anim.set((double)man_s);
        }
    }

    void open_time_region() {
        content_scroll_ = 0;
        page = Page::TimeRegion;
        hover_idx = -1;
        tr_tab = TrTab::Sync;
        tab_anim.set(0.0);
        reg_mode_anim.set(reg_is_locale ? 1.0 : 0.0);
        cur_tz = read_cur_timezone();
        cur_locale = read_cur_locale();
        ntp_input.set_text(read_cur_ntp_server(), false);
        load_manual_from_now(false);
        load_zoneinfo_list();
        load_locales_async();
        rebuild_region_filter();
        language_items = lang::available_languages();
        language_scroll = 0;

        ntp_toggle_anim.set(ntp_enabled ? 1.0 : 0.0);
        wm().async.run("timedatectl show -p NTP -p NTPSynchronized --value 2>/dev/null",
                       [this](const std::string& out) {
            std::istringstream ss(out);
            std::string l1, l2;
            if (std::getline(ss, l1)) {
                ntp_enabled = (sysutil::trim(l1) == "yes");
                ntp_toggle_anim.go(ntp_enabled ? 1.0 : 0.0, 200, anim::Ease::OutCubic);
            }
            if (std::getline(ss, l2)) ntp_synced = (sysutil::trim(l2) == "yes");
            wake(); redraw();
        });
        wake(); redraw();
    }

    void switch_tr_tab(TrTab t) {
        content_scroll_ = 0;
        tr_tab = t;
        ntp_input.set_focused(false);
        region_search.set_focused(false);
        tab_anim.go((double)(int)t, 220, anim::Ease::OutCubic);
        if (t == TrTab::Manual) load_manual_from_now(true);
        if (t == TrTab::Region) rebuild_region_filter();
        if (t == TrTab::Language) {
            language_items = lang::available_languages();
            language_scroll = 0;
        }
        wake(); redraw();
    }

    void run_tr_cmd(const std::string& cmd, const std::string& busy_msg,
                    const std::string& ok_msg, std::function<void()> on_ok = nullptr) {
        if (tr_busy) return;
        tr_busy = true;
        tr_status = busy_msg;
        wake(); redraw();
        wm().async.run(cmd + " 2>&1; echo __EXIT:$?", [this, ok_msg, on_ok](const std::string& out) {
            tr_busy = false;
            int code = 1;
            auto pos = out.rfind("__EXIT:");
            if (pos != std::string::npos) code = std::atoi(out.c_str() + pos + 7);
            if (code == 0) {
                tr_status = ok_msg;
                if (on_ok) on_ok();
                if (on_time_changed) on_time_changed();
            } else {
                std::string err = sysutil::trim(pos != std::string::npos ? out.substr(0, pos) : out);
                auto nl = err.find_last_of('\n');
                if (nl != std::string::npos) err = sysutil::trim(err.substr(nl + 1));
                tr_status = err.empty() ? "Action failed (check permissions)" : err;
            }
            redraw();
        });
    }

    void run_tr_priv_cmd(const std::string& inner_cmd, const std::string& busy_msg,
                         const std::string& ok_msg, std::function<void()> on_ok = nullptr) {
        if (tr_busy) return;
        tr_busy = true;
        tr_status = busy_msg;
        wake(); redraw();
        auth_modal.run_privileged(busy_msg, inner_cmd, [this, ok_msg, on_ok](int code, const std::string& out) {
            tr_busy = false;
            if (code == 0) {
                tr_status = ok_msg;
                if (on_ok) on_ok();
                if (on_time_changed) on_time_changed();
            } else if (code == 125) {
                tr_status = "Authentication cancelled";
            } else {
                std::string err = sysutil::trim(out);
                auto nl = err.find_last_of('\n');
                if (nl != std::string::npos) err = sysutil::trim(err.substr(nl + 1));
                tr_status = err.empty() ? "Action failed (check permissions)" : err;
            }
            redraw();
        });
    }

    void toggle_ntp() {
        bool target = !ntp_enabled;
        ntp_enabled = target;
        ntp_toggle_anim.go(target ? 1.0 : 0.0, 200, anim::Ease::OutCubic);
        std::string cmd = std::string("timedatectl set-ntp ") + (target ? "true" : "false");
        run_tr_priv_cmd(cmd, target ? "Enabling NTP..." : "Disabling NTP...",
                        target ? "Automatic NTP sync enabled" : "Automatic NTP sync disabled");
    }

    void apply_ntp_server() {
        std::string srv = sysutil::trim(ntp_input.text());
        if (srv.empty()) { tr_status = "Enter an NTP server address"; redraw(); return; }
        std::string qs = sysutil::shell_quote(srv);
        std::string inner =
            "if [ -d /etc/systemd ]; then mkdir -p /etc/systemd/timesyncd.conf.d && "
            "printf '[Time]\\nNTP=%s\\n' " + qs + " > /etc/systemd/timesyncd.conf.d/xlight.conf && "
            "(systemctl restart systemd-timesyncd 2>/dev/null || true); "
            "elif [ -f /etc/chrony/chrony.conf ]; then "
            "sed -i '/^pool \\|^server /d' /etc/chrony/chrony.conf && "
            "printf 'server %s iburst\\n' " + qs + " >> /etc/chrony/chrony.conf && "
            "(systemctl restart chronyd 2>/dev/null || systemctl restart chrony 2>/dev/null || true); "
            "else exit 1; fi";
        run_tr_priv_cmd(inner, "Updating NTP server...", "Saved NTP server: " + srv);
    }

    void sync_now() {
        std::string srv = sysutil::trim(ntp_input.text());
        if (srv.empty()) srv = "pool.ntp.org";
        std::string qs = sysutil::shell_quote(srv);
        std::string cmd =
            "if command -v chronyc >/dev/null 2>&1 && chronyc tracking >/dev/null 2>&1; then "
            "chronyc makestep; "
            "elif command -v ntpdate >/dev/null 2>&1; then "
            "ntpdate -u " + qs + "; "
            "else timedatectl set-ntp true && (systemctl restart systemd-timesyncd 2>/dev/null || true); fi";
        run_tr_priv_cmd(cmd, "Syncing clock...", "Time synchronized with " + srv, [this]() {
            ntp_synced = true;
            ntp_enabled = true;
            ntp_toggle_anim.go(1.0, 200, anim::Ease::OutCubic);
        });
    }

    static int days_in_month(int y, int m) {
        static const int d[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
        if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) return 29;
        return d[std::clamp(m - 1, 0, 11)];
    }

    void step_manual(int idx, int delta) {
        if (idx == 0) man_h = (man_h + delta + 24) % 24;
        else if (idx == 1) man_m = (man_m + delta + 60) % 60;
        else if (idx == 2) man_s = (man_s + delta + 60) % 60;
        else if (idx == 3) man_yr = std::clamp(man_yr + delta, 1970, 2099);
        else if (idx == 4) man_mon = ((man_mon - 1 + delta + 12) % 12) + 1;
        else if (idx == 5) {
            int dm = days_in_month(man_yr, man_mon);
            man_day = ((man_day - 1 + delta + dm) % dm) + 1;
        }
        man_day = std::clamp(man_day, 1, days_in_month(man_yr, man_mon));
        clock_h_anim.go((man_h % 12) + man_m / 60.0, 180, anim::Ease::OutCubic);
        clock_m_anim.go((double)man_m, 180, anim::Ease::OutCubic);
        clock_s_anim.go((double)man_s, 180, anim::Ease::OutCubic);
        wake(); redraw();
    }

    void apply_manual_time() {
        char ts[32];
        snprintf(ts, sizeof ts, "%04d-%02d-%02d %02d:%02d:%02d",
                 man_yr, man_mon, man_day, man_h, man_m, man_s);
        std::string qt = sysutil::shell_quote(ts);
        std::string cmd =
            "(timedatectl set-ntp false 2>/dev/null || true); "
            "if command -v timedatectl >/dev/null 2>&1; then timedatectl set-time " + qt +
            "; else date -s " + qt + " && (hwclock --systohc 2>/dev/null || true); fi";
        run_tr_priv_cmd(cmd, "Applying date & time...", std::string("Clock set to ") + ts, [this]() {
            ntp_enabled = false;
            ntp_toggle_anim.go(0.0, 200, anim::Ease::OutCubic);
        });
    }

    void apply_region_item(const std::string& val) {
        const std::string qv = sysutil::shell_quote(val);
        if (!reg_is_locale) {
            // Ubuntu containers and minimal installations may not have a
            // working systemd timedated service. Ensure tzdata exists, prefer
            // timedatectl, then apply and verify the zoneinfo file directly.
            std::string cmd =
                "zone=" + qv + "; "
                "if [ ! -f \"/usr/share/zoneinfo/$zone\" ] && command -v apt-get >/dev/null 2>&1; then "
                "  apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y tzdata || exit $?; "
                "fi; "
                "test -f \"/usr/share/zoneinfo/$zone\" || { echo \"Timezone data missing for $zone (install tzdata)\"; exit 1; }; "
                "if command -v timedatectl >/dev/null 2>&1; then "
                "  timedatectl set-timezone \"$zone\" >/dev/null 2>&1 || true; "
                "fi; "
                "if ! cmp -s /etc/localtime \"/usr/share/zoneinfo/$zone\"; then "
                "  ln -sfn \"/usr/share/zoneinfo/$zone\" /etc/localtime || exit $?; "
                "fi; "
                "printf '%s\\n' \"$zone\" > /etc/timezone || exit $?; "
                "cmp -s /etc/localtime \"/usr/share/zoneinfo/$zone\" || { echo \"Timezone verification failed: /etc/localtime was not updated\"; exit 1; }";
            run_tr_priv_cmd(cmd, "Setting timezone...", "Timezone applied: " + val, [this, val]() {
                tzset();
                cur_tz = read_cur_timezone();
                if (cur_tz != val) tr_status = "Timezone verification failed; detected " + cur_tz;
            });
        } else {
            std::string locale_value = val;
            const auto locale_dot = locale_value.find('.');
            if (locale_dot != std::string::npos &&
                sysutil::lower_str(locale_value.substr(locale_dot + 1)) == "utf8")
                locale_value = locale_value.substr(0, locale_dot) + ".UTF-8";
            const std::string locale_qv = sysutil::shell_quote(locale_value);
            // Ubuntu/Debian require locale-gen configuration in /etc/locale.gen;
            // update-locale persists LANG in /etc/default/locale. Install the
            // locales package if this is a minimal Ubuntu image.
            std::string cmd =
                "locale=" + locale_qv + "; "
                "if command -v apt-get >/dev/null 2>&1 && ! command -v locale-gen >/dev/null 2>&1; then "
                "  apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y locales || exit $?; "
                "fi; "
                "locale_source=$(printf '%s' \"$locale\" | cut -d. -f1); "
                "if command -v locale-gen >/dev/null 2>&1 && [ -f /etc/locale.gen ] && [ \"$locale\" != \"C.UTF-8\" ]; then "
                "  if grep -Fq \"$locale UTF-8\" /etc/locale.gen; then "
                "    sed -i -E \"s/^[[:space:]]*#[[:space:]]*($locale[[:space:]]+UTF-8)/\\\\1/\" /etc/locale.gen; "
                "  else printf '%s UTF-8\\n' \"$locale\" >> /etc/locale.gen; fi && "
                "  locale-gen || exit $?; "
                "fi; "
                "if [ \"$locale\" != \"C.UTF-8\" ] && command -v locale >/dev/null 2>&1; then "
                "  locale_base=${locale%%.*}; "
                "  locale -a | grep -Eiq \"^$locale_base\\.(utf8|utf-8)$\" || { echo \"Locale generation did not produce $locale\"; exit 1; }; "
                "fi; "
                "if command -v update-locale >/dev/null 2>&1; then "
                "  update-locale LANG=\"$locale\" || exit $?; "
                "elif command -v localectl >/dev/null 2>&1; then "
                "  localectl set-locale \"LANG=$locale\" || exit $?; "
                "else "
                "  printf 'LANG=%s\\n' \"$locale\" > /etc/locale.conf || exit $?; "
                "  if [ -d /etc/default ]; then printf 'LANG=%s\\n' \"$locale\" > /etc/default/locale || exit $?; fi; "
                "fi; "
                "if command -v update-locale >/dev/null 2>&1; then "
                "  actual=$(sed -n 's/^[[:space:]]*LANG=//p' /etc/default/locale | tail -n 1); "
                "else actual=$(sed -n 's/^[[:space:]]*LANG=//p' /etc/locale.conf | tail -n 1); fi; "
                "actual=$(printf '%s' \"$actual\" | tr -d '\\\"'); "
                "[ \"$actual\" = \"$locale\" ] || { echo \"Locale verification failed: configured LANG is $actual\"; exit 1; }";
            run_tr_priv_cmd(cmd, "Setting region/locale...", "Locale saved: " + locale_value + " (sign out and back in to apply session-wide)", [this, locale_value]() {
                cur_locale = read_cur_locale();
                if (cur_locale != locale_value) tr_status = "Locale verification failed; detected " + cur_locale;
            });
        }
    }

    int hit_tr(int x, int y) const {
        for (int i = 0; i < 4; i++) if (r_tabs[i].contains(x, y)) return 10 + i;
        if (tr_tab == TrTab::Sync) {
            if (r_ntp_toggle.contains(x, y)) return 20;
            if (r_ntp_apply.contains(x, y)) return 21;
            if (r_ntp_sync.contains(x, y)) return 22;
            for (int i = 0; i < 4; i++) if (r_chips[i].contains(x, y)) return 23 + i;
        } else if (tr_tab == TrTab::Manual) {
            for (int i = 0; i < 6; i++) {
                if (r_man_plus[i].contains(x, y)) return 30 + i;
                if (r_man_minus[i].contains(x, y)) return 40 + i;
            }
            if (r_man_now.contains(x, y)) return 50;
            if (r_man_apply.contains(x, y)) return 51;
        } else if (tr_tab == TrTab::Region) {
            if (r_reg_tz.contains(x, y)) return 60;
            if (r_reg_loc.contains(x, y)) return 61;
            if (r_reg_list.contains(x, y)) {
                int row = (y - r_reg_list.y + reg_scroll) / 30;
                if (row >= 0 && row < (int)filtered_items.size()) return 100 + row;
            }
        } else if (tr_tab == TrTab::Language && r_language_list.contains(x, y)) {
            int row = (y - r_language_list.y + language_scroll) / 42;
            if (row >= 0 && row < (int)language_items.size()) return 200 + row;
        }
        return -1;
    }

    bool click_tr(int x, int y) {
        int h = hit_tr(x, y);
        if (h >= 10 && h <= 13) { switch_tr_tab((TrTab)(h - 10)); return true; }
        if (h >= 200 && tr_tab == TrTab::Language) {
            const int idx = h - 200;
            if (idx >= 0 && idx < (int)language_items.size()) {
                const std::string code = language_items[(size_t)idx].code;
                if (code != lang::active_language() && lang::set_language(code)) {
                    // The selection is persisted before restarting; all canvases are then
                    // recreated with the target language loaded from SQLite on startup.
                    wm().close_popup();
                    if (wm().reload_wm) wm().reload_wm();
                }
                return true;
            }
        }
        if (h == 20) { toggle_ntp(); return true; }
        if (h == 21) { apply_ntp_server(); return true; }
        if (h == 22) { sync_now(); return true; }
        static const char* kPresets[4] = {"pool.ntp.org", "time.google.com", "time.cloudflare.com", "time.nist.gov"};
        if (h >= 23 && h <= 26) {
            ntp_input.set_text(kPresets[h - 23], true);
            ntp_input.set_focused(true);
            redraw();
            return true;
        }
        if (h >= 30 && h <= 35) { step_manual(h - 30, 1); return true; }
        if (h >= 40 && h <= 45) { step_manual(h - 40, -1); return true; }
        if (h == 50) { load_manual_from_now(true); tr_status = "Loaded current system time"; redraw(); return true; }
        if (h == 51) { apply_manual_time(); return true; }
        if (h == 60 && reg_is_locale) {
            reg_is_locale = false; reg_scroll = 0;
            reg_mode_anim.go(0.0, 180, anim::Ease::OutCubic);
            rebuild_region_filter(); wake(); redraw(); return true;
        }
        if (h == 61 && !reg_is_locale) {
            reg_is_locale = true; reg_scroll = 0;
            reg_mode_anim.go(1.0, 180, anim::Ease::OutCubic);
            rebuild_region_filter(); wake(); redraw(); return true;
        }
        if (h >= 100 && h - 100 < (int)filtered_items.size()) {
            apply_region_item(filtered_items[(size_t)(h - 100)]);
            return true;
        }
        return false;
    }

    void open_appearance() {
        content_scroll_ = 0;
        page = Page::Appearance;
        hover_idx = -1;
        appearance_accent_input.set_focused(false);
        const auto& pref = theme::preferences();
        appearance_accent_input.set_text(pref.custom_accent_enabled ? theme::color_hex(pref.custom_accent) : "", false);
        redraw();
    }

    void apply_custom_accent() {
        ui::Color parsed;
        const std::string value = sysutil::trim(appearance_accent_input.text());
        if (!theme::parse_hex_color(value, parsed)) {
            redraw();
            return;
        }
        theme::set_accent(parsed);
        appearance_accent_input.set_focused(false);
        redraw();
    }

    void open_wallpaper_picker(Window transient_for) {
        if (has_wallpaper_picker()) return;

        xfiles::PickerRequest request;
        request.mode = xfiles::PickerMode::OpenFile;
        request.title = "Choose wallpaper image";
        request.accept_label = "Choose";
        request.transient_for = (unsigned long)transient_for;

        xfiles::PickerFilter images;
        images.label = "Image files";
        for (const char* ext : {".png", ".jpg", ".jpeg", ".webp", ".bmp", ".gif", ".svg"}) {
            images.rules.push_back({0, std::string("*") + ext});
        }
        images.rules.push_back({1, "image/svg+xml"});
        request.filters.push_back(std::move(images));

        std::string current = sysutil::trim(wallpaper_input.text());
        struct stat st{};
        if (!current.empty() && stat(current.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            request.initial_folder = current;
        } else if (!current.empty()) {
            const size_t slash = current.find_last_of('/');
            request.initial_folder = slash == std::string::npos ? "." :
                (slash == 0 ? "/" : current.substr(0, slash));
        } else {
            const char* home = std::getenv("HOME");
            request.initial_folder = home && *home ? home : "/";
        }

        wallpaper_status.clear();
        wallpaper_picker_ = xfiles::explorer_mgr().open_picker(
            request,
            [this](bool accepted, const std::vector<std::string>& paths, int) {
                wallpaper_picker_ = nullptr;
                if (accepted && !paths.empty()) {
                    wallpaper_input.set_text(paths.front(), false);
                    wallpaper_status = "Wallpaper image selected. Press Apply to use it.";
                }
                if (host_window_ != None && wm().dpy) {
                    XRaiseWindow(wm().dpy, host_window_);
                    XSetInputFocus(wm().dpy, host_window_, RevertToParent, CurrentTime);
                    XFlush(wm().dpy);
                }
                redraw();
            });
        if (!wallpaper_picker_) {
            wallpaper_status = "Could not open the wallpaper file picker.";
        }
        redraw();
    }

    void apply_wallpaper() {
        auto& p=theme::preferences();
        const std::string path=sysutil::trim(wallpaper_input.text());
        std::string error;
        if(!appearance::apply_wallpaper(wm().dpy,wm().root,path,p.wallpaper_fit,&error)) {
            wallpaper_status=error; redraw(); return;
        }
        p.wallpaper_path=path;
        if(!theme::save()) wallpaper_status="Wallpaper applied, but preferences could not be saved.";
        else wallpaper_status="Wallpaper applied and saved.";
        redraw();
    }

    int hit_appearance(int x, int y) const {
        for (int i = 0; i < 4; ++i) if (r_mode[i].contains(x, y)) return 20 + i;
        for (int i = 0; i < 3; ++i) if (r_palette[i].contains(x, y)) return 30 + i;
        for (int i = 0; i < 5; ++i) if (r_accent_preset[i].contains(x, y)) return 40 + i;
        if (r_accent_default.contains(x, y)) return 45;
        if (r_accent_apply.contains(x, y)) return 46;
        if (r_auto_dark.contains(x, y)) return 47;
        if (r_reduced_motion.contains(x, y)) return 48;
        if (r_wallpaper_apply.contains(x,y)) return 49;
        if (r_wallpaper_browse.contains(x,y)) return 55;
        for(int i=0;i<5;i++) if(r_wallpaper_fit[i].contains(x,y)) return 50+i;
        return -1;
    }

    void draw_appearance_page(cairo_t* cr, int w) {
        fw::Cairo c(cr);
        const auto& t = theme::active_tokens();
        const auto& pref = theme::preferences();
        const int margin = 14;
        c.text(margin + 2, 64, "Color mode", 11.5 * t.text_scale, t.text_secondary, true);

        static const char* mode_labels[] = {"Dark", "Light", "Automatic", "High contrast"};
        static const theme::ColorMode modes[] = {
            theme::ColorMode::Dark, theme::ColorMode::Light,
            theme::ColorMode::Automatic, theme::ColorMode::HighContrast
        };
        const int mode_gap = 4;
        const int mode_w = (w - margin * 2 - mode_gap * 3) / 4;
        for (int i = 0; i < 4; ++i) {
            r_mode[i] = {margin + i * (mode_w + mode_gap), 74, mode_w, 36};
            bool selected = pref.mode == modes[i];
            bool hovered = hover_idx == 20 + i;
            c.fill_stroke_rounded_rect(r_mode[i].x, r_mode[i].y, r_mode[i].w, r_mode[i].h, 6,
                selected ? t.surface_selected : (hovered ? t.surface_hover : t.surface_card),
                selected ? t.accent : t.border, selected ? 1.5 : 1.0);
            c.text_centered(r_mode[i], mode_labels[i], 9.2 * t.text_scale,
                            selected ? t.accent : t.text_primary, selected);
        }

        c.text(margin + 2, 130, "Color palette", 11.5 * t.text_scale, t.text_secondary, true);
        static const char* palette_labels[] = {"Neutral", "Cool", "Warm"};
        static const theme::Palette palettes[] = {theme::Palette::Neutral, theme::Palette::Cool, theme::Palette::Warm};
        const int palette_gap = 6;
        const int palette_w = (w - margin * 2 - palette_gap * 2) / 3;
        for (int i = 0; i < 3; ++i) {
            r_palette[i] = {margin + i * (palette_w + palette_gap), 140, palette_w, 34};
            bool selected = pref.palette == palettes[i];
            bool hovered = hover_idx == 30 + i;
            c.fill_stroke_rounded_rect(r_palette[i].x, r_palette[i].y, r_palette[i].w, r_palette[i].h, 6,
                selected ? t.surface_selected : (hovered ? t.surface_hover : t.surface_card),
                selected ? t.accent : t.border, selected ? 1.5 : 1.0);
            c.text_centered(r_palette[i], palette_labels[i], 10.5 * t.text_scale,
                            selected ? t.accent : t.text_primary, selected);
        }

        c.text(margin + 2, 190, "Accent color", 11.5 * t.text_scale, t.text_secondary, true);
        static const ui::Color preset_colors[] = {
            ui::Color::hex(0x5B8DEF), ui::Color::hex(0x2FAFA1),
            ui::Color::hex(0x9476E8), ui::Color::hex(0xD28A58),
            ui::Color::hex(0xD36B83)
        };
        const int sw = 36, sh = 28, sg = 10;
        for (int i = 0; i < 5; ++i) {
            int x = margin + 4 + i * (sw + sg);
            r_accent_preset[i] = {x, 198, sw, sh};
            const bool selected = pref.custom_accent_enabled &&
                theme::color_hex(pref.custom_accent) == theme::color_hex(preset_colors[i]);
            c.fill_stroke_rounded_rect(x, 198, sw, sh, 6, preset_colors[i],
                selected ? t.text_primary : (hover_idx == 40 + i ? t.accent : t.border), selected ? 2.2 : 1.0);
            if (selected) c.stroke_rounded_rect(x + 3, 201, sw - 6, sh - 6, 4, 1.0, t.text_inverse);
        }
        r_accent_default = {margin + 4 + 5 * (sw + sg), 198, std::max(70, w - (margin + 4 + 5 * (sw + sg)) - margin), sh};
        c.fill_stroke_rounded_rect(r_accent_default.x, r_accent_default.y, r_accent_default.w, r_accent_default.h, 6,
            hover_idx == 45 ? t.surface_hover : t.surface_card,
            (!pref.custom_accent_enabled) ? t.accent : t.border,
            (!pref.custom_accent_enabled) ? 1.5 : 1.0);
        c.text_centered(r_accent_default, "Default", 10.0, t.text_primary, false);

        c.text(margin + 2, 244, "Custom accent (hex)", 10.5 * t.text_scale, t.text_muted, false);
        r_accent_input = {margin, 250, w - margin * 2 - 96, 32};
        r_accent_apply = {r_accent_input.x + r_accent_input.w + 8, 250, 96, 32};
        appearance_accent_input.set_rect(r_accent_input);
        appearance_accent_input.draw(cr);
        c.fill_stroke_rounded_rect(r_accent_apply.x, r_accent_apply.y, r_accent_apply.w, r_accent_apply.h, 6,
            hover_idx == 46 ? t.accent_hover : t.accent, t.border_focus, 1.0);
        c.text_centered(r_accent_apply, "Apply", 10.5, t.on_accent, true);

        r_auto_dark = {margin, 294, w - margin * 2, 36};
        c.fill_stroke_rounded_rect(r_auto_dark.x, r_auto_dark.y, r_auto_dark.w, r_auto_dark.h, 7,
            hover_idx == 47 ? t.surface_hover : t.surface_card, t.border, 1.0);
        c.text(r_auto_dark.x + 12, r_auto_dark.y + 15, "Automatic mode", 10.8 * t.text_scale, t.text_primary, true);
        c.text(r_auto_dark.x + 12, r_auto_dark.y + 28, "Current preference: " + std::string(pref.automatic_dark ? "Dark" : "Light"),
               9.2 * t.text_scale, t.text_muted, false);
        ui::Rect auto_btn{r_auto_dark.x + r_auto_dark.w - 112, r_auto_dark.y + 5, 100, 26};
        c.fill_rounded_rect(auto_btn.x, auto_btn.y, auto_btn.w, auto_btn.h, 5,
            pref.mode == theme::ColorMode::Automatic ? t.accent_subtle : t.surface_sunken);
        c.text_centered(auto_btn, pref.automatic_dark ? "Use Light" : "Use Dark", 9.5,
                        pref.mode == theme::ColorMode::Automatic ? t.accent : t.text_muted,
                        pref.mode == theme::ColorMode::Automatic);

        r_reduced_motion = {margin, 338, w - margin * 2, 42};
        c.fill_stroke_rounded_rect(r_reduced_motion.x, r_reduced_motion.y, r_reduced_motion.w, r_reduced_motion.h, 7,
            hover_idx == 48 ? t.surface_hover : t.surface_card, t.border, 1.0);
        c.text(r_reduced_motion.x + 12, r_reduced_motion.y + 17, "Reduced motion", 10.8 * t.text_scale, t.text_primary, true);
        c.text(r_reduced_motion.x + 12, r_reduced_motion.y + 31, "Disable non-essential UI animations", 9.0 * t.text_scale, t.text_muted);
        ui::Rect motion_pill{r_reduced_motion.x + r_reduced_motion.w - 58, r_reduced_motion.y + 10, 44, 22};
        c.fill_rounded_rect(motion_pill.x, motion_pill.y, motion_pill.w, motion_pill.h, 11,
                            pref.reduced_motion ? t.accent : t.surface_hover);
        c.fill_circle(pref.reduced_motion ? motion_pill.x + 32 : motion_pill.x + 12,
                      motion_pill.y + 11, 8, pref.reduced_motion ? t.on_accent : t.text_secondary);

        r_appearance_preview = {margin, 394, w - margin * 2, 38};
        c.fill_stroke_rounded_rect(r_appearance_preview.x, r_appearance_preview.y,
            r_appearance_preview.w, r_appearance_preview.h, 7, t.surface_card, t.border, 1.0);
        c.text(r_appearance_preview.x + 12, r_appearance_preview.y + 16,
               "Live preview", 10.5 * t.text_scale, t.text_primary, true);
        c.text(r_appearance_preview.x + 12, r_appearance_preview.y + 29,
               "Accent, surfaces and text update immediately", 9.0 * t.text_scale, t.text_muted);
        ui::Rect preview_chip{r_appearance_preview.x + r_appearance_preview.w - 78,
                              r_appearance_preview.y + 7, 64, 24};
        c.fill_rounded_rect(preview_chip.x, preview_chip.y, preview_chip.w, preview_chip.h, 6, t.accent);
        c.text_centered(preview_chip, "Active", 9.5, t.on_accent, true);

        c.text(margin+2,454,"Wallpaper image path",10.0*t.text_scale,t.text_secondary,true);

        // Reserve dedicated space for Browse and Apply; the path entry no longer
        // extends underneath either button.
        const int wallpaper_row_y = 462;
        const int browse_w = 70;
        const int apply_w = 74;
        const int row_gap = 8;
        const int input_w = std::max(120, w - margin * 2 - browse_w - apply_w - row_gap * 2);
        wallpaper_input.set_rect({margin, wallpaper_row_y, input_w, 28});
        wallpaper_input.draw(cr);

        r_wallpaper_browse = {margin + input_w + row_gap, wallpaper_row_y, browse_w, 28};
        c.fill_stroke_rounded_rect(r_wallpaper_browse.x, r_wallpaper_browse.y,
            r_wallpaper_browse.w, r_wallpaper_browse.h, 6,
            hover_idx==55?t.surface_hover:t.surface_card,
            hover_idx==55?t.accent:t.border, 1.0);
        c.text_centered(r_wallpaper_browse, "Browse…", 9.2, t.text_primary, hover_idx==55);

        r_wallpaper_apply = {r_wallpaper_browse.x + browse_w + row_gap, wallpaper_row_y, apply_w, 28};
        c.fill_stroke_rounded_rect(r_wallpaper_apply.x,r_wallpaper_apply.y,r_wallpaper_apply.w,r_wallpaper_apply.h,6,
            hover_idx==49?t.accent_hover:t.accent,t.border_focus,1);
        c.text_centered(r_wallpaper_apply,"Apply",9.5,t.on_accent,true);

        static const char* fit_labels[]={"Fill","Fit","Stretch","Center","Tile"};
        int gap=4, chip=(w-margin*2-gap*4)/5;
        for(int i=0;i<5;i++) {
            // Moved down 15px from the previous y=480 placement to clear the path row.
            r_wallpaper_fit[i]={margin+i*(chip+gap),495,chip,24};
            const char* value=i==0?"fill":i==1?"fit":i==2?"stretch":i==3?"center":"tile";
            bool selected=pref.wallpaper_fit==value;
            c.fill_stroke_rounded_rect(r_wallpaper_fit[i].x,r_wallpaper_fit[i].y,r_wallpaper_fit[i].w,r_wallpaper_fit[i].h,5,
                selected?t.surface_selected:t.surface_card,selected?t.accent:t.border,selected?1.3:1);
            c.text_centered(r_wallpaper_fit[i],fit_labels[i],8.5,selected?t.accent:t.text_secondary,selected);
        }
        if(!wallpaper_status.empty()) c.text(margin+2,532,wallpaper_status,8.5,t.text_muted);
        c.text(margin+2,548,"PNG/JPEG/WebP supported; SVG needs librsvg. GTK/Qt may need a restart.",8.2,t.text_muted);
    }

    void draw_main_page(cairo_t* cr, int w) {
        fw::Cairo c(cr);
        auto draw_card = [&](const ui::Rect& r, bool hov, const char* title, const std::string& sub, int icon_kind) {
            const auto& t = theme::active_tokens();
            c.fill_stroke_rounded_rect(r.x, r.y, r.w, r.h, t.radius_medium,
                                       hov ? t.surface_hover : t.surface_card,
                                       t.border, 1.0);

            double ix = r.x + 16, iy = r.y + 10;
            if (icon_kind == 0) {
                c.stroke_rounded_rect(ix, iy, 28, 26, 4, 1.4, theme::border_inactive);
                c.fill_rect(ix + 3, iy + 18, 22, 5, theme::accent);
            } else if (icon_kind == 1) {
                c.stroke_circle(ix + 14, iy + 13, 12, 1.6, theme::accent);
                c.line(ix + 14, iy + 13, ix + 14, iy + 6, 1.6, theme::accent);
                c.line(ix + 14, iy + 13, ix + 20, iy + 13, 1.6, theme::accent);
            } else if (icon_kind == 2) {
                c.stroke_rounded_rect(ix, iy + 3, 28, 20, 4, 1.5, theme::accent);
                c.fill_rect(ix + 4, iy + 8, 5, 4, theme::text_active);
                c.fill_rect(ix + 11, iy + 8, 5, 4, theme::text_active);
                c.fill_rect(ix + 18, iy + 8, 6, 4, theme::text_active);
                c.fill_rect(ix + 6, iy + 15, 16, 4, theme::text_inactive);
            } else {
                c.stroke_rounded_rect(ix + 5, iy + 4, 18, 18, 3, 1.5, theme::accent);
                c.fill_rect(ix + 10, iy + 9, 8, 8, theme::accent, 0.75);
                for (int p = 0; p < 3; p++) {
                    double o = iy + 7 + p * 6;
                    c.line(ix + 1, o, ix + 5, o, 1.4, theme::text_inactive);
                    c.line(ix + 23, o, ix + 27, o, 1.4, theme::text_inactive);
                }
            }
            cairo_save(cr);
            cairo_rectangle(cr, ix + 38, r.y + 3, std::max(0, r.w - 54), std::max(0, r.h - 6));
            cairo_clip(cr);
            c.text(ix + 40, r.y + 21, title, 13.0, theme::text_active, true);
            c.text(ix + 40, r.y + 37, sub, 11.2, theme::text_inactive, false);
            cairo_restore(cr);
        };

        r_appearance_item = {14, 54, w - 28, 46};
        r_taskbar_item   = {14, 104, w - 28, 46};
        r_time_item      = {14, 154, w - 28, 46};
        r_shortcuts_item = {14, 204, w - 28, 46};
        r_devices_item   = {14, 254, w - 28, 46};
        r_graphics_item  = {14, 304, w - 28, 46};
        r_network_item   = {14, 354, w - 28, 46};
        r_remote_item    = {14, 404, w - 28, 46};
        const auto& appearance = theme::preferences();
        const char* mode_label = appearance.mode == theme::ColorMode::Dark ? "Dark" :
                                 appearance.mode == theme::ColorMode::Light ? "Light" :
                                 appearance.mode == theme::ColorMode::Automatic ? "Automatic" : "High contrast";
        const char* palette_label = appearance.palette == theme::Palette::Cool ? "Cool" :
                                    appearance.palette == theme::Palette::Warm ? "Warm" : "Neutral";
        draw_card(r_appearance_item, hover_idx == 1, "Appearance",
                  std::string(mode_label) + "  \xE2\x80\xA2  " + palette_label + " palette", 3);
        draw_card(r_taskbar_item, hover_idx == 2, "Taskbar Settings",
                  std::string(current_side == TaskbarSide::Bottom ? "Bottom" : "Top") +
                  "  \xE2\x80\xA2  " + std::to_string(full_height) + "px / " +
                  std::to_string(mini_height) + "px", 0);
        draw_card(r_time_item, hover_idx == 4, "Time, Region & Language",
                  read_cur_timezone() + "  \xE2\x80\xA2  " + read_cur_locale() + "  \xE2\x80\xA2  " + lang::active_language(), 1);
        draw_card(r_shortcuts_item, hover_idx == 6, "Shortcuts & Keys",
                  "Keyboard, media keys & mouse buttons", 2);
        draw_card(r_devices_item, hover_idx == 7, "Devices & Drivers",
                  "Detect hardware, drivers & updates", 3);
        draw_card(r_graphics_item, hover_idx == 10, "Graphics & GPU",
                  "Default app GPU policy & per-app overrides", 3);
        draw_card(r_network_item, hover_idx == 8, "Network & Internet",
                  "VPN profiles: L2TP/IPsec, OpenVPN, WireGuard & more", 2);
        draw_card(r_remote_item, hover_idx == 9, "Remote Desktop",
                  "Save and launch RDP / VNC connections", 0);
    }

    void draw_taskbar_page(cairo_t* cr, int w) {
        fw::Cairo c(cr);
        c.text(16, 74, "Taskbar position on screen:", 12.5, theme::text_inactive, false);

        int card_w = (w - 44) / 2;
        r_opt_bottom = {16, 90, card_w, 92};
        r_opt_top    = {28 + card_w, 90, card_w, 92};

        auto draw_card = [&](const ui::Rect& r, const char* label, bool top_bar, bool active, bool hov) {
            c.fill_stroke_rounded_rect(r.x, r.y, r.w, r.h, 8,
                                       active ? theme::title_active : (hov ? theme::active_tokens().surface_hover : theme::active_tokens().surface_base),
                                       active ? theme::accent : theme::border_inactive,
                                       active ? 1.6 : 1.0);

            int mx = r.x + (r.w - 64) / 2, my = r.y + 14;
            c.fill_stroke_rounded_rect(mx, my, 64, 42, 4,
                                       theme::active_tokens().surface_sunken, theme::border_inactive, 1.0);
            c.fill_rect(mx + 2, top_bar ? my + 2 : my + 33, 60, 7,
                        active ? theme::accent : theme::text_inactive);

            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                                   active ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 12.5);
            cairo_text_extents_t te;
            cairo_text_extents(cr, label, &te);
            c.set_color(active ? theme::text_active : theme::text_inactive);
            c.show_text(r.x + (r.w - te.width) / 2.0, r.y + 76, label);
        };

        draw_card(r_opt_bottom, "Bottom", false, current_side == TaskbarSide::Bottom, hover_idx == 2);
        draw_card(r_opt_top,    "Top",    true,  current_side == TaskbarSide::Top,    hover_idx == 3);

        c.text(16, 206, "Taskbar height (pixels):", 12.5, theme::text_inactive, false);

        auto draw_height_row = [&](ui::Rect& row_r, ui::Rect& minus_r, ui::Rect& val_r, ui::Rect& plus_r,
                                   int y, const char* title, const char* sub, int val_px,
                                   int hm, int hv, int hp) {
            row_r = {16, y, w - 32, 60};
            c.fill_stroke_rounded_rect(row_r.x, row_r.y, row_r.w, row_r.h, 8,
                                       theme::active_tokens().surface_card, theme::border_inactive, 1.0);
            c.text(row_r.x + 12, row_r.y + 24, title, 12.5, theme::text_active, true);
            c.text(row_r.x + 12, row_r.y + 42, sub, 10.5, theme::text_inactive, false);

            int sx = row_r.x + row_r.w - 130;
            int sy = row_r.y + 16;
            minus_r = {sx,      sy, 28, 28};
            val_r   = {sx + 32, sy, 56, 28};
            plus_r  = {sx + 92, sy, 28, 28};

            auto draw_step_btn = [&](const ui::Rect& br, const char* sym, bool hov) {
                c.fill_rounded_rect(br.x, br.y, br.w, br.h, 6,
                                    hov ? theme::btn_neutral : theme::active_tokens().surface_hover);
                c.text_centered(br, sym, 14.0, hov ? theme::accent : theme::text_active, true, -0.5);
            };
            draw_step_btn(minus_r, "-", hover_idx == hm);
            draw_step_btn(plus_r,  "+", hover_idx == hp);

            c.fill_stroke_rounded_rect(val_r.x, val_r.y, val_r.w, val_r.h, 6,
                                       theme::active_tokens().surface_sunken,
                                       hover_idx == hv ? theme::accent : theme::border_inactive, 1.0);
            c.text_centered(val_r, std::to_string(val_px) + " px", 11.5, theme::text_active, true);
        };

        draw_height_row(r_fh_row, r_fh_minus, r_fh_val, r_fh_plus, 218,
                        "Full height", "26 - 80 px  (scales app icons)",
                        full_height, 70, 75, 71);
        draw_height_row(r_mh_row, r_mh_minus, r_mh_val, r_mh_plus, 288,
                        "Minimized height", "6 - 36 px  (collapsed bar)",
                        mini_height, 72, 76, 73);

        r_h_reset = {16, 362, 132, 28};
        draw_btn(cr, r_h_reset, "Reset Defaults", false, hover_idx == 74);
    }

    void draw_time_region_page(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        c.fill_stroke_rounded_rect(14, 54, w - 28, 62, 8, theme::active_tokens().surface_card, theme::border_inactive, 1.0);

        time_t now_t = time(nullptr);
        tm lt; localtime_r(&now_t, &lt);
        double ah = (tr_tab == TrTab::Manual) ? clock_h_anim.v : ((lt.tm_hour % 12) + lt.tm_min / 60.0);
        double am = (tr_tab == TrTab::Manual) ? clock_m_anim.v : (double)lt.tm_min;
        double as = (tr_tab == TrTab::Manual) ? clock_s_anim.v : (double)lt.tm_sec;

        double cx = 48, cy = 85, crd = 21;
        c.fill_circle(cx, cy, crd, theme::active_tokens().surface_sunken);
        c.stroke_circle(cx, cy, crd, 1.4, theme::accent, 0.55);
        auto hand = [&](double ang, double len, double lw, const ui::Color& col) {
            c.line(cx, cy, cx + std::sin(ang) * len, cy - std::cos(ang) * len,
                   lw, col, 1.0, CAIRO_LINE_CAP_ROUND);
        };
        hand(ah * M_PI / 6.0, crd * 0.52, 2.2, theme::text_active);
        hand(am * M_PI / 30.0, crd * 0.74, 1.6, theme::text_active);
        hand(as * M_PI / 30.0, crd * 0.82, 1.1, theme::accent);

        char tbuf[32], dbuf[48];
        if (tr_tab == TrTab::Manual) {
            snprintf(tbuf, sizeof tbuf, "%02d:%02d:%02d", man_h, man_m, man_s);
            snprintf(dbuf, sizeof dbuf, "%04d-%02d-%02d", man_yr, man_mon, man_day);
        } else {
            snprintf(tbuf, sizeof tbuf, "%02d:%02d:%02d", lt.tm_hour, lt.tm_min, lt.tm_sec);
            strftime(dbuf, sizeof dbuf, "%a, %Y-%m-%d", &lt);
        }
        c.text(82, 79, tbuf, 17.5, theme::text_active, true);
        std::string date_label = dbuf;
        if (tr_tab == TrTab::Manual) date_label += "  (" + lang::translate("Manual Preview") + ")";
        c.text(82, 95, date_label, 11.0, theme::text_inactive, false);
        c.text(82, 109, cur_tz + "  \xE2\x80\xA2  " + cur_locale, 11.0, theme::accent, false);

        if (tr_busy) {
            c.stroke_arc(w - 32, 76, 7, spinner_angle, spinner_angle + 4.2, 2.0, theme::accent);
        }

        int tw = (w - 28) / 4;
        c.fill_rounded_rect(14, 124, w - 28, 30, 7, theme::active_tokens().surface_taskbar);

        double pill_x = 16 + tab_anim.v * tw;
        c.fill_rounded_rect(pill_x, 126, tw - 4, 26, 5, theme::title_active);
        c.fill_rect(pill_x + 12, 150, tw - 28, 2, theme::accent);

        const char* tnames[4] = {"Sync & NTP", "Manual", "Region", "Language"};
        for (int i = 0; i < 4; i++) {
            r_tabs[i] = {14 + i * tw, 124, tw, 30};
            const std::string shown = lang::translate(tnames[i]);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                                   (int)tr_tab == i ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 10.5);
            cairo_text_extents_t te; cairo_text_extents(cr, shown.c_str(), &te);
            c.set_color(((int)tr_tab == i || hover_idx == 10 + i) ? theme::text_active : theme::text_inactive);
            c.show_text_raw(r_tabs[i].x + (tw - te.width) / 2.0, 143, shown);
        }

        if (tr_tab == TrTab::Sync) draw_tr_sync(cr, w);
        else if (tr_tab == TrTab::Manual) draw_tr_manual(cr, w);
        else if (tr_tab == TrTab::Region) draw_tr_region(cr, w, h);
        else draw_language_page(cr, w, h);

        c.fill_rounded_rect(14, h - 36, w - 28, 26, 5, theme::active_tokens().surface_taskbar);
        cairo_save(cr);
        cairo_rectangle(cr, 20, h - 36, w - 40, 26);
        cairo_clip(cr);
        c.text(22, h - 19, tr_status, 11.0, tr_busy ? theme::accent : theme::text_inactive, false);
        cairo_restore(cr);
    }

    void draw_btn(cairo_t* cr, const ui::Rect& r, const char* lbl, bool primary, bool hov) {
        fw::Cairo c(cr);
        ui::Color bg = primary ? (hov ? theme::active_tokens().accent_hover : theme::accent)
                               : (hov ? theme::btn_neutral : theme::active_tokens().surface_hover);
        c.fill_rounded_rect(r.x, r.y, r.w, r.h, 6, bg);
        const std::string shown = lang::translate(lbl ? lbl : "");
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.5);
        cairo_text_extents_t te; cairo_text_extents(cr, shown.c_str(), &te);
        c.set_color(primary ? theme::active_tokens().on_accent : theme::text_active);
        c.show_text_raw(r.x + (r.w - te.width) / 2.0, r.y + (r.h + te.height) / 2.0 - 1, shown);
    }

    void draw_tr_sync(cairo_t* cr, int w) {
        fw::Cairo c(cr);
        c.fill_stroke_rounded_rect(14, 164, w - 28, 46, 8, theme::active_tokens().surface_card, theme::border_inactive, 1.0);

        c.text(24, 184, "Automatic NTP Sync", 12.5, theme::text_active, true);
        c.text(24, 200, ntp_enabled ? (ntp_synced ? "Active & synchronized" : "Enabled") : "Disabled (manual)",
               10.5, ntp_synced ? theme::active_tokens().success : theme::text_inactive, false);

        r_ntp_toggle = {w - 68, 176, 44, 22};
        c.fill_rounded_rect(r_ntp_toggle.x, r_ntp_toggle.y, r_ntp_toggle.w, r_ntp_toggle.h, 11,
                            ui::mix(theme::btn_neutral, theme::accent, ntp_toggle_anim.v));
        c.fill_circle(r_ntp_toggle.x + 11 + ntp_toggle_anim.v * 22.0, r_ntp_toggle.y + 11, 8, theme::text_active);

        c.fill_stroke_rounded_rect(14, 218, w - 28, 138, 8, theme::active_tokens().surface_card, theme::border_inactive, 1.0);
        c.text(24, 238, "NTP Time Server", 12.0, theme::text_active, true);

        ntp_input.set_rect({24, 246, w - 48, 30});
        ntp_input.draw(cr);

        const char* clbls[4] = {"pool.ntp", "google", "cloudflare", "nist"};
        int cx = 24, cw = (w - 48 - 18) / 4;
        for (int i = 0; i < 4; i++) {
            r_chips[i] = {cx, 284, cw, 22};
            c.fill_rounded_rect(r_chips[i].x, r_chips[i].y, r_chips[i].w, r_chips[i].h, 5,
                                hover_idx == 23 + i ? theme::title_active : theme::active_tokens().surface_sunken);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 10.5);
            cairo_text_extents_t te; cairo_text_extents(cr, clbls[i], &te);
            c.set_color(hover_idx == 23 + i ? theme::text_active : theme::text_inactive);
            c.show_text(r_chips[i].x + (cw - te.width) / 2.0, r_chips[i].y + 15, clbls[i]);
            cx += cw + 6;
        }

        int bw = (w - 48 - 8) / 2;
        r_ntp_apply = {24, 315, bw, 30};
        r_ntp_sync  = {24 + bw + 8, 315, bw, 30};
        draw_btn(cr, r_ntp_apply, "Apply Server", false, hover_idx == 21);
        draw_btn(cr, r_ntp_sync,  "Sync Now",     true,  hover_idx == 22);
    }

    void draw_tr_manual(cairo_t* cr, int w) {
        fw::Cairo c(cr);
        c.fill_stroke_rounded_rect(14, 164, w - 28, 266, 8, theme::active_tokens().surface_card, theme::border_inactive, 1.0);

        auto draw_stepper = [&](int idx, int x, int y, int bw, const std::string& val, const char* cap) {
            r_man_plus[idx]  = {x, y, bw, 22};
            r_man_box[idx]   = {x, y + 24, bw, 32};
            r_man_minus[idx] = {x, y + 58, bw, 22};

            auto arrow_btn = [&](const ui::Rect& r, bool up, bool hov) {
                c.fill_rounded_rect(r.x, r.y, r.w, r.h, 5, hov ? theme::btn_neutral : theme::active_tokens().surface_elevated);
                double mx = r.x + r.w / 2.0, my = r.y + r.h / 2.0, dir = up ? -1.0 : 1.0;
                cairo_new_path(cr);
                cairo_move_to(cr, mx - 5, my - dir * 2.5);
                cairo_line_to(cr, mx, my + dir * 2.5);
                cairo_line_to(cr, mx + 5, my - dir * 2.5);
                c.set_color(hov ? theme::accent : theme::text_active);
                cairo_set_line_width(cr, 1.6);
                cairo_stroke(cr);
            };
            arrow_btn(r_man_plus[idx],  true,  hover_idx == 30 + idx);
            arrow_btn(r_man_minus[idx], false, hover_idx == 40 + idx);

            c.fill_rounded_rect(r_man_box[idx].x, r_man_box[idx].y, bw, 32, 5, theme::active_tokens().surface_sunken);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 15.0);
            cairo_text_extents_t te; cairo_text_extents(cr, val.c_str(), &te);
            c.set_color(theme::text_active);
            c.show_text(x + (bw - te.width) / 2.0, r_man_box[idx].y + 21, val);

            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 9.5);
            const std::string shown_cap = lang::translate(cap ? cap : "");
            cairo_text_extents(cr, shown_cap.c_str(), &te);
            c.set_color(theme::text_inactive);
            c.show_text_raw(x + (bw - te.width) / 2.0, y + 92, shown_cap);
        };

        auto fmt2 = [](int v) { char b[8]; snprintf(b, sizeof b, "%02d", v); return std::string(b); };
        int sx = (w - (3 * 80 + 2 * 18)) / 2;
        draw_stepper(0, sx,       174, 80, fmt2(man_h), "HOUR");
        draw_stepper(1, sx + 98,  174, 80, fmt2(man_m), "MIN");
        draw_stepper(2, sx + 196, 174, 80, fmt2(man_s), "SEC");

        draw_stepper(3, sx,       278, 92, std::to_string(man_yr), "YEAR");
        draw_stepper(4, sx + 106, 278, 78, fmt2(man_mon), "MONTH");
        draw_stepper(5, sx + 198, 278, 78, fmt2(man_day), "DAY");

        int bw = (w - 48 - 8) / 2;
        r_man_now   = {24, 388, bw, 30};
        r_man_apply = {24 + bw + 8, 388, bw, 30};
        draw_btn(cr, r_man_now,   "Load Current",      false, hover_idx == 50);
        draw_btn(cr, r_man_apply, "Apply Date & Time", true,  hover_idx == 51);
    }

    void draw_language_page(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        c.text(22, 183, "Choose the language used by Xlight.", 12.0, theme::text_active, true);
        c.text(22, 202, std::string("Current language: ") + lang::active_language(),
               10.5, theme::text_inactive, false);

        r_language_list = {14, 214, w - 28, std::max(74, h - 270)};
        c.fill_stroke_rounded_rect(r_language_list.x, r_language_list.y,
                                   r_language_list.w, r_language_list.h, 7,
                                   theme::active_tokens().surface_sunken, theme::border_inactive, 1.0);
        cairo_save(cr);
        cairo_rectangle(cr, r_language_list.x + 2, r_language_list.y + 2,
                        r_language_list.w - 4, r_language_list.h - 4);
        cairo_clip(cr);

        if (language_items.empty()) {
            c.text(r_language_list.x + 14, r_language_list.y + 28,
                   "No languages are installed in the language database.",
                   10.5, theme::text_inactive, false);
        } else {
            for (int i = 0; i < (int)language_items.size(); ++i) {
                const auto& item = language_items[(size_t)i];
                int ry = r_language_list.y + i * 42 - language_scroll;
                if (ry + 42 < r_language_list.y || ry > r_language_list.y + r_language_list.h) continue;
                const bool active = item.code == lang::active_language();
                const bool hovered = hover_idx == 200 + i;
                if (active || hovered) {
                    c.fill_rounded_rect(r_language_list.x + 4, ry + 3,
                                        r_language_list.w - 14, 36, 5,
                                        active ? theme::active_tokens().surface_selected : theme::title_active);
                }
                if (active) c.fill_circle(r_language_list.x + 16, ry + 21, 3.5, theme::accent);
                const std::string label = item.name + "  —  " + item.native_name;
                c.text(r_language_list.x + 28, ry + 18, label, 11.5,
                       active ? theme::text_active : theme::active_tokens().text_secondary, active);
                c.text(r_language_list.x + 28, ry + 32, item.code, 9.5,
                       theme::text_inactive, false);
            }
            const int total_h = (int)language_items.size() * 42;
            if (total_h > r_language_list.h) {
                const double ratio = (double)r_language_list.h / total_h;
                const double thumb_h = std::max(20.0, r_language_list.h * ratio);
                const double max_scroll = total_h - r_language_list.h;
                const double thumb_y = r_language_list.y +
                    (r_language_list.h - thumb_h) * ((double)language_scroll / max_scroll);
                c.fill_rounded_rect(r_language_list.x + r_language_list.w - 6,
                                    thumb_y + 2, 3.5, thumb_h - 4, 2, theme::btn_neutral);
            }
        }
        cairo_restore(cr);
    }

    void draw_tr_region(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        int sw = (w - 28) / 2;
        c.fill_rounded_rect(14, 162, w - 28, 26, 6, theme::active_tokens().surface_taskbar);
        c.fill_rounded_rect(16 + reg_mode_anim.v * sw, 164, sw - 4, 22, 5, theme::title_active);

        r_reg_tz  = {14, 162, sw, 26};
        r_reg_loc = {14 + sw, 162, sw, 26};
        auto draw_sub = [&](const ui::Rect& r, const char* txt, bool active, bool hov) {
            const std::string shown = lang::translate(txt ? txt : "");
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                                   active ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 11.5);
            cairo_text_extents_t te; cairo_text_extents(cr, shown.c_str(), &te);
            c.set_color((active || hov) ? theme::text_active : theme::text_inactive);
            c.show_text_raw(r.x + (r.w - te.width) / 2.0, r.y + 17, shown);
        };
        draw_sub(r_reg_tz,  "Timezone",        !reg_is_locale, hover_idx == 60);
        draw_sub(r_reg_loc, "Region / Locale",  reg_is_locale, hover_idx == 61);

        region_search.set_rect({14, 194, w - 28, 30});
        region_search.draw(cr);

        r_reg_list = {14, 230, w - 28, std::max(60, h - 274)};
        c.fill_stroke_rounded_rect(r_reg_list.x, r_reg_list.y, r_reg_list.w, r_reg_list.h, 7,
                                   theme::active_tokens().surface_sunken, theme::border_inactive, 1.0);

        cairo_save(cr);
        cairo_rectangle(cr, r_reg_list.x + 2, r_reg_list.y + 2, r_reg_list.w - 4, r_reg_list.h - 4);
        cairo_clip(cr);

        const std::string& active_val = reg_is_locale ? cur_locale : cur_tz;
        for (int i = 0; i < (int)filtered_items.size(); i++) {
            int ry = r_reg_list.y + i * 30 - reg_scroll;
            if (ry + 30 < r_reg_list.y || ry > r_reg_list.y + r_reg_list.h) continue;
            bool is_cur = (filtered_items[(size_t)i] == active_val);
            bool hov = (hover_idx == 100 + i);
            if (is_cur || hov) {
                c.fill_rounded_rect(r_reg_list.x + 4, ry + 2, r_reg_list.w - 14, 26, 5,
                                    is_cur ? theme::active_tokens().surface_selected : theme::title_active);
            }
            if (is_cur) {
                c.fill_circle(r_reg_list.x + 15, ry + 15, 3.5, theme::accent);
            }
            c.text(r_reg_list.x + 26, ry + 19, filtered_items[(size_t)i], 11.5,
                   is_cur ? theme::text_active : theme::active_tokens().text_secondary, is_cur);
        }
        int total_h = (int)filtered_items.size() * 30;
        if (total_h > r_reg_list.h) {
            double ratio = (double)r_reg_list.h / total_h;
            double th = std::max(20.0, r_reg_list.h * ratio);
            double ty = r_reg_list.y + (r_reg_list.h - th) * ((double)reg_scroll / (total_h - r_reg_list.h));
            c.fill_rounded_rect(r_reg_list.x + r_reg_list.w - 6, ty + 2, 3.5, th - 4, 2, theme::btn_neutral);
        }
        cairo_restore(cr);
    }
};
