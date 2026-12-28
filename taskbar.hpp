// taskbar.hpp - Windows-style centered taskbar with balanced left/right app lists,
// pinned JSON persistence, drag reordering, tooltips, collapsed 18px mode, and popup orchestration.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <limits.h>
#include <memory>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "popup_bluetooth.hpp"
#include "popup_lang.hpp"
#include "popup_network.hpp"
#include "popup_task_item.hpp"
#include "popup_volume.hpp"
#include "settings_ui.hpp"
#include "start_menu.hpp"
#include "settings_app.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class Taskbar : public anim::Tickable {
public:
    static constexpr int DEFAULT_FULL_H = 44;
    static constexpr int DEFAULT_MINI_H = 18;
    static constexpr int MIN_FULL_H = 26, MAX_FULL_H = 80;
    static constexpr int MIN_MINI_H = 6,  MAX_MINI_H = 36;

    struct TaskItem {
        bool pinned = false;
        Frame* frame = nullptr;
        std::string title;
        std::string wm_class;
        std::string exec;
        std::string icon_name;
        cairo_surface_t* icon = nullptr;
        cairo_surface_t* win_icon = nullptr;
        ui::Rect r{};
        bool truncated = false;
    };

private:
    Window win = 0;
    std::unique_ptr<ui::Canvas> cv;
    TaskbarSide side = TaskbarSide::Bottom;
    bool collapsed = false;
    int full_h = DEFAULT_FULL_H;
    int mini_h = DEFAULT_MINI_H;

    std::vector<TaskItem> left_items;
    std::vector<TaskItem> right_items;

    // Popups
    StartMenuPopup start_menu;
    SettingsApp settings_app;
    VolumePopup    vol_popup;
    LangPopup      lang_popup;
    NetworkPopup   net_popup;
    BluetoothPopup bt_popup;
    TaskItemPopup  item_popup;

    // Clipboard selection cache owned by taskbar window
    std::string clipboard_text;

    // Center group rects inside taskbar
    ui::Rect r_vol{}, r_lang{}, r_start{}, r_collapse{}, r_net{}, r_bt{};
    ui::Rect r_mini_expand{};
    int hover_ctrl = -1; // 0:vol 1:lang 2:start 3:collapse 4:net 5:bt 6:mini_expand

    // App item interaction / drag / tooltip
    int hover_side = -1; // 0:left 1:right
    int hover_idx = -1;

    bool dragging = false;
    bool drag_moved = false;
    int drag_side = -1;
    int drag_idx = -1;
    int drag_start_x = 0;
    int drag_cur_x = 0;
    int drag_offset_x = 0;

    // Tooltip window
    Window tip_win = 0;
    std::unique_ptr<ui::Canvas> tip_cv;
    std::string tip_text;

    // Clock & battery cache
    std::string time_str = "00:00";
    std::string batt_str = "AC";
    int batt_pct = -1;
    bool batt_charging = false;

