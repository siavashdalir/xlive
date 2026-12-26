// popup_volume.hpp - System general volume popup (auto-detects wpctl / pactl / amixer).
#pragma once
#include <X11/Xlib.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

#include "settings_ui.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class VolumePopup : public PopupBase {
    enum class Backend { NoBackend, Wpctl, Pactl, Amixer };
    Backend backend = Backend::NoBackend;

    Window w_ = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_ = false;
    int pw = 260, ph = 92;

    int vol = 50;
    bool muted = false;
    bool dragging = false;
    bool hover_mute = false;
    ui::Rect r_slider{}, r_mute{};

public:
    std::function<void()> on_state_changed;

    Window win() const override { return w_; }
    bool is_open() const override { return open_; }
    int level() const { return vol; }
    bool is_muted() const { return muted; }

    void refresh_state() {
        detect_backend();
        if (backend == Backend::Wpctl) {
            std::string s = sysutil::exec_sync("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null");
            auto pos = s.find("Volume:");
            if (pos != std::string::npos) {
                double f = std::atof(s.c_str() + pos + 7);
                vol = std::clamp((int)(f * 100.0 + 0.5), 0, 100);
            }
            muted = (s.find("[MUTED]") != std::string::npos);
        } else if (backend == Backend::Pactl) {
            std::string s = sysutil::exec_sync("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null");
            auto pct = s.find('%');
            if (pct != std::string::npos) {
                size_t p = pct;
                while (p > 0 && std::isdigit((unsigned char)s[p - 1])) p--;
                vol = std::clamp(std::atoi(s.substr(p, pct - p).c_str()), 0, 100);
            }
            std::string m = sysutil::exec_sync("pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null");
            muted = (m.find("yes") != std::string::npos);
        } else if (backend == Backend::Amixer) {
            std::string s = sysutil::exec_sync("amixer get Master 2>/dev/null");
            auto lb = s.find('[');
            auto rb = s.find("%]", lb == std::string::npos ? 0 : lb);
            if (lb != std::string::npos && rb != std::string::npos) {
                vol = std::clamp(std::atoi(s.substr(lb + 1, rb - lb - 1).c_str()), 0, 100);
            }
            muted = (s.find("[off]") != std::string::npos);
        }
    }

    void toggle(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (open_) { wm().close_popup(this); return; }
        refresh_state();
        auto& api = wm();
        int x = std::clamp(anchor_cx - pw / 2, 8, std::max(8, api.scr_w - pw - 8));
        int y = (side == TaskbarSide::Bottom) ? (anchor_y - ph - 8) : (anchor_y + 8);
        y = std::clamp(y, 8, std::max(8, api.scr_h - ph - 8));

        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
        w_ = XCreateWindow(api.dpy, api.root, x, y, (unsigned)pw, (unsigned)ph, 1,
                           ui::ctx().depth, InputOutput, ui::ctx().vis,
                           CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        cv = std::make_unique<ui::Canvas>(w_, pw, ph);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        XMapRaised(api.dpy, w_);
        open_ = true;
        dragging = false;
        api.open_popup(this, false);
    }

    void close() override {
        if (!open_) return;
        open_ = false;
        dragging = false;
        cv.reset();
        if (w_) { XDestroyWindow(wm().dpy, w_); w_ = 0; }
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_) return false;
        if (ev.type == Expose && ev.xexpose.window == w_ && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == w_) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (x < 0 || y < 0 || x >= pw || y >= ph) { wm().close_popup(this); return true; }
            if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                set_volume(vol + (ev.xbutton.button == Button4 ? 5 : -5));
                return true;
            }
            if (ev.xbutton.button == Button1) {
                if (r_mute.contains(x, y)) { toggle_mute(); return true; }
                if (r_slider.contains(x, y)) {
                    dragging = true;
                    update_from_x(x);
                    return true;
                }
            }
            return true;
        }
        if (ev.type == MotionNotify && ev.xmotion.window == w_) {
            if (dragging) { update_from_x(ev.xmotion.x); return true; }
            bool hm = r_mute.contains(ev.xmotion.x, ev.xmotion.y);
            if (hm != hover_mute) { hover_mute = hm; if (cv) cv->invalidate_all(); }
            return true;
        }
        if (ev.type == ButtonRelease && ev.xbutton.window == w_) {
            dragging = false;
            return true;
        }
        return false;
    }

