// popup_explorer_props.hpp - Dedicated opaque Properties dialog window for Xlight File Explorer.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "explorer_ops.hpp"
#include "explorer_types.hpp"
#include "framework.hpp"
#include "wm_types.hpp"

namespace xfiles {

class ExplorerPropsWindow {
    static constexpr int W = 440;
    static constexpr int H = 390;

    Window win_ = 0;
    bool open_ = false;
    std::unique_ptr<ui::Canvas> cv_;

    std::string name_, path_, dir_path_, type_, size_str_, mtime_, owner_, link_;
    mode_t mode_ = 0;
    bool single_ = false;
    bool can_chmod_ = false;
    std::string status_note_;

    ui::Rect r_copy_path_{}, r_close_{};
    ui::Rect r_perm_btns_[9]{};

public:
    std::function<void()> on_perms_changed;

    ~ExplorerPropsWindow() { close(); }

    bool is_open() const { return open_; }
    Window window() const { return win_; }
    bool owns_window(Window w) const { return open_ && w != 0 && w == win_; }

    void open_for(Window parent_win, const std::string& cur_dir,
                  const std::vector<const FileEntry*>& sel, bool in_archive, ExplorerOps& ops) {
        Display* dpy = wm().dpy;
        if (!dpy) return;

        link_.clear();
        status_note_.clear();
        can_chmod_ = false;
        single_ = false;

        if (sel.size() <= 1) {
            FileEntry target;
            if (sel.size() == 1) {
                target = *sel[0];
            } else {
                struct stat st{};
                stat(cur_dir.c_str(), &st);
                target.name = basename_of(cur_dir);
                target.full_path = cur_dir;
                target.is_dir = true;
                target.mtime = st.st_mtime;
                target.mode = st.st_mode;
                target.uid = st.st_uid;
                target.gid = st.st_gid;
            }
            single_ = true;
            name_ = target.name;
            path_ = target.full_path;
            dir_path_ = parent_path(target.full_path);
            type_ = entry_type_label(target);
            mtime_ = format_time(target.mtime);
            mode_ = target.mode;
            link_ = target.link_target;
            struct passwd* pw = getpwuid(target.uid);
            struct group* gr = getgrgid(target.gid);
            owner_ = std::string(pw ? pw->pw_name : "?") + ":" + (gr ? gr->gr_name : "?");
            can_chmod_ = !in_archive && (target.uid == geteuid() || geteuid() == 0);

            if (target.is_dir && !in_archive) {
                size_str_ = "Calculating...";
                std::string watch_path = target.full_path;
                ops.compute_dir_size(watch_path, [this, watch_path](const std::string& sz) {
                    if (open_ && path_ == watch_path) {
                        size_str_ = sz.empty() ? "Unknown" : sz;
                        if (cv_) cv_->invalidate_all();
                    }
                });
            } else {
                size_str_ = human_size(target.size) + " (" + std::to_string(target.size) + " bytes)";
            }
        } else {
            uint64_t total = 0;
            int dirs = 0, files = 0;
            for (const auto* e : sel) {
                if (e->is_dir) dirs++;
                else { files++; total += e->size; }
            }
            name_ = std::to_string(sel.size()) + " items selected";
            path_ = cur_dir;
            dir_path_ = cur_dir;
            type_ = std::to_string(files) + " files, " + std::to_string(dirs) + " folders";
            size_str_ = human_size(total) + (dirs > 0 ? " (+ folders)" : "");
            mtime_ = "-";
            owner_ = "-";
        }

        if (!win_) {
            XSetWindowAttributes a{};
            a.background_pixel = ui::Color::hex(0x181A22).pixel();
            a.event_mask = ExposureMask | StructureNotifyMask | KeyPressMask |
                           ButtonPressMask | ButtonReleaseMask;
            win_ = XCreateWindow(dpy, wm().root, 180, 140, W, H, 0,
                                 ui::ctx().depth, InputOutput, ui::ctx().vis,
                                 CWBackPixel | CWEventMask, &a);

            XClassHint ch{};
            char rname[] = "files";
            char rclass[] = "Files";
            ch.res_name = rname;
            ch.res_class = rclass;
            XSetClassHint(dpy, win_, &ch);

            XSizeHints sh{};
            sh.flags = PMinSize | PMaxSize;
            sh.min_width = sh.max_width = W;
            sh.min_height = sh.max_height = H;
            XSetWMNormalHints(dpy, win_, &sh);

            Atom wm_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
            XSetWMProtocols(dpy, win_, &wm_del, 1);

            cv_ = std::make_unique<ui::Canvas>(win_, W, H);
            cv_->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        }

        if (parent_win) XSetTransientForHint(dpy, win_, parent_win);
        std::string title = "Properties — " + name_;
        XStoreName(dpy, win_, title.c_str());
        Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
        Atom net_name = XInternAtom(dpy, "_NET_WM_NAME", False);
        XChangeProperty(dpy, win_, net_name, utf8, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(title.c_str()), (int)title.size());

        open_ = true;
        if (cv_) cv_->invalidate_all();
        XMapRaised(dpy, win_);
        XFlush(dpy);
    }