public:
    ~Taskbar() override {
        ui::ctx().sched.remove(this);
        item_popup.close();
        hide_tooltip();
        free_item_icons(left_items);
        free_item_icons(right_items);
        cv.reset();
        if (win) { XDestroyWindow(wm().dpy, win); win = 0; }
    }

    int height() const { return collapsed ? mini_h : full_h; }
    int full_height() const { return full_h; }
    int mini_height() const { return mini_h; }
    int app_icon_sz() const { return std::clamp((int)std::lround(full_h * 0.54), 14, 48); }
    int pin_width() const { return std::clamp(full_h - 4, 26, 58); }
    TaskbarSide get_side() const { return side; }
    bool is_collapsed() const { return collapsed; }
    Window window() const { return win; }

    // Dismiss Settings before any shortcut/taskbar/WM handler can consume an
    // outside click. The event itself remains untouched for normal dispatch.
    void dismiss_settings_on_outside_click(const XEvent& ev) {
        settings_app.dismiss_if_outside(ev);
    }

    void append_pollfds(std::vector<pollfd>& pfds) const { net_popup.append_pollfds(pfds); }
    void handle_async_poll() { net_popup.handle_poll(); }
    void tick_async() { net_popup.tick(); }
    int async_timeout_ms() const { return net_popup.timeout_ms(); }

    ui::Rect current_rect() const {
        int h = height();
        int y = (side == TaskbarSide::Bottom) ? (wm().scr_h - h) : 0;
        return {0, y, wm().scr_w, h};
    }

    void init() {
        load_config();
        update_clock_battery();

        start_menu.set_side(side);
        start_menu.set_heights(full_h, mini_h);
        start_menu.on_side_changed = [this](TaskbarSide s) {
            side = s;
            save_config();
            reposition();
            if (wm().update_workarea) wm().update_workarea();
            int ay = (side == TaskbarSide::Bottom) ? (wm().scr_h - height()) : height();
            start_menu.reposition_at(wm().scr_w / 2, ay, side);
        };
        start_menu.on_heights_changed = [this](int fh, int mh) {
            int nfh = std::clamp(fh, MIN_FULL_H, MAX_FULL_H);
            int nmh = std::clamp(mh, MIN_MINI_H, MAX_MINI_H);
            int old_sz = app_icon_sz();
            full_h = nfh;
            mini_h = nmh;
            if (app_icon_sz() != old_sz) reload_icons();
            save_config();
            reposition();
            if (wm().update_workarea) wm().update_workarea();
            int ay = (side == TaskbarSide::Bottom) ? (wm().scr_h - height()) : height();
            start_menu.reposition_at(wm().scr_w / 2, ay, side);
        };
        start_menu.on_time_changed = [this]() {
            tzset();
            update_clock_battery();
            if (cv) cv->invalidate_all();
        };
        settings_app.on_side_changed = [this](TaskbarSide s) {
            side=s; save_config(); reposition(); if(wm().update_workarea) wm().update_workarea();
        };
        settings_app.on_heights_changed = [this](int fh,int mh) {
            int old=app_icon_sz(); full_h=std::clamp(fh,MIN_FULL_H,MAX_FULL_H); mini_h=std::clamp(mh,MIN_MINI_H,MAX_MINI_H);
            if (old != app_icon_sz()) reload_icons();
            save_config(); reposition();
            if (wm().update_workarea) wm().update_workarea();
        };
        settings_app.on_time_changed = [this]() { tzset(); update_clock_battery(); invalidate(); };
        start_menu.on_open_settings = [this]() {
            wm().close_popup(&start_menu);
            settings_app.set_taskbar_state(side,full_h,mini_h);
            settings_app.open(2);
        };
        vol_popup.refresh_state();
        vol_popup.on_state_changed = [this]() { if (cv) cv->invalidate_all(); };
        lang_popup.on_layout_changed = [this]() { save_config(); if (cv) cv->invalidate_all(); };

        auto& api = wm();
        api.toggle_start_menu = [this]() {
            if (start_menu.is_open()) { wm().close_popup(&start_menu); return; }
            if (collapsed) set_collapsed(false, true);
            int anchor_y = (side == TaskbarSide::Bottom) ? (wm().scr_h - full_h) : full_h;
            int ax = r_start.w > 0 ? (r_start.x + r_start.w / 2) : (wm().scr_w / 2);
            start_menu.toggle(ax, anchor_y, side);
        };
        api.open_settings = [this]() {
            if (collapsed) set_collapsed(false, true);
            wm().close_popup(&start_menu);
            settings_app.set_taskbar_state(side,full_h,mini_h);
            settings_app.open(2);
        };
        api.focus_launcher = [this]() {
            if (collapsed) set_collapsed(false, true);
            int anchor_y = (side == TaskbarSide::Bottom) ? (wm().scr_h - full_h) : full_h;
            int ax = r_start.w > 0 ? (r_start.x + r_start.w / 2) : (wm().scr_w / 2);
            start_menu.open_at(ax, anchor_y, side);
        };
        api.cycle_language = [this]() {
            lang_popup.cycle_next();
        };
        api.step_volume = [this](int delta) {
            std::string wp_arg = delta >= 0 ? (std::to_string(delta) + "%+") : (std::to_string(-delta) + "%-");
            std::string pa_arg = delta >= 0 ? ("+" + std::to_string(delta) + "%") : (std::to_string(delta) + "%");
            std::string am_arg = delta >= 0 ? (std::to_string(delta) + "%+") : (std::to_string(-delta) + "%-");
            std::string cmd =
                "if command -v wpctl >/dev/null 2>&1 && wpctl get-volume @DEFAULT_AUDIO_SINK@ >/dev/null 2>&1; then "
                "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ " + wp_arg + "; "
                "elif command -v pactl >/dev/null 2>&1 && pactl info >/dev/null 2>&1; then "
                "pactl set-sink-volume @DEFAULT_SINK@ " + pa_arg + "; "
                "elif command -v amixer >/dev/null 2>&1; then "
                "amixer -q sset Master " + am_arg + "; fi";
            wm().async.run(cmd, [this](const std::string&) {
                vol_popup.refresh_state();
                if (cv) cv->invalidate_all();
            });
        };
        api.toggle_mute = [this]() {
            std::string cmd =
                "if command -v wpctl >/dev/null 2>&1 && wpctl get-volume @DEFAULT_AUDIO_SINK@ >/dev/null 2>&1; then "
                "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle; "
                "elif command -v pactl >/dev/null 2>&1 && pactl info >/dev/null 2>&1; then "
                "pactl set-sink-mute @DEFAULT_SINK@ toggle; "
                "elif command -v amixer >/dev/null 2>&1; then "
                "amixer -q sset Master toggle; fi";
            wm().async.run(cmd, [this](const std::string&) {
                vol_popup.refresh_state();
                if (cv) cv->invalidate_all();
            });
        };

        ui::Rect rc = current_rect();
        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | LeaveWindowMask;
        win = XCreateWindow(api.dpy, api.root, rc.x, rc.y, (unsigned)rc.w, (unsigned)rc.h, 0,
                            ui::ctx().depth, InputOutput, ui::ctx().vis,
                            CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
        cv = std::make_unique<ui::Canvas>(win, rc.w, rc.h);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        XMapRaised(api.dpy, win);

        ui::ctx().sched.wake(this);
    }

    void set_collapsed(bool c, bool raise_front = false) {
        if (collapsed == c && !raise_front) return;
        collapsed = c;
        if (collapsed) wm().close_popup();
        hide_tooltip();
        reposition();
        if (raise_front || !collapsed) XRaiseWindow(wm().dpy, win);
        if (wm().update_workarea) wm().update_workarea();
    }

    void raise() {
        if (win) XRaiseWindow(wm().dpy, win);
    }

    void on_frame_added(Frame* f) {
        if (!f) return;
        auto try_match = [&](std::vector<TaskItem>& vec) -> bool {
            for (auto& it : vec) {
                if (it.pinned && it.frame == nullptr && matches_item(it, f)) {
                    it.frame = f;
                    if (!f->title.empty()) it.title = f->title;
                    if (it.win_icon) { cairo_surface_destroy(it.win_icon); it.win_icon = nullptr; }
                    it.win_icon = sysutil::get_window_icon(wm().dpy, f->client, app_icon_sz());
                    if (cv) cv->invalidate_all();
                    return true;
                }
            }
            return false;
        };
        if (try_match(left_items) || try_match(right_items)) return;

        TaskItem item;
        item.pinned = false;
        item.frame = f;
        item.title = f->title.empty() ? (f->wm_class.empty() ? "App" : f->wm_class) : f->title;
        item.wm_class = f->wm_class;
        resolve_app_info(item, f);
        item.win_icon = sysutil::get_window_icon(wm().dpy, f->client, app_icon_sz());

        if (left_items.size() <= right_items.size()) {
            left_items.insert(left_items.begin(), std::move(item));
        } else {
            right_items.push_back(std::move(item));
        }
        if (cv) cv->invalidate_all();
    }

    void on_frame_removed(Frame* f) {
        auto handle_vec = [&](std::vector<TaskItem>& vec) -> bool {
            for (size_t i = 0; i < vec.size(); i++) {
                if (vec[i].frame == f) {
                    if (vec[i].win_icon) { cairo_surface_destroy(vec[i].win_icon); vec[i].win_icon = nullptr; }
                    if (vec[i].pinned) {
                        vec[i].frame = nullptr;
                    } else {
                        if (vec[i].icon) { cairo_surface_destroy(vec[i].icon); vec[i].icon = nullptr; }
                        vec.erase(vec.begin() + (long)i);
                    }
                    return true;
                }
            }
            return false;
        };
        if (handle_vec(left_items) || handle_vec(right_items)) {
            if (item_popup.is_open()) wm().close_popup();
            if (cv) cv->invalidate_all();
        }
    }

    void on_frame_updated(Frame* f) {
        auto upd = [&](std::vector<TaskItem>& vec) {
            for (auto& it : vec) {
                if (it.frame == f) {
                    if (!f->title.empty()) it.title = f->title;
                    if (!f->wm_class.empty()) it.wm_class = f->wm_class;
                    if (it.win_icon) { cairo_surface_destroy(it.win_icon); it.win_icon = nullptr; }
                    it.win_icon = sysutil::get_window_icon(wm().dpy, f->client, app_icon_sz());
                    if (!it.pinned && (it.exec.empty() ||
                        sysutil::lower_str(it.exec) == sysutil::lower_str(it.wm_class))) {
                        std::string exact = read_pid_cmdline(wm().dpy, f->client);
                        if (!exact.empty()) it.exec = exact;
                        else if (it.exec.empty()) resolve_app_info(it, f);
                    }
                    if (cv) cv->invalidate_all();
                    return true;
                }
            }
            return false;
        };
        if (!upd(left_items)) upd(right_items);
    }
    
    void invalidate() {
        if (cv) cv->invalidate_all();
    }

    bool handle_xevent(XEvent& ev) {
        if (settings_app.handle_xevent(ev)) return true;
        if (ev.type == SelectionRequest && ev.xselectionrequest.owner == win) {
            handle_selection_request(ev.xselectionrequest);
            return true;
        }
        if (ev.type == SelectionClear && ev.xselectionclear.window == win) {
            clipboard_text.clear();
            return true;
        }

        if (ev.type == Expose && ev.xexpose.window == tip_win && tip_cv) {
            tip_cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == Expose && ev.xexpose.window == win && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == LeaveNotify && ev.xcrossing.window == win) {
            if (!dragging) {
                hover_ctrl = -1; hover_side = -1; hover_idx = -1;
                hide_tooltip();
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win) {
            on_motion(ev.xmotion.x, ev.xmotion.y);
            return true;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == win) {
            on_button_press(ev.xbutton);
            return true;
        }
        if (ev.type == ButtonRelease && ev.xbutton.window == win) {
            on_button_release(ev.xbutton);
            return true;
        }
        return false;
    }

    void close_settings() { settings_app.close(); }

    bool tick(double now) override {
        update_clock_battery();
        if (cv) cv->invalidate_all();
        due = now + 5000.0;
        return true;
    }

private:
    static void free_item_icons(std::vector<TaskItem>& vec) {
        for (auto& it : vec) {
            if (it.icon) { cairo_surface_destroy(it.icon); it.icon = nullptr; }
            if (it.win_icon) { cairo_surface_destroy(it.win_icon); it.win_icon = nullptr; }
        }
    }

    void reload_icons() {
        int sz = app_icon_sz();
        auto reload_vec = [&](std::vector<TaskItem>& vec) {
            for (auto& it : vec) {
                if (!it.icon_name.empty()) {
                    if (it.icon) { cairo_surface_destroy(it.icon); it.icon = nullptr; }
                    it.icon = sysutil::load_icon_by_name(it.icon_name, sz);
                }
                if (it.frame) {
                    if (it.win_icon) { cairo_surface_destroy(it.win_icon); it.win_icon = nullptr; }
                    it.win_icon = sysutil::get_window_icon(wm().dpy, it.frame->client, sz);
                }
            }
        };
        reload_vec(left_items);
        reload_vec(right_items);
    }

    void copy_to_clipboard(const std::string& text) {
        if (text.empty() || !win) return;
        clipboard_text = text;
        Atom clip = XInternAtom(wm().dpy, "CLIPBOARD", False);
        XSetSelectionOwner(wm().dpy, clip, win, CurrentTime);
        XSetSelectionOwner(wm().dpy, XA_PRIMARY, win, CurrentTime);
        XFlush(wm().dpy);
    }

    void handle_selection_request(XSelectionRequestEvent& req) {
        Display* dpy = wm().dpy;
        Atom targets_atom = XInternAtom(dpy, "TARGETS", False);
        Atom utf8_atom    = XInternAtom(dpy, "UTF8_STRING", False);
        Atom text_atom    = XInternAtom(dpy, "TEXT", False);
        Atom mime_utf8    = XInternAtom(dpy, "text/plain;charset=utf-8", False);
        Atom mime_plain   = XInternAtom(dpy, "text/plain", False);

        XSelectionEvent resp{};
        resp.type      = SelectionNotify;
        resp.display   = dpy;
        resp.requestor = req.requestor;
        resp.selection = req.selection;
        resp.target    = req.target;
        resp.time      = req.time;
        resp.property  = None;

        Atom prop = (req.property == None) ? req.target : req.property;
        if (req.target == targets_atom) {
            Atom list[6] = {targets_atom, utf8_atom, XA_STRING, text_atom, mime_utf8, mime_plain};
            XChangeProperty(dpy, req.requestor, prop, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<unsigned char*>(list), 6);
            resp.property = prop;
        } else if (req.target == utf8_atom || req.target == XA_STRING ||
                   req.target == text_atom || req.target == mime_utf8 || req.target == mime_plain) {
            Atom out_type = (req.target == XA_STRING) ? XA_STRING
                          : ((req.target == mime_utf8 || req.target == mime_plain) ? req.target : utf8_atom);
            XChangeProperty(dpy, req.requestor, prop, out_type, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(clipboard_text.data()),
                            (int)clipboard_text.size());
            resp.property = prop;
        }

        XSendEvent(dpy, req.requestor, False, 0, reinterpret_cast<XEvent*>(&resp));
        XFlush(dpy);
    }

    void reposition() {
        ui::Rect rc = current_rect();
        XMoveResizeWindow(wm().dpy, win, rc.x, rc.y, (unsigned)rc.w, (unsigned)rc.h);
        if (cv) { cv->resize(rc.w, rc.h); cv->invalidate_all(); }
    }

    void update_clock_battery() {
        tzset();
        time_t t = time(nullptr);
        tm lt; localtime_r(&t, &lt);
        char buf[16];
        snprintf(buf, sizeof buf, "%02d:%02d", lt.tm_hour, lt.tm_min);
        time_str = buf;

        batt_pct = -1;
        batt_charging = false;
        batt_str = "AC";
        DIR* d = opendir("/sys/class/power_supply");
        if (d) {
            struct dirent* ent;
            while ((ent = readdir(d)) != nullptr) {
                std::string name = ent->d_name;
                if (name.rfind("BAT", 0) != 0) continue;
                std::ifstream fc("/sys/class/power_supply/" + name + "/capacity");
                std::ifstream fs("/sys/class/power_supply/" + name + "/status");
                int cap = -1;
                std::string st;
                if (fc >> cap) {
                    batt_pct = std::clamp(cap, 0, 100);
                    if (fs >> st) batt_charging = (st == "Charging");
                    batt_str = std::to_string(batt_pct) + "%" + (batt_charging ? "+" : "");
                    break;
                }
            }
            closedir(d);
        }
    }

    bool matches_item(const TaskItem& it, Frame* f) const {
        if (!it.wm_class.empty() && !f->wm_class.empty() &&
            sysutil::lower_str(it.wm_class) == sysutil::lower_str(f->wm_class))
            return true;
        if (!it.exec.empty() && !f->wm_class.empty()) {
            std::string bin = extract_first_token(it.exec);
            auto sl = bin.rfind('/');
            if (sl != std::string::npos) bin = bin.substr(sl + 1);
            if (sysutil::lower_str(bin) == sysutil::lower_str(f->wm_class)) return true;
        }
        return false;
    }

    static std::string quote_arg_if_needed(const std::string& a) {
        if (a.empty()) return "''";
        for (unsigned char c : a) {
            if (!(std::isalnum(c) || c == '_' || c == '.' || c == '/' ||
                  c == '-' || c == ':' || c == '=' || c == '+' || c == ',')) {
                return sysutil::shell_quote(a);
            }
        }
        return a;
    }

    static std::string readlink_str(const std::string& path) {
        char buf[PATH_MAX];
        ssize_t len = readlink(path.c_str(), buf, sizeof(buf) - 1);
        if (len > 0) return std::string(buf, (size_t)len);
        return "";
    }

    static std::string resolve_in_path(const std::string& bin) {
        const char* p = std::getenv("PATH");
        if (!p || bin.empty()) return "";
        std::stringstream ss(p);
        std::string dir;
        while (std::getline(ss, dir, ':')) {
            if (dir.empty()) dir = ".";
            std::string full = dir + "/" + bin;
            if (access(full.c_str(), X_OK) == 0) {
                char rp[PATH_MAX];
                if (realpath(full.c_str(), rp)) return std::string(rp);
                return full;
            }
        }
        return "";
    }

    static std::string read_appimage_env(unsigned long pid) {
        std::ifstream ef("/proc/" + std::to_string(pid) + "/environ", std::ios::binary);
        if (!ef) return "";
        std::string eraw((std::istreambuf_iterator<char>(ef)), std::istreambuf_iterator<char>());
        size_t ep = 0;
        while (ep < eraw.size()) {
            size_t ee = eraw.find('\0', ep);
            if (ee == std::string::npos) ee = eraw.size();
            if (eraw.compare(ep, 9, "APPIMAGE=") == 0) {
                std::string appimg = eraw.substr(ep + 9, ee - (ep + 9));
                if (!appimg.empty() && access(appimg.c_str(), X_OK) == 0) return appimg;
                break;
            }
            ep = ee + 1;
        }
        return "";
    }

    static std::string extract_first_token(const std::string& cmd) {
        size_t i = 0;
        while (i < cmd.size() && std::isspace((unsigned char)cmd[i])) i++;
        if (i >= cmd.size()) return "";
        if (cmd[i] == '\'') {
            size_t end = cmd.find('\'', i + 1);
            return (end != std::string::npos) ? cmd.substr(i + 1, end - i - 1) : cmd.substr(i + 1);
        }
        if (cmd[i] == '"') {
            size_t end = cmd.find('"', i + 1);
            return (end != std::string::npos) ? cmd.substr(i + 1, end - i - 1) : cmd.substr(i + 1);
        }
        size_t end = i;
        while (end < cmd.size() && !std::isspace((unsigned char)cmd[end])) end++;
        return cmd.substr(i, end - i);
    }

    static std::vector<Window> collect_candidate_windows(Display* dpy, Window w) {
        std::vector<Window> candidates;
        if (!dpy || !w) return candidates;

        Atom leader_atom = XInternAtom(dpy, "WM_CLIENT_LEADER", False);
        Atom trans_atom  = XInternAtom(dpy, "WM_TRANSIENT_FOR", False);

        auto get_win_prop = [&](Window target, Atom prop) -> Window {
            Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
            Window res = 0;
            if (XGetWindowProperty(dpy, target, prop, 0, 1, False, AnyPropertyType,
                                   &type, &fmt, &n, &after, &data) == Success &&
                data && type != None && fmt == 32 && n >= 1) {
                res = (Window)(*(unsigned long*)data);
            }
            if (data) XFree(data);
            return res;
        };

        auto push_unique = [&](Window win_id) {
            if (!win_id) return;
            if (std::find(candidates.begin(), candidates.end(), win_id) == candidates.end())
                candidates.push_back(win_id);
        };

        push_unique(w);
        if (Window leader = get_win_prop(w, leader_atom)) push_unique(leader);
        if (Window trans = get_win_prop(w, trans_atom)) {
            push_unique(trans);
            if (Window tleader = get_win_prop(trans, leader_atom)) push_unique(tleader);
        }

        std::vector<Window> bfs = {w};
        for (size_t i = 0; i < bfs.size() && bfs.size() < 64; i++) {
            Window root_ret = 0, parent_ret = 0, *children = nullptr;
            unsigned int nchildren = 0;
            if (XQueryTree(dpy, bfs[i], &root_ret, &parent_ret, &children, &nchildren)) {
                for (unsigned int c = 0; c < nchildren && bfs.size() < 64; c++) {
                    bfs.push_back(children[c]);
                    push_unique(children[c]);
                    if (Window cleader = get_win_prop(children[c], leader_atom))
                        push_unique(cleader);
                }
            }
            if (children) XFree(children);
        }
        return candidates;
    }

    static unsigned long find_window_pid(Display* dpy, Window w) {
        if (!dpy || !w) return 0;
        Atom pid_atom = XInternAtom(dpy, "_NET_WM_PID", False);
        auto candidates = collect_candidate_windows(dpy, w);
        for (Window cand : candidates) {
            Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
            unsigned long pid = 0;
            if (XGetWindowProperty(dpy, cand, pid_atom, 0, 1, False, AnyPropertyType,
                                   &type, &fmt, &n, &after, &data) == Success &&
                data && type != None && fmt == 32 && n >= 1) {
                pid = *(unsigned long*)data;
            }
            if (data) XFree(data);
            if (pid != 0) return pid;
        }
        return 0;
    }

    static std::string read_pid_cmdline(Display* dpy, Window w) {
        if (!dpy || !w) return "";

        Atom pid_atom = XInternAtom(dpy, "_NET_WM_PID", False);
        Atom cmd_atom = XA_WM_COMMAND;

        auto get_pid_prop = [&](Window target) -> unsigned long {
            Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
            unsigned long pid = 0;
            if (XGetWindowProperty(dpy, target, pid_atom, 0, 1, False, AnyPropertyType,
                                   &type, &fmt, &n, &after, &data) == Success &&
                data && type != None && fmt == 32 && n >= 1) {
                pid = *(unsigned long*)data;
            }
            if (data) XFree(data);
            return pid;
        };

        auto read_proc_args = [&](unsigned long pid) -> std::vector<std::string> {
            std::vector<std::string> args;
            if (pid == 0) return args;
            std::ifstream f("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
            if (!f) return args;
            std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (raw.empty()) return args;

            size_t pos = 0;
            while (pos < raw.size()) {
                size_t end = raw.find('\0', pos);
                if (end == std::string::npos) end = raw.size();
                std::string arg = raw.substr(pos, end - pos);
                if (!arg.empty()) args.push_back(std::move(arg));
                pos = end + 1;
            }
            if (args.empty()) return args;

            if (args[0].rfind("/tmp/.mount_", 0) == 0) {
                std::string appimg = read_appimage_env(pid);
                if (!appimg.empty()) args[0] = std::move(appimg);
            }

            if (args[0].find('/') != std::string::npos) {
                if (args[0][0] != '/') {
                    std::string cwd = readlink_str("/proc/" + std::to_string(pid) + "/cwd");
                    std::string abs = cwd.empty() ? "" : (cwd + "/" + args[0]);
                    if (!abs.empty() && access(abs.c_str(), X_OK) == 0) {
                        args[0] = std::move(abs);
                    } else {
                        std::string exe = readlink_str("/proc/" + std::to_string(pid) + "/exe");
                        if (!exe.empty()) args[0] = std::move(exe);
                    }
                } else if (access(args[0].c_str(), X_OK) != 0) {
                    std::string exe = readlink_str("/proc/" + std::to_string(pid) + "/exe");
                    if (!exe.empty()) args[0] = std::move(exe);
                }
            } else if (resolve_in_path(args[0]).empty()) {
                std::string exe = readlink_str("/proc/" + std::to_string(pid) + "/exe");
                if (!exe.empty()) args[0] = std::move(exe);
            }
            return args;
        };

        auto read_wm_command = [&](Window target) -> std::vector<std::string> {
            std::vector<std::string> args;
            Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
            if (XGetWindowProperty(dpy, target, cmd_atom, 0, 4096, False, AnyPropertyType,
                                   &type, &fmt, &n, &after, &data) == Success &&
                data && type != None && fmt == 8 && n > 0) {
                std::string raw(reinterpret_cast<const char*>(data), (size_t)n);
                size_t pos = 0;
                while (pos < raw.size()) {
                    size_t end = raw.find('\0', pos);
                    if (end == std::string::npos) end = raw.size();
                    std::string arg = raw.substr(pos, end - pos);
                    if (!arg.empty()) args.push_back(std::move(arg));
                    pos = end + 1;
                }
            }
            if (data) XFree(data);
            return args;
        };

        auto join_args = [](const std::vector<std::string>& args) -> std::string {
            std::string cmd;
            for (const auto& a : args) {
                if (!cmd.empty()) cmd += ' ';
                cmd += quote_arg_if_needed(a);
            }
            return cmd;
        };

        auto candidates = collect_candidate_windows(dpy, w);
        for (Window cand : candidates) {
            unsigned long pid = get_pid_prop(cand);
            if (pid != 0) {
                auto args = read_proc_args(pid);
                if (!args.empty()) return join_args(args);
            }
        }
        for (Window cand : candidates) {
            auto args = read_wm_command(cand);
            if (!args.empty()) return join_args(args);
        }
        return "";
    }

    std::string resolve_exe_path(const TaskItem& it) const {
        if (it.frame) {
            unsigned long pid = find_window_pid(wm().dpy, it.frame->client);
            if (pid != 0) {
                std::string appimg = read_appimage_env(pid);
                if (!appimg.empty()) return appimg;
                std::string exe = readlink_str("/proc/" + std::to_string(pid) + "/exe");
                if (!exe.empty()) {
                    const std::string del = " (deleted)";
                    if (exe.size() > del.size() &&
                        exe.compare(exe.size() - del.size(), del.size(), del) == 0) {
                        exe.erase(exe.size() - del.size());
                    }
                    return exe;
                }
            }
        }
        std::string tok = extract_first_token(it.exec);
        if (tok.empty()) return "";
        if (tok.find('/') != std::string::npos) {
            char rp[PATH_MAX];
            if (realpath(tok.c_str(), rp)) return std::string(rp);
            return tok;
        }
        std::string found = resolve_in_path(tok);
        return found.empty() ? tok : found;
    }

    void resolve_app_info(TaskItem& it, Frame* f) {
        std::string pid_cmd = read_pid_cmdline(wm().dpy, f->client);
        if (!pid_cmd.empty()) it.exec = pid_cmd;

        std::string cls = sysutil::lower_str(f->wm_class);
        std::string bin_base;
        if (!pid_cmd.empty()) {
            std::string first_tok = extract_first_token(pid_cmd);
            auto sl = first_tok.rfind('/');
            bin_base = sysutil::lower_str(sl != std::string::npos ? first_tok.substr(sl + 1) : first_tok);
        }

        for (const auto& a : start_menu.apps()) {
            std::string ac = sysutil::lower_str(a.wm_class);
            std::string an = sysutil::lower_str(a.name);
            std::string ex = sysutil::lower_str(a.exec);
            bool hit = (!cls.empty() && (ac == cls || an == cls || ex.find(cls) != std::string::npos)) ||
                       (!bin_base.empty() && ex.find(bin_base) != std::string::npos);
            if (hit) {
                if (it.exec.empty()) it.exec = a.exec;
                if (it.icon_name.empty()) it.icon_name = a.icon_name;
                if (!it.icon && !a.icon_name.empty()) it.icon = sysutil::load_icon_by_name(a.icon_name, app_icon_sz());
                break;
            }
        }
        if (it.exec.empty() && !cls.empty()) it.exec = cls;
    }

    void add_custom_pinned_item(const std::string& raw_cmd, int click_x) {
        size_t s = 0;
        while (s < raw_cmd.size() && std::isspace((unsigned char)raw_cmd[s])) s++;
        size_t e = raw_cmd.size();
        while (e > s && std::isspace((unsigned char)raw_cmd[e - 1])) e--;
        std::string cmd = raw_cmd.substr(s, e - s);
        if (cmd.empty()) return;

        TaskItem item;
        item.pinned = true;
        item.frame = nullptr;
        item.exec = cmd;

        std::string first_tok = extract_first_token(cmd);
        auto sl = first_tok.rfind('/');
        std::string bin_base = sysutil::lower_str(sl != std::string::npos ? first_tok.substr(sl + 1) : first_tok);
        item.wm_class = bin_base;
        item.title = bin_base.empty() ? cmd : bin_base;

        for (const auto& a : start_menu.apps()) {
            std::string ex = sysutil::lower_str(a.exec);
            if (a.exec == cmd || (!bin_base.empty() && ex.find(bin_base) != std::string::npos)) {
                if (!a.name.empty()) item.title = a.name;
                if (!a.wm_class.empty()) item.wm_class = a.wm_class;
                if (!a.icon_name.empty()) {
                    item.icon_name = a.icon_name;
                    item.icon = sysutil::load_icon_by_name(a.icon_name, app_icon_sz());
                }
                break;
            }
        }

        int center_left = r_vol.x;
        int center_right = r_bt.x + r_bt.w;
        if (click_x < center_left) {
            left_items.insert(left_items.begin(), std::move(item));
        } else if (click_x > center_right) {
            right_items.push_back(std::move(item));
        } else if (left_items.size() <= right_items.size()) {
            left_items.insert(left_items.begin(), std::move(item));
        } else {
            right_items.push_back(std::move(item));
        }
        save_config();
        if (cv) cv->invalidate_all();
    }

    // ---- JSON persistence
    std::string config_path() const { return sysutil::config_dir() + "/taskbar.json"; }

    void load_config() {
        std::ifstream f(config_path());
        if (!f) return;
        std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        sysutil::JsonParser p{raw};
        auto root = p.parse();
        if (root.type != sysutil::JsonVal::Obj) return;

        if (root.obj.count("side") && root.obj["side"].str == "top") side = TaskbarSide::Top;
        else side = TaskbarSide::Bottom;

        if (root.obj.count("full_height")) {
            full_h = std::clamp(root.obj["full_height"].as_int(DEFAULT_FULL_H), MIN_FULL_H, MAX_FULL_H);
        }
        if (root.obj.count("mini_height")) {
            mini_h = std::clamp(root.obj["mini_height"].as_int(DEFAULT_MINI_H), MIN_MINI_H, MAX_MINI_H);
        }

        if (root.obj.count("layouts") && root.obj["layouts"].type == sysutil::JsonVal::Arr) {
            std::vector<std::string> ls;
            for (const auto& v : root.obj["layouts"].arr) if (!v.str.empty()) ls.push_back(v.str);
            if (!ls.empty()) lang_popup.set_saved_layouts(ls);
        }

        auto load_pinned = [&](const char* key, std::vector<TaskItem>& dst) {
            if (!root.obj.count(key) || root.obj[key].type != sysutil::JsonVal::Arr) return;
            for (const auto& v : root.obj[key].arr) {
                if (v.type != sysutil::JsonVal::Obj) continue;
                TaskItem it;
                it.pinned = true;
                if (v.obj.count("title")) it.title = v.obj.at("title").str;
                if (v.obj.count("wm_class")) it.wm_class = v.obj.at("wm_class").str;
                if (v.obj.count("exec")) it.exec = v.obj.at("exec").str;
                if (!it.exec.empty() || !it.wm_class.empty()) {
                    std::string cls = sysutil::lower_str(it.wm_class);
                    std::string first_tok = extract_first_token(it.exec);
                    auto sl = first_tok.rfind('/');
                    std::string bin_base = sysutil::lower_str(sl != std::string::npos ? first_tok.substr(sl + 1) : first_tok);
                    for (const auto& a : start_menu.apps()) {
                        std::string ex = sysutil::lower_str(a.exec);
                        if (a.exec == it.exec ||
                            (!cls.empty() && sysutil::lower_str(a.wm_class) == cls) ||
                            (!bin_base.empty() && ex.find(bin_base) != std::string::npos)) {
                            if (!a.icon_name.empty()) {
                                it.icon_name = a.icon_name;
                                it.icon = sysutil::load_icon_by_name(a.icon_name, app_icon_sz());
                            }
                            break;
                        }
                    }
                    dst.push_back(std::move(it));
                }
            }
        };
        load_pinned("pinned_left", left_items);
        load_pinned("pinned_right", right_items);
    }

    void save_config() const {
        std::ofstream f(config_path());
        if (!f) return;
        f << "{\n";
        f << "  \"side\": " << sysutil::json_escape(side == TaskbarSide::Top ? "top" : "bottom") << ",\n";
        f << "  \"full_height\": " << full_h << ",\n";
        f << "  \"mini_height\": " << mini_h << ",\n";
        f << "  \"layouts\": [";
        const auto& ls = lang_popup.saved_cycle();
        for (size_t i = 0; i < ls.size(); i++) {
            if (i > 0) f << ", ";
            f << sysutil::json_escape(ls[i]);
        }
        f << "],\n";

        auto write_pinned = [&](const char* key, const std::vector<TaskItem>& vec, bool comma) {
            f << "  \"" << key << "\": [\n";
            bool first = true;
            for (const auto& it : vec) {
                if (!it.pinned) continue;
                if (!first) f << ",\n";
                first = false;
                f << "    {\"title\": " << sysutil::json_escape(it.title)
                  << ", \"wm_class\": " << sysutil::json_escape(it.wm_class)
                  << ", \"exec\": " << sysutil::json_escape(it.exec) << "}";
            }
            f << "\n  ]" << (comma ? "," : "") << "\n";
        };
        write_pinned("pinned_left", left_items, true);
        write_pinned("pinned_right", right_items, false);
        f << "}\n";
    }

    // ---- Layout computation (full taskbar height, zero top/bottom padding; pinned = icon-only)
    void layout_side(std::vector<TaskItem>& items, int start_x, int avail_w, bool right_align, int bar_h) {
        if (items.empty()) return;
        const int gap = 4;
        int cy = 0, ch = bar_h;
        int n = (int)items.size();
        int n_pin = 0, n_unpin = 0;
        for (const auto& it : items) {
            if (it.pinned) n_pin++;
            else n_unpin++;
        }

        int total_gaps = (n - 1) * gap;
        int usable = std::max(n * 24, avail_w - total_gaps);
        int pin_w = pin_width();
        int unpin_w = 150;

        if (n_pin * pin_w + n_unpin * 36 > usable) {
            int each = std::max(24, usable / n);
            pin_w = each;
            unpin_w = each;
        } else if (n_unpin > 0) {
            int rem = usable - n_pin * pin_w;
            unpin_w = std::min(150, std::max(36, rem / n_unpin));
        }

        int total_w = total_gaps + n_pin * pin_w + n_unpin * unpin_w;
        int x = right_align ? (start_x + avail_w - total_w) : start_x;
        if (x < start_x) x = start_x;

        for (int i = 0; i < n; i++) {
            int iw = items[(size_t)i].pinned ? pin_w : unpin_w;
            items[(size_t)i].r = {x, cy, iw, ch};
            x += iw + gap;
        }
    }

    void compute_layout(int w) {
        int gw = 248;
        int gx = (w - gw) / 2;
        if (collapsed) {
            r_mini_expand = {w / 2 - 48, 0, 96, mini_h};
            layout_side(left_items, 8, std::max(40, gx - 16), true, mini_h);
            int right_start = gx + gw + 8;
            layout_side(right_items, right_start, std::max(40, w - right_start - 8), false, mini_h);
            return;
        }
        int cy = 0, ch = full_h;
        int col_h = std::max(14, ch / 2);

        r_vol      = {gx + 4,   cy, 32, ch};
        r_lang     = {gx + 38,  cy, 40, ch};
        r_start    = {gx + 80,  cy, 88, ch};
        r_collapse = {r_start.x + r_start.w - 22, cy + ch - col_h, 22, col_h};
        r_net      = {gx + 170, cy, 34, ch};
        r_bt       = {gx + 206, cy, 34, ch};

        layout_side(left_items, 8, std::max(40, gx - 16), true, ch);
        int right_start = gx + gw + 8;
        layout_side(right_items, right_start, std::max(40, w - right_start - 8), false, ch);
    }

    // ---- Tooltip
    void show_tooltip(const TaskItem& it) {
        std::string txt = it.title.empty() ? it.wm_class : it.title;
        if (txt.empty()) return;
        if (tip_win && tip_text == txt) return;
        hide_tooltip();
        tip_text = txt;

        auto& api = wm();
        int tw = std::min(360, std::max(60, (int)txt.size() * 7 + 20));
        int th = 26;
        int tx = std::clamp(it.r.x + (it.r.w - tw) / 2, 6, std::max(6, api.scr_w - tw - 6));
        int ty = (side == TaskbarSide::Bottom) ? (api.scr_h - height() - th - 6) : (height() + 6);

        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::active_tokens().surface_tooltip.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask;
        tip_win = XCreateWindow(api.dpy, api.root, tx, ty, (unsigned)tw, (unsigned)th, 1,
                                ui::ctx().depth, InputOutput, ui::ctx().vis,
                                CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        tip_cv = std::make_unique<ui::Canvas>(tip_win, tw, th);
        tip_cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) {
            ui::set_source(cr, theme::active_tokens().surface_tooltip);
            cairo_paint(cr);
            fw::Cairo(cr).text(10, 17, tip_text, 11.5, theme::contrast_text(theme::active_tokens().surface_tooltip), false);
        };
        XMapRaised(api.dpy, tip_win);
    }

    void hide_tooltip() {
        tip_cv.reset();
        if (tip_win) { XDestroyWindow(wm().dpy, tip_win); tip_win = 0; }
        tip_text.clear();
    }

    // ---- Pointer handling
    std::pair<int, int> hit_item(int x, int y) const {
        for (size_t i = 0; i < left_items.size(); i++)
            if (left_items[i].r.contains(x, y)) return {0, (int)i};
        for (size_t i = 0; i < right_items.size(); i++)
            if (right_items[i].r.contains(x, y)) return {1, (int)i};
        return {-1, -1};
    }

    void on_motion(int x, int y) {
        if (dragging) {
            drag_cur_x = x;
            if (std::abs(x - drag_start_x) > 6) {
                drag_moved = true;
                hide_tooltip();
                perform_drag_reorder(x);
            }
            if (cv) cv->invalidate_all();
            return;
        }

        int nc = -1;
        if (collapsed) {
            if (r_mini_expand.contains(x, y)) nc = 6;
        } else {
            if (r_vol.contains(x, y)) nc = 0;
            else if (r_lang.contains(x, y)) nc = 1;
            else if (r_collapse.contains(x, y)) nc = 3;
            else if (r_start.contains(x, y)) nc = 2;
            else if (r_net.contains(x, y)) nc = 4;
            else if (r_bt.contains(x, y)) nc = 5;
        }

        auto [hs, hi] = (nc == -1) ? hit_item(x, y) : std::pair<int, int>{-1, -1};
        if (nc != hover_ctrl || hs != hover_side || hi != hover_idx) {
            hover_ctrl = nc; hover_side = hs; hover_idx = hi;
            if (hs >= 0) {
                const auto& vec = (hs == 0) ? left_items : right_items;
                const auto& it = vec[(size_t)hi];
                if (it.pinned || it.truncated || !it.title.empty()) show_tooltip(it);
            } else {
                hide_tooltip();
            }
            if (cv) cv->invalidate_all();
        }
    }

    void perform_drag_reorder(int x) {
        auto& vec = (drag_side == 0) ? left_items : right_items;
        if (drag_idx < 0 || drag_idx >= (int)vec.size()) return;

        for (int i = 0; i < (int)vec.size(); i++) {
            if (i == drag_idx) continue;
            int cx = vec[(size_t)i].r.x + vec[(size_t)i].r.w / 2;
            if ((i < drag_idx && x < cx) || (i > drag_idx && x > cx)) {
                std::swap(vec[(size_t)drag_idx], vec[(size_t)i]);
                drag_idx = i;
                compute_layout(wm().scr_w);
                return;
            }
        }
        int center_left = r_vol.x;
        int center_right = r_bt.x + r_bt.w;
        if (drag_side == 0 && x > center_right) {
            TaskItem moved = std::move(left_items[(size_t)drag_idx]);
            left_items.erase(left_items.begin() + drag_idx);
            right_items.insert(right_items.begin(), std::move(moved));
            drag_side = 1; drag_idx = 0;
            compute_layout(wm().scr_w);
        } else if (drag_side == 1 && x < center_left) {
            TaskItem moved = std::move(right_items[(size_t)drag_idx]);
            right_items.erase(right_items.begin() + drag_idx);
            left_items.push_back(std::move(moved));
            drag_side = 0; drag_idx = (int)left_items.size() - 1;
            compute_layout(wm().scr_w);
        }
    }

    TaskItem* resolve_target_item(int hs, int hi, Frame* target_frame, int& out_idx, std::vector<TaskItem>*& out_vec) {
        out_vec = (hs == 0) ? &left_items : &right_items;
        if (hi >= 0 && hi < (int)out_vec->size() && (*out_vec)[(size_t)hi].frame == target_frame) {
            out_idx = hi;
            return &(*out_vec)[(size_t)hi];
        }
        if (target_frame) {
            for (int s = 0; s < 2; s++) {
                auto& v = (s == 0) ? left_items : right_items;
                for (int i = 0; i < (int)v.size(); i++) {
                    if (v[(size_t)i].frame == target_frame) {
                        out_vec = &v;
                        out_idx = i;
                        return &v[(size_t)i];
                    }
                }
            }
        }
        if (hi >= 0 && hi < (int)out_vec->size()) {
            out_idx = hi;
            return &(*out_vec)[(size_t)hi];
        }
        return nullptr;
    }

    void on_button_press(XButtonEvent& e) {
        hide_tooltip();
        int x = e.x, y = e.y;
        int cur_h = height();
        int anchor_y = (side == TaskbarSide::Bottom) ? (wm().scr_h - cur_h) : cur_h;

        if (collapsed) {
            if (r_mini_expand.contains(x, y)) {
                if (e.button == Button1) set_collapsed(false, true);
                return;
            }
        } else {
            if (r_vol.contains(x, y) && e.button == Button1) {
                vol_popup.toggle(r_vol.x + r_vol.w / 2, anchor_y, side);
                return;
            }
            if (r_lang.contains(x, y)) {
                if (e.button == Button1) lang_popup.cycle_next();
                else if (e.button == Button3) lang_popup.toggle_popup(r_lang.x + r_lang.w / 2, anchor_y, side);
                return;
            }
            if (r_collapse.contains(x, y) && e.button == Button1) {
                set_collapsed(true);
                return;
            }
            if (r_start.contains(x, y) && e.button == Button1) {
                start_menu.toggle(r_start.x + r_start.w / 2, anchor_y, side);
                return;
            }
            if (r_net.contains(x, y) && e.button == Button1) {
                net_popup.toggle(r_net.x + r_net.w / 2, anchor_y, side);
                return;
            }
            if (r_bt.contains(x, y) && e.button == Button1) {
                bt_popup.toggle(r_bt.x + r_bt.w / 2, anchor_y, side);
                return;
            }
        }

        wm().close_popup();

        auto [hs, hi] = hit_item(x, y);
        if (hs < 0) {
            if (!collapsed && (e.button == Button1 || e.button == Button3)) {
                int click_x = x;
                item_popup.on_copy = nullptr;
                item_popup.on_unpin = nullptr;
                item_popup.on_save_exec = nullptr;
                item_popup.on_pin = [this, click_x](const std::string& new_cmd) {
                    add_custom_pinned_item(new_cmd, click_x);
                };
                item_popup.open_at(click_x, anchor_y, side, false, "", "", false);
            }
            return;
        }

        auto& vec = (hs == 0) ? left_items : right_items;
        TaskItem& it = vec[(size_t)hi];

        if (e.button == Button3) {
            if (!it.pinned && it.frame) {
                std::string exact = read_pid_cmdline(wm().dpy, it.frame->client);
                if (!exact.empty()) it.exec = exact;
                if (it.exec.empty()) resolve_app_info(it, it.frame);
            }
            std::string exe_path = resolve_exe_path(it);
            Frame* target_frame = it.frame;
            int item_anchor_x = it.r.x + it.r.w / 2;

            item_popup.on_copy = [this](const std::string& path) {
                copy_to_clipboard(path);
            };
            item_popup.on_pin = [this, hs, hi, target_frame](const std::string& new_cmd) {
                int idx = -1;
                std::vector<TaskItem>* tv = nullptr;
                TaskItem* pit = resolve_target_item(hs, hi, target_frame, idx, tv);
                if (!pit) return;
                pit->pinned = true;
                if (!new_cmd.empty()) pit->exec = new_cmd;
                save_config();
                if (cv) cv->invalidate_all();
            };
            item_popup.on_unpin = [this, hs, hi, target_frame]() {
                int idx = -1;
                std::vector<TaskItem>* tv = nullptr;
                TaskItem* pit = resolve_target_item(hs, hi, target_frame, idx, tv);
                if (!pit || !tv) return;
                pit->pinned = false;
                if (pit->frame == nullptr) {
                    if (pit->icon) { cairo_surface_destroy(pit->icon); pit->icon = nullptr; }
                    tv->erase(tv->begin() + idx);
                }
                save_config();
                if (cv) cv->invalidate_all();
            };
            item_popup.on_save_exec = [this, hs, hi, target_frame](const std::string& new_cmd) {
                int idx = -1;
                std::vector<TaskItem>* tv = nullptr;
                TaskItem* pit = resolve_target_item(hs, hi, target_frame, idx, tv);
                if (!pit) return;
                pit->exec = new_cmd;
                save_config();
                if (cv) cv->invalidate_all();
            };

            item_popup.open_at(item_anchor_x, anchor_y, side, it.pinned, exe_path, it.exec, true);
            return;
        }
        if (e.button == Button1) {
            dragging = true;
            drag_moved = false;
            drag_side = hs;
            drag_idx = hi;
            drag_start_x = x;
            drag_cur_x = x;
            drag_offset_x = x - it.r.x;
        }
    }

    void on_button_release(XButtonEvent& e) {
        if (!dragging || e.button != Button1) return;
        bool was_drag = drag_moved;
        int ds = drag_side, di = drag_idx;
        dragging = false;
        drag_moved = false;
        if (was_drag) {
            save_config();
            if (cv) cv->invalidate_all();
            return;
        }
        auto& vec = (ds == 0) ? left_items : right_items;
        if (di < 0 || di >= (int)vec.size()) return;
        TaskItem& it = vec[(size_t)di];
        if (!it.frame) {
            if (!it.exec.empty() && wm().spawn) wm().spawn(it.exec.c_str());
        } else if (it.frame->iconic) {
            if (wm().focus_frame) wm().focus_frame(it.frame);
        } else if (it.frame->focused) {
            if (wm().iconify_frame) wm().iconify_frame(it.frame);
        } else {
            if (wm().focus_frame) wm().focus_frame(it.frame);
        }
    }

    // ---- Drawing
    void draw(cairo_t* cr) {
        int w = wm().scr_w, h = height();
        compute_layout(w);
        fw::Cairo c(cr);

        ui::set_source(cr, theme::title_inactive);
        cairo_paint(cr);

        if (collapsed) {
            draw_collapsed(cr, w, h);
            c.fill_rect(0, side == TaskbarSide::Bottom ? 0 : h - 1, w, 1, theme::border_inactive);
            return;
        }

        int gx = r_vol.x - 4;
        int gw = (r_bt.x + r_bt.w + 4) - gx;
        c.fill_rect(gx, 0, gw, h, theme::active_tokens().surface_elevated);
        c.line(gx + 0.5, 0, gx + 0.5, h, 1.0, theme::border_inactive);
        c.line(gx + gw - 0.5, 0, gx + gw - 0.5, h, 1.0, theme::border_inactive);

        draw_vol_btn(cr);
        draw_lang_btn(cr);
        draw_start_btn(cr);
        draw_net_btn(cr);
        draw_bt_btn(cr);

        for (int s = 0; s < 2; s++) {
            auto& vec = (s == 0) ? left_items : right_items;
            for (int i = 0; i < (int)vec.size(); i++) {
                if (dragging && drag_moved && s == drag_side && i == drag_idx) continue;
                draw_item(cr, vec[(size_t)i], vec[(size_t)i].r, s == hover_side && i == hover_idx);
            }
        }
        if (dragging && drag_moved) {
            auto& vec = (drag_side == 0) ? left_items : right_items;
            if (drag_idx >= 0 && drag_idx < (int)vec.size()) {
                ui::Rect dr = vec[(size_t)drag_idx].r;
                dr.x = std::clamp(drag_cur_x - drag_offset_x, 4, w - dr.w - 4);
                draw_item(cr, vec[(size_t)drag_idx], dr, true);
            }
        }

        c.fill_rect(0, side == TaskbarSide::Bottom ? 0 : h - 1, w, 1, theme::border_inactive);
    }

    void draw_mini_item(cairo_t* cr, const TaskItem& it, const ui::Rect& r, bool hov) {
        fw::Cairo c(cr);
        if (hov) {
            c.fill_rect(r.x, r.y, r.w, r.h, theme::active_tokens().surface_hover, 0.92);
        }
        double bar_t = std::clamp(r.h * 0.24, 2.5, 4.0);
        double by = r.y + r.h - bar_t - (r.h >= 14 ? 1.0 : 0.0);

        if (it.frame != nullptr) {
            bool is_focused = it.frame->focused;
            bool is_iconic = it.frame->iconic;
            double bw = is_focused ? std::max(8.0, (double)r.w - 6.0) : std::max(6.0, (double)r.w - 12.0);
            ui::Color bar_col = is_focused ? theme::accent
                                           : (is_iconic ? theme::text_inactive : theme::active_tokens().text_secondary);
            c.fill_rounded_rect(r.x + (r.w - bw) / 2.0, by, bw, bar_t,
                                std::min(1.5, bar_t * 0.45), bar_col, is_iconic ? 0.55 : 1.0);
        } else if (it.pinned) {
            double bw = std::min(10.0, std::max(4.0, (double)r.w * 0.32));
            double ph = std::max(1.5, bar_t * 0.7);
            c.fill_rounded_rect(r.x + (r.w - bw) / 2.0, by + (bar_t - ph) * 0.5, bw, ph,
                                1.0, theme::text_inactive, 0.35);
        }
    }

    void draw_collapsed(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        if (hover_ctrl == 6) {
            c.fill_rect(r_mini_expand.x, 0, r_mini_expand.w, h, theme::title_active);
        }

        if (h >= 12) {
            double fsz = (h < 16) ? 9.5 : 11.0;
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, fsz);
            cairo_font_extents_t fe; cairo_font_extents(cr, &fe);
            double ty = (h + fe.ascent - fe.descent) / 2.0;
            c.set_color(theme::text_active);
            c.show_text(r_mini_expand.x + 16, ty, time_str);

            double ax = r_mini_expand.x + 72, ay = h / 2.0;
            double dir = (side == TaskbarSide::Bottom) ? -1.0 : 1.0;
            c.set_color(theme::accent);
            cairo_set_line_width(cr, 1.8);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_new_path(cr);
            cairo_move_to(cr, ax - 5, ay - dir * 2.5);
            cairo_line_to(cr, ax, ay + dir * 2.5);
            cairo_line_to(cr, ax + 5, ay - dir * 2.5);
            cairo_stroke(cr);
        } else {
            double pw = 34.0, ph = std::max(2.0, h * 0.4);
            c.fill_rounded_rect(r_mini_expand.x + (r_mini_expand.w - pw) / 2.0,
                                (h - ph) / 2.0, pw, ph, ph * 0.5, theme::accent);
        }

        for (int s = 0; s < 2; s++) {
            auto& vec = (s == 0) ? left_items : right_items;
            for (int i = 0; i < (int)vec.size(); i++) {
                if (dragging && drag_moved && s == drag_side && i == drag_idx) continue;
                draw_mini_item(cr, vec[(size_t)i], vec[(size_t)i].r, s == hover_side && i == hover_idx);
            }
        }
        if (dragging && drag_moved) {
            auto& vec = (drag_side == 0) ? left_items : right_items;
            if (drag_idx >= 0 && drag_idx < (int)vec.size()) {
                ui::Rect dr = vec[(size_t)drag_idx].r;
                dr.x = std::clamp(drag_cur_x - drag_offset_x, 4, w - dr.w - 4);
                draw_mini_item(cr, vec[(size_t)drag_idx], dr, true);
            }
        }
    }

    void draw_btn_bg(cairo_t* cr, const ui::Rect& r, bool active, bool hov) {
        if (!active && !hov) return;
        fw::Cairo(cr).fill_rect(r.x, r.y, r.w, r.h,
                                active ? theme::active_tokens().surface_selected : theme::btn_neutral);
    }

    void draw_vol_btn(cairo_t* cr) {
        draw_btn_bg(cr, r_vol, vol_popup.is_open(), hover_ctrl == 0);
        fw::Cairo c(cr);
        double sx = r_vol.x + 7, sy = r_vol.y + r_vol.h / 2.0;
        c.set_color(vol_popup.is_muted() ? theme::btn_close : theme::text_active);
        cairo_new_path(cr);
        cairo_move_to(cr, sx, sy - 2.5); cairo_line_to(cr, sx + 3.5, sy - 2.5);
        cairo_line_to(cr, sx + 8, sy - 6.5); cairo_line_to(cr, sx + 8, sy + 6.5);
        cairo_line_to(cr, sx + 3.5, sy + 2.5); cairo_line_to(cr, sx, sy + 2.5);
        cairo_close_path(cr);
        cairo_fill(cr);
        if (vol_popup.is_muted()) {
            c.line(sx + 11, sy - 3, sx + 16, sy + 3, 1.4, theme::btn_close);
            c.line(sx + 16, sy - 3, sx + 11, sy + 3, 1.4, theme::btn_close);
        } else {
            c.stroke_arc(sx + 9, sy, 4, -0.7, 0.7, 1.4, theme::text_active);
            if (vol_popup.level() > 45) c.stroke_arc(sx + 9, sy, 7, -0.65, 0.65, 1.4, theme::text_active);
        }
    }

    void draw_lang_btn(cairo_t* cr) {
        draw_btn_bg(cr, r_lang, lang_popup.is_open(), hover_ctrl == 1);
        fw::Cairo c(cr);
        std::string lbl = lang_popup.current_label();
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.5);
        cairo_text_extents_t te; cairo_text_extents(cr, lbl.c_str(), &te);
        c.set_color(theme::text_active);
        c.show_text(r_lang.x + (r_lang.w - te.width) / 2.0, r_lang.y + (r_lang.h + te.height) / 2.0 - 1, lbl);
    }

    void draw_start_btn(cairo_t* cr) {
        fw::Cairo c(cr);
        c.fill_rect(r_start.x, r_start.y, r_start.w, r_start.h,
                    start_menu.is_open() ? theme::active_tokens().surface_selected
                                         : (hover_ctrl == 2 ? theme::title_active : theme::active_tokens().surface_elevated));

        double time_sz = std::clamp(r_start.h * 0.28, 10.5, 16.0);
        double batt_sz = std::clamp(r_start.h * 0.22, 8.5, 13.0);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, time_sz);
        cairo_text_extents_t te; cairo_text_extents(cr, time_str.c_str(), &te);
        c.set_color(theme::text_active);
        double ty = r_start.y + r_start.h * 0.40 + te.height * 0.15;
        c.show_text(r_start.x + (r_start.w - te.width) / 2.0, ty, time_str);

        ui::Color bcol = (batt_pct >= 0 && batt_pct <= 20 && !batt_charging) ? theme::btn_close : theme::text_inactive;
        double by = r_start.y + r_start.h * 0.78 + batt_sz * 0.15;
        c.text(r_start.x + 12, by, batt_str, batt_sz, bcol, false);

        if (hover_ctrl == 3) {
            c.fill_rect(r_collapse.x, r_collapse.y, r_collapse.w, r_collapse.h, theme::btn_neutral);
        }
        double ax = r_collapse.x + r_collapse.w / 2.0, ay = r_collapse.y + r_collapse.h / 2.0;
        double dir = (side == TaskbarSide::Bottom) ? 1.0 : -1.0;
        c.set_color(hover_ctrl == 3 ? theme::accent : theme::text_active);
        cairo_set_line_width(cr, 1.6);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_new_path(cr);
        cairo_move_to(cr, ax - 4, ay - dir * 2.0);
        cairo_line_to(cr, ax, ay + dir * 2.0);
        cairo_line_to(cr, ax + 4, ay - dir * 2.0);
        cairo_stroke(cr);
    }

    void draw_net_btn(cairo_t* cr) {
        draw_btn_bg(cr, r_net, net_popup.is_open(), hover_ctrl == 4);
        fw::Cairo c(cr);
        double cx = r_net.x + r_net.w / 2.0, cy = r_net.y + r_net.h / 2.0 + 4;
        c.fill_circle(cx, cy, 1.5, theme::text_active);
        c.stroke_arc(cx, cy, 5.0, -2.35, -0.79, 1.5, theme::text_active);
        c.stroke_arc(cx, cy, 8.5, -2.35, -0.79, 1.5, theme::text_active);
    }

    void draw_bt_btn(cairo_t* cr) {
        draw_btn_bg(cr, r_bt, bt_popup.is_open(), hover_ctrl == 5);
        fw::Cairo c(cr);
        double cx = r_bt.x + r_bt.w / 2.0, cy = r_bt.y + r_bt.h / 2.0;
        c.set_color(theme::accent);
        cairo_set_line_width(cr, 1.5);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_new_path(cr);
        cairo_move_to(cr, cx - 3, cy - 3);
        cairo_line_to(cr, cx + 4, cy + 3.5);
        cairo_line_to(cr, cx, cy + 7);
        cairo_line_to(cr, cx, cy - 7);
        cairo_line_to(cr, cx + 4, cy - 3.5);
        cairo_line_to(cr, cx - 3, cy + 3);
        cairo_stroke(cr);
    }

    void draw_item(cairo_t* cr, TaskItem& it, const ui::Rect& r, bool hov) {
        fw::Cairo c(cr);
        bool is_open = (it.frame != nullptr);
        bool is_focused = (it.frame && it.frame->focused);
        bool is_iconic = (it.frame && it.frame->iconic);

        if (hov) {
            c.fill_rect(r.x, r.y, r.w, r.h, theme::active_tokens().surface_hover, 0.92);
        }

        double bar_t = std::clamp(r.h * 0.07, 2.5, 4.0);
        double by = r.y + r.h - bar_t - (side == TaskbarSide::Top ? 1.0 : 0.0);
        if (is_open) {
            double bw = is_focused ? std::min<double>(r.w - 6, 24.0) : std::min<double>(r.w - 8, 12.0);
            ui::Color bar_col = is_focused ? theme::accent
                                           : (is_iconic ? theme::text_inactive : theme::active_tokens().text_secondary);
            c.fill_rounded_rect(r.x + (r.w - bw) / 2.0, by, bw, bar_t,
                                std::min(1.5, bar_t * 0.45), bar_col, is_iconic ? 0.55 : 1.0);
        } else if (it.pinned) {
            c.fill_circle(r.x + r.w / 2.0, by + bar_t * 0.5, 1.5, theme::text_inactive, 0.45);
        }

        cairo_surface_t* ic = (it.frame && it.win_icon)
                                  ? it.win_icon
                                  : ((it.frame && it.frame->icon) ? it.frame->icon : it.icon);
        std::string label = it.title.empty() ? (it.wm_class.empty() ? "App" : it.wm_class) : it.title;
        double icon_sz = (double)app_icon_sz();

        if (it.pinned) {
            it.truncated = true;
            sysutil::draw_app_icon(cr, ic, label,
                                   r.x + (r.w - icon_sz) / 2.0,
                                   r.y + (r.h - icon_sz - bar_t) / 2.0,
                                   icon_sz);
            return;
        }

        int pad_l = 7;
        sysutil::draw_app_icon(cr, ic, label, r.x + pad_l, r.y + (r.h - icon_sz - bar_t) / 2.0, icon_sz);

        int text_x = r.x + pad_l + (int)icon_sz + 5;
        int text_w = r.w - (pad_l + (int)icon_sz + 11);
        it.truncated = false;
        if (text_w > 14) {
            cairo_save(cr);
            cairo_rectangle(cr, text_x, r.y, text_w, r.h);
            cairo_clip(cr);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                                   is_focused ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, std::clamp(r.h * 0.27, 10.5, 14.0));
            cairo_font_extents_t fe; cairo_font_extents(cr, &fe);
            cairo_text_extents_t te; cairo_text_extents(cr, label.c_str(), &te);
            std::string shown = label;
            if (te.x_advance > text_w) {
                it.truncated = true;
                while (!shown.empty()) {
                    do { shown.pop_back(); } while (!shown.empty() && (shown.back() & 0xC0) == 0x80);
                    std::string cand = shown + "\xE2\x80\xA6";
                    cairo_text_extents(cr, cand.c_str(), &te);
                    if (te.x_advance <= text_w) { shown = cand; break; }
                }
            }
            c.set_color(is_focused ? theme::text_active
                                   : (is_open ? theme::active_tokens().text_secondary : theme::text_inactive));
            c.show_text(text_x, r.y + (r.h - bar_t + fe.ascent - fe.descent) / 2.0, shown);
            cairo_restore(cr);
        } else {
            it.truncated = true;
        }
    }
};