private:
    void detect_backend() {
        if (backend != Backend::NoBackend) return;
        if (system("command -v wpctl >/dev/null 2>&1") == 0 &&
            !sysutil::exec_sync("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null").empty())
            backend = Backend::Wpctl;
        else if (system("command -v pactl >/dev/null 2>&1") == 0)
            backend = Backend::Pactl;
        else if (system("command -v amixer >/dev/null 2>&1") == 0)
            backend = Backend::Amixer;
    }

    void set_volume(int nv) {
        vol = std::clamp(nv, 0, 100);
        char cmd[128];
        if (backend == Backend::Wpctl)
            snprintf(cmd, sizeof cmd, "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%% >/dev/null 2>&1 &", vol);
        else if (backend == Backend::Pactl)
            snprintf(cmd, sizeof cmd, "pactl set-sink-volume @DEFAULT_SINK@ %d%% >/dev/null 2>&1 &", vol);
        else if (backend == Backend::Amixer)
            snprintf(cmd, sizeof cmd, "amixer set Master %d%% >/dev/null 2>&1 &", vol);
        else cmd[0] = 0;
        if (cmd[0] && wm().spawn) wm().spawn(cmd);
        if (cv) cv->invalidate_all();
        if (on_state_changed) on_state_changed();
    }

    void toggle_mute() {
        muted = !muted;
        const char* cmd = nullptr;
        if (backend == Backend::Wpctl) cmd = "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle >/dev/null 2>&1";
        else if (backend == Backend::Pactl) cmd = "pactl set-sink-mute @DEFAULT_SINK@ toggle >/dev/null 2>&1";
        else if (backend == Backend::Amixer) cmd = "amixer set Master toggle >/dev/null 2>&1";
        if (cmd && wm().spawn) wm().spawn(cmd);
        if (cv) cv->invalidate_all();
        if (on_state_changed) on_state_changed();
    }

    void update_from_x(int x) {
        double t = (double)(x - r_slider.x) / std::max(1, r_slider.w);
        set_volume((int)(std::clamp(t, 0.0, 1.0) * 100.0 + 0.5));
    }

    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        c.text(14, 24, "Volume", 12.5, theme::text_active, true);

        char pct[16];
        snprintf(pct, sizeof pct, "%d%%", vol);
        cairo_text_extents_t te; cairo_text_extents(cr, pct, &te);
        c.set_color(muted ? theme::btn_close : theme::accent);
        c.show_text(pw - 14 - te.width, 24, pct);

        r_mute   = {14, 42, 34, 32};
        r_slider = {58, 44, pw - 74, 28};

        c.fill_rounded_rect(r_mute.x, r_mute.y, r_mute.w, r_mute.h, 6,
                            muted ? theme::btn_close : (hover_mute ? theme::btn_neutral : theme::title_active));

        // Speaker glyph
        double sx = r_mute.x + 9, sy = r_mute.y + 16;
        c.set_color(theme::text_active);
        cairo_new_path(cr);
        cairo_move_to(cr, sx, sy - 3); cairo_line_to(cr, sx + 4, sy - 3);
        cairo_line_to(cr, sx + 9, sy - 7); cairo_line_to(cr, sx + 9, sy + 7);
        cairo_line_to(cr, sx + 4, sy + 3); cairo_line_to(cr, sx, sy + 3);
        cairo_close_path(cr);
        cairo_fill(cr);
        if (muted) {
            c.line(sx + 12, sy - 4, sx + 17, sy + 4, 1.5, theme::text_active);
            c.line(sx + 17, sy - 4, sx + 12, sy + 4, 1.5, theme::text_active);
        } else {
            c.stroke_arc(sx + 10, sy, 4, -0.7, 0.7, 1.4, theme::text_active);
        }

        // Slider track
        int ty = r_slider.y + r_slider.h / 2;
        c.fill_rounded_rect(r_slider.x, ty - 3, r_slider.w, 6, 3, ui::Color::hex(0x282B34));

        double fw_px = r_slider.w * (vol / 100.0);
        if (fw_px > 1) {
            c.fill_rounded_rect(r_slider.x, ty - 3, fw_px, 6, 3, muted ? theme::text_inactive : theme::accent);
        }
        c.fill_circle(r_slider.x + fw_px, ty, 7, theme::text_active);
    }
};