    void close() {
        if (!open_) return;
        open_ = false;
        cv_.reset();
        if (wm().dpy && win_) XDestroyWindow(wm().dpy, win_);
        win_ = 0;
    }

    bool handle_xevent(XEvent& ev) {
        if (!open_) return false;
        Display* dpy = wm().dpy;

        if (ev.type == SelectionRequest && ev.xselectionrequest.owner == win_) {
            return fw::Clipboard::handle_selection_request(dpy, ev.xselectionrequest);
        }
        if (ev.type == ClientMessage && ev.xclient.window == win_) {
            Atom wm_del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
            if ((Atom)ev.xclient.data.l[0] == wm_del) { close(); return true; }
        }
        if (ev.type == Expose && ev.xexpose.window == win_) {
            if (cv_) cv_->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == KeyPress && ev.xkey.window == win_) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape || ks == XK_Return || ks == XK_KP_Enter) close();
            return true;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == win_ && ev.xbutton.button == Button1) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (r_close_.contains(x, y)) { close(); return true; }
            if (r_copy_path_.contains(x, y)) {
                fw::Clipboard::copy(dpy, win_, path_, false);
                status_note_ = "Path copied to clipboard";
                if (cv_) cv_->invalidate_all();
                return true;
            }
            if (single_ && can_chmod_) {
                static const mode_t bits[9] = {
                    S_IRUSR, S_IWUSR, S_IXUSR,
                    S_IRGRP, S_IWGRP, S_IXGRP,
                    S_IROTH, S_IWOTH, S_IXOTH
                };
                for (int i = 0; i < 9; i++) {
                    if (r_perm_btns_[i].contains(x, y)) {
                        mode_t nm = mode_ ^ bits[i];
                        if (chmod(path_.c_str(), nm) == 0) {
                            mode_ = nm;
                            status_note_ = "Updated permissions";
                            if (on_perms_changed) on_perms_changed();
                        } else {
                            status_note_ = std::strerror(errno);
                        }
                        if (cv_) cv_->invalidate_all();
                        return true;
                    }
                }
            }
            return true;
        }
        return false;
    }

