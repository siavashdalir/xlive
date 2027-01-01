// popup_task_actions.hpp - Per-window or per-application-group context actions.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "framework.hpp"
#include "wm_types.hpp"

class TaskActionsPopup : public PopupBase {
public:
    enum class Action { Minimize, ToggleMaximize, ToggleFullscreen, Close, ForceQuit, TogglePin, More };
    std::function<void(Action)> on_action;

private:
    static constexpr int POP_W = 236;
    static constexpr int HEADER_H = 36;
    static constexpr int ROW_H = 31;
    Window win_id = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_state = false;
    bool is_group = false;
    bool is_pinned = false;
    bool has_windows = false;
    bool all_fullscreen = false;
    std::string title;
    std::vector<Action> actions;
    int hover = -1;

    static const char* label(Action action, bool group, bool fullscreen) {
        switch (action) {
            case Action::Minimize: return group ? "Minimize all" : "Minimize";
            case Action::ToggleMaximize: return group ? "Maximize / restore all" : "Maximize / restore";
            case Action::ToggleFullscreen:
                if (group) return fullscreen ? "Exit full screen for all" : "Enter full screen for all";
                return fullscreen ? "Exit full screen" : "Enter full screen";
            case Action::Close: return group ? "Close all" : "Close";
            case Action::ForceQuit: return group ? "Force quit all" : "Force quit";
            case Action::TogglePin: return "Pin / unpin";
            case Action::More: return "More options...";
        }
        return "";
    }

    ui::Rect row_rect(int index) const { return {8, HEADER_H + index * ROW_H, POP_W - 16, ROW_H - 2}; }
    int current_height() const { return HEADER_H + (int)actions.size() * ROW_H + 4; }

public:
    ~TaskActionsPopup() override { close(); }
    Window win() const override { return win_id; }
    bool is_open() const override { return open_state; }

    void open_at(int x, int y, TaskbarSide side, const std::string& app_title,
                 bool group, bool pinned, bool has_live_windows, bool fullscreen) {
        if (open_state) wm().close_popup(this);
        title = app_title.empty() ? (group ? "Application group" : "Window") : app_title;
        is_group = group;
        is_pinned = pinned;
        has_windows = has_live_windows;
        all_fullscreen = fullscreen;
        actions.clear();
        if (has_windows) {
            actions.push_back(Action::Minimize);
            actions.push_back(Action::ToggleMaximize);
            actions.push_back(Action::ToggleFullscreen);
            actions.push_back(Action::Close);
            actions.push_back(Action::ForceQuit);
        }
        actions.push_back(Action::TogglePin);
        actions.push_back(Action::More);
        hover = -1;

        auto& api = wm();
        const int h = current_height();
        const int px = std::clamp(x - POP_W / 2, 6, std::max(6, api.scr_w - POP_W - 6));
        int py = side == TaskbarSide::Bottom ? y - h - 6 : y + 6;
        py = std::clamp(py, 6, std::max(6, api.scr_h - h - 6));

        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | ButtonPressMask | PointerMotionMask |
                       LeaveWindowMask | KeyPressMask;
        win_id = XCreateWindow(api.dpy, api.root, px, py, POP_W, (unsigned)h, 1,
                               ui::ctx().depth, InputOutput, ui::ctx().vis,
                               CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        set_ewmh_window_type(api.dpy, win_id, "_NET_WM_WINDOW_TYPE_POPUP_MENU");
        cv = std::make_unique<ui::Canvas>(win_id, POP_W, h);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        open_state = true;
        XMapRaised(api.dpy, win_id);
        wm().open_popup(this, true);
        if (cv) cv->invalidate_all();
    }

    void close() override {
        if (!open_state && !win_id) return;
        open_state = false;
        cv.reset();
        if (win_id) {
            XDestroyWindow(wm().dpy, win_id);
            win_id = 0;
        }
        actions.clear();
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_state) return false;
        if (ev.type == Expose && ev.xexpose.window == win_id && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == LeaveNotify && ev.xcrossing.window == win_id) {
            if (hover != -1) { hover = -1; if (cv) cv->invalidate_all(); }
            return true;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win_id) {
            int y = ev.xmotion.y;
            int next = y >= HEADER_H ? (y - HEADER_H) / ROW_H : -1;
            if (next < 0 || next >= (int)actions.size()) next = -1;
            if (next != hover) { hover = next; if (cv) cv->invalidate_all(); }
            return true;
        }
        if (ev.type == ButtonPress) {
            if (ev.xbutton.window != win_id || ev.xbutton.x < 0 || ev.xbutton.y < 0 ||
                ev.xbutton.x >= POP_W || ev.xbutton.y >= current_height()) {
                wm().close_popup(this);
                return true;
            }
            if (ev.xbutton.button != Button1) return true;
            const int y = ev.xbutton.y;
            const int index = y >= HEADER_H ? (y - HEADER_H) / ROW_H : -1;
            if (index >= 0 && index < (int)actions.size()) {
                const Action chosen = actions[(size_t)index];
                wm().close_popup(this);
                if (on_action) on_action(chosen);
            }
            return true;
        }
        if (ev.type == KeyPress && XLookupKeysym(&ev.xkey, 0) == XK_Escape) {
            wm().close_popup(this);
            return true;
        }
        return false;
    }

private:
    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        c.fill_rect(0, 0, POP_W, current_height(), theme::frame_bg);
        c.text_ellipsized_raw(12, 4, POP_W - 24, HEADER_H - 8, title, 12.0,
                              theme::text_active, true);
        for (int i = 0; i < (int)actions.size(); ++i) {
            const ui::Rect r = row_rect(i);
            const Action action = actions[(size_t)i];
            const bool danger = action == Action::Close || action == Action::ForceQuit;
            const ui::Color bg = hover == i
                ? (danger ? ui::Color::hex(0x48262B) : theme::active_tokens().surface_hover)
                : theme::active_tokens().surface_elevated;
            c.fill_rounded_rect(r.x, r.y, r.w, r.h, 5.0, bg);
            c.text_ellipsized(r.x + 10, r.y + 1, r.w - 20, r.h - 2,
                               label(action, is_group, all_fullscreen), 11.5,
                               danger ? ui::Color::hex(0xFCA5A5) : theme::text_active, false);
        }
    }
};