private:
    static std::string clip_text(cairo_t* cr, std::string s, double maxw) {
        cairo_text_extents_t te{};
        cairo_text_extents(cr, s.c_str(), &te);
        if (te.x_advance <= maxw) return s;
        while (!s.empty()) {
            do { s.pop_back(); } while (!s.empty() && (s.back() & 0xC0) == 0x80);
            std::string t = s + "\xE2\x80\xA6";
            cairo_text_extents(cr, t.c_str(), &te);
            if (te.x_advance <= maxw) return t;
        }
        return "";
    }

    void draw(cairo_t* cr) {
        cairo_font_options_t* fo = cairo_font_options_create();
        cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_ON);
        cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_SLIGHT);
        cairo_set_font_options(cr, fo);
        cairo_font_options_destroy(fo);

        fw::Cairo c(cr);
        c.fill_rect(0, 0, W, H, ui::Color::hex(0x181A22));

        // Header card
        c.fill_stroke_rounded_rect(14, 14, W - 28, 56, 8.0,
                                   ui::Color::hex(0x20232E), ui::Color::hex(0x2F3444), 1.0);
        c.fill_rounded_rect(26, 26, 32, 32, 6.0, theme::accent, 0.25);
        c.text_centered({26, 26, 32, 32}, single_ ? "F" : "#", 14.0, theme::accent, true);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 13.5);
        c.text(68, 39, clip_text(cr, name_, W - 96), 13.5, theme::text_active, true);
        c.text(68, 57, clip_text(cr, type_, W - 96), 11.0, theme::text_inactive);

        // Details card
        int det_h = link_.empty() ? 164 : 188;
        c.fill_stroke_rounded_rect(14, 82, W - 28, det_h, 8.0,
                                   ui::Color::hex(0x1D202A), ui::Color::hex(0x2C303F), 1.0);

        int py = 106;
        auto draw_row = [&](const char* k, const std::string& v, double right_pad = 28.0) {
            c.text(28, py, k, 11.5, theme::text_inactive);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
            cairo_set_font_size(cr, 11.5);
            c.text(114, py, clip_text(cr, v, W - 114 - right_pad), 11.5, theme::text_active);
            py += 27;
        };

        r_copy_path_ = {W - 94, 90, 66, 22};
        draw_row("Location:", dir_path_, 104.0);
        c.fill_rounded_rect(r_copy_path_.x, r_copy_path_.y, r_copy_path_.w, r_copy_path_.h, 4.0,
                            ui::Color::hex(0x2B3040));
        c.text_centered(r_copy_path_, "Copy Path", 10.0, theme::text_active, true);

        draw_row("Size:", size_str_);
        draw_row("Modified:", mtime_);
        draw_row("Owner:", owner_);
        if (!link_.empty()) draw_row("Target:", link_);

        // Permissions card
        if (single_) {
            int p_top = 82 + det_h + 10;
            c.fill_stroke_rounded_rect(14, p_top, W - 28, 72, 8.0,
                                       ui::Color::hex(0x1D202A), ui::Color::hex(0x2C303F), 1.0);
            char oct[16];
            std::snprintf(oct, sizeof oct, "%04o", (unsigned)(mode_ & 07777));
            c.text(28, p_top + 22, "Permissions", 11.5, theme::text_inactive);
            c.text(28, p_top + 42, std::string(oct) + " (" + format_perms(mode_) + ")",
                   11.0, theme::text_active);

            const char* grp_lbls[3] = {"Owner", "Group", "Other"};
            const char* bit_lbls = "rwxrwxrwx";
            static const mode_t bits[9] = {
                S_IRUSR, S_IWUSR, S_IXUSR,
                S_IRGRP, S_IWGRP, S_IXGRP,
                S_IROTH, S_IWOTH, S_IXOTH
            };
            int bx = 172;
            for (int g = 0; g < 3; g++) {
                c.text(bx, p_top + 20, grp_lbls[g], 10.0, theme::text_inactive);
                for (int b = 0; b < 3; b++) {
                    int idx = g * 3 + b;
                    r_perm_btns_[idx] = {bx + b * 24, p_top + 28, 21, 24};
                    bool on = (mode_ & bits[idx]) != 0;
                    c.fill_stroke_rounded_rect(r_perm_btns_[idx].x, r_perm_btns_[idx].y,
                                               r_perm_btns_[idx].w, r_perm_btns_[idx].h, 4.0,
                                               on ? ui::Color::hex(0x293B5C) : ui::Color::hex(0x232632),
                                               on ? theme::accent : ui::Color::hex(0x343848), 1.0);
                    c.text_centered(r_perm_btns_[idx], std::string(1, bit_lbls[idx]), 11.0,
                                    on ? ui::Color::hex(0xFFFFFF) : theme::text_inactive, on);
                }
                bx += 84;
            }
        }

        if (!status_note_.empty()) {
            c.text(18, H - 22, status_note_, 11.0, theme::accent);
        }

        r_close_ = {W - 102, H - 40, 88, 28};
        c.fill_rounded_rect(r_close_.x, r_close_.y, r_close_.w, r_close_.h, 6.0, theme::accent);
        c.text_centered(r_close_, "Close", 11.5, ui::Color::hex(0xFFFFFF), true);
    }
};

} // namespace xfiles