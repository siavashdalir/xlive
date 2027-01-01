// privilege.hpp - Shared native sudo/su elevation modal for Settings and Start Menu actions.
#pragma once

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <grp.h>
#include <pwd.h>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "framework.hpp"
#include "sys_utils.hpp"
#include "theme.hpp"
#include "ui.hpp"
#include "wm_types.hpp"

namespace xlight::services {

inline std::string current_username() {
    if (const struct passwd* pw = getpwuid(geteuid())) {
        if (pw->pw_name && *pw->pw_name) return pw->pw_name;
    }
    const char* u = std::getenv("USER");
    return (u && *u) ? std::string(u) : std::string("user");
}

inline bool user_in_sudo_group() {
    auto is_sudo_grp = [](gid_t gid) {
        if (const struct group* gr = getgrgid(gid)) {
            if (gr->gr_name) {
                return std::strcmp(gr->gr_name, "sudo") == 0 ||
                       std::strcmp(gr->gr_name, "wheel") == 0 ||
                       std::strcmp(gr->gr_name, "admin") == 0;
            }
        }
        return false;
    };
    if (is_sudo_grp(getgid())) return true;
    int ng = getgroups(0, nullptr);
    if (ng > 0) {
        std::vector<gid_t> gids((size_t)ng);
        if (getgroups(ng, gids.data()) > 0) {
            for (gid_t g : gids) {
                if (is_sudo_grp(g)) return true;
            }
        }
    }
    return false;
}

inline void run_privileged_with_password(
    const std::string& account, const std::string& password,
    bool use_sudo, const std::string& inner_cmd,
    std::function<void(bool auth_failed, int exit_code, const std::string& output)> cb)
{
    std::string acc = use_sudo ? current_username() : sysutil::trim(account);
    if (acc.empty()) acc = "root";

    std::string wrapped =
        "printf '__XL_AUTH_OK__\\n'\n"
        "(\n" + inner_cmd + "\n)\n"
        "printf '\\n__XL_EXIT:%d__\\n' $?\n";

    std::ostringstream sh;
    sh << "XL_ACC=" << sysutil::shell_quote(acc) << "\n"
       << "XL_PW=" << sysutil::shell_quote(password) << "\n"
       << "XL_WCMD=" << sysutil::shell_quote(wrapped) << "\n";
    if (use_sudo) {
        sh << "printf '%s\\n' \"$XL_PW\" | sudo -S -k -p '' /bin/sh -c \"$XL_WCMD\" 2>&1\n";
    } else {
        sh << "if ! command -v su >/dev/null 2>&1; then\n"
           << "  echo 'su not found'\n"
           << "elif command -v python3 >/dev/null 2>&1; then\n"
           << "  printf '%s\\n' \"$XL_PW\" | python3 -c '\n"
           << "import os, pty, select, sys\n"
           << "pw = sys.stdin.readline().rstrip(\"\\n\")\n"
           << "acc, cmd = sys.argv[1], sys.argv[2]\n"
           << "pid, fd = pty.fork()\n"
           << "if pid == 0:\n"
           << "    os.execvp(\"su\", [\"su\", acc, \"-c\", cmd])\n"
           << "sent = False\n"
           << "buf = bytearray()\n"
           << "out = bytearray()\n"
           << "while True:\n"
           << "    r, _, _ = select.select([fd], [], [], 15.0)\n"
           << "    if not r:\n"
           << "        break\n"
           << "    try:\n"
           << "        d = os.read(fd, 4096)\n"
           << "    except OSError:\n"
           << "        break\n"
           << "    if not d:\n"
           << "        break\n"
           << "    if not sent:\n"
           << "        buf.extend(d)\n"
           << "        low = buf.lower()\n"
           << "        if b\"password\" in low or b\": \" in low or low.rstrip().endswith(b\":\"):\n"
           << "            os.write(fd, (pw + \"\\n\").encode())\n"
           << "            sent = True\n"
           << "            buf.clear()\n"
           << "    else:\n"
           << "        out.extend(d)\n"
           << "os.waitpid(pid, 0)\n"
           << "sys.stdout.buffer.write(out)\n"
           << "' \"$XL_ACC\" \"$XL_WCMD\" 2>&1\n"
           << "else\n"
           << "  echo 'python3 is required for su password prompt'\n"
           << "fi\n";
    }

    wm().async.run(sh.str(), [cb](const std::string& out) {
        auto auth_pos = out.find("__XL_AUTH_OK__");
        if (auth_pos == std::string::npos) {
            std::string err = out;
            err.erase(std::remove(err.begin(), err.end(), '\r'), err.end());
            err = sysutil::trim(err);
            if (cb) cb(true, 126, err.empty() ? "Authentication failed" : err);
            return;
        }
        std::string body = out.substr(auth_pos + std::strlen("__XL_AUTH_OK__"));
        body.erase(std::remove(body.begin(), body.end(), '\r'), body.end());
        int code = 1;
        auto exit_pos = body.rfind("__XL_EXIT:");
        if (exit_pos != std::string::npos) {
            code = std::atoi(body.c_str() + exit_pos + std::strlen("__XL_EXIT:"));
            body = body.substr(0, exit_pos);
        }
        if (cb) cb(false, code, sysutil::trim(body));
    });
}

class AuthModal {
public:
    std::function<void()> on_redraw;

    void set_host_window(Window win) { host_window_ = win; }

    AuthModal() {
        pass_input_.bg_color = ui::Color::hex(0x101218);
        pass_input_.font_size = 12.0;
        pass_input_.corner_radius = 6.0;
        pass_input_.set_password_mode(true);
        pass_input_.enable_reveal_toggle(true);
        pass_input_.set_placeholder("Enter password...");
        pass_input_.on_redraw = [this]() { redraw(); };
        pass_input_.on_submit = [this](const std::string&) { submit(); };
    }

    bool is_open() const { return active_; }

    void reset() {
        active_ = false;
        cancel_hover_ = false;
        ok_hover_ = false;
        pass_input_.clear(false);
        pass_input_.set_focused(false);
        action_desc_.clear();
        error_msg_.clear();
        copy_notice_.clear();
        pending_cmd_.clear();
        pending_cb_ = nullptr;
    }

    void cancel() {
        if (!active_) return;
        auto cb = std::move(pending_cb_);
        reset();
        redraw();
        if (cb) cb(125, "Authentication cancelled");
    }

    void run_privileged(const std::string& action_desc, const std::string& inner_cmd,
                        std::function<void(int exit_code, const std::string& output)> cb)
    {
        if (inner_cmd.empty()) {
            if (cb) cb(1, "Empty privileged command");
            return;
        }
        if (geteuid() == 0) {
            run_direct(false, inner_cmd, std::move(cb));
            return;
        }
        std::string probe =
            "if LC_ALL=C sudo -n true >/dev/null 2>&1; then\n"
            "  echo __XL_NOPW__\n"
            "else\n"
            "  OUT=$(LC_ALL=C sudo -n -v 2>&1)\n"
            "  case \"$OUT\" in\n"
            "    *\"may not run sudo\"*|*\"not in the sudoers\"*|*\"not allowed\"*) echo __XL_NOSUDO__ ;;\n"
            "    *\"password is required\"*|*\"a terminal is required\"*) echo __XL_SUDO__ ;;\n"
            "    *) echo __XL_UNK__ ;;\n"
            "  esac\n"
            "fi\n";
        wm().async.run(probe, [this, action_desc, inner_cmd, cb](const std::string& out) mutable {
            if (out.find("__XL_NOPW__") != std::string::npos) {
                run_direct(true, inner_cmd, std::move(cb));
                return;
            }
            if (out.find("__XL_SUDO__") != std::string::npos) {
                use_sudo_ = true;
            } else if (out.find("__XL_NOSUDO__") != std::string::npos) {
                use_sudo_ = false;
            } else {
                use_sudo_ = (access("/usr/bin/sudo", X_OK) == 0) && user_in_sudo_group();
            }
            open_prompt(action_desc, inner_cmd, std::move(cb), "");
        });
    }

    void draw(cairo_t* cr, int w, int h) {
        if (!active_) return;
        fw::Cairo c(cr);
        c.fill_rect(0, 0, w, h, ui::Color::hex(0x000000), 0.55);

        int mw = std::min(380, std::max(280, w - 32));
        int mh = 196;
        int mx = (w - mw) / 2;
        int my = (h - mh) / 2;
        r_box_ = {mx, my, mw, mh};
        r_ok_ = {mx + mw - 120, my + mh - 40, 104, 28};
        r_cancel_ = {mx + mw - 216, my + mh - 40, 88, 28};
        pass_input_.set_rect({mx + 18, my + 90, mw - 36, 30});

        c.fill_stroke_rounded_rect(mx, my, mw, mh, 10, theme::frame_bg, theme::accent, 1.5);
        c.text(mx + 18, my + 28, "Permission Required", 14.0, theme::text_active, true);

        std::string sub = error_msg_.empty() ? ("Action: " + action_desc_) : error_msg_;
        ui::Color sub_col = error_msg_.empty() ? theme::text_inactive : ui::Color::hex(0xE57373);
        cairo_save(cr);
        cairo_rectangle(cr, mx + 18, my + 34, mw - 36, 24);
        cairo_clip(cr);
        c.text(mx + 18, my + 50, copy_notice_.empty() ? sub : copy_notice_, 11.0,
               copy_notice_.empty() ? sub_col : theme::active_tokens().text_secondary);
        cairo_restore(cr);

        std::string pw_lbl = use_sudo_
            ? ("Sudo password for " + current_username())
            : "Root password (su)";
        c.text(mx + 18, my + 80, pw_lbl, 11.0, theme::text_active);
        pass_input_.draw(cr);

        ui::Color cancel_bg = cancel_hover_ ? theme::btn_neutral : ui::Color::hex(0x272A36);
        c.fill_rounded_rect(r_cancel_.x, r_cancel_.y, r_cancel_.w, r_cancel_.h, 6.0, cancel_bg);
        c.text_centered(r_cancel_, "Cancel", 11.5, theme::text_active);

        ui::Color ok_bg = ok_hover_ ? ui::Color::hex(0x4C8DF6) : theme::accent;
        c.fill_rounded_rect(r_ok_.x, r_ok_.y, r_ok_.w, r_ok_.h, 6.0, ok_bg);
        c.text_centered(r_ok_, "Authenticate", 11.5, ui::Color::hex(0xFFFFFF), true);
    }

    bool handle_xevent(Window win, XEvent& ev) {
        if (!active_) return false;
        Display* dpy = wm().dpy;

        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            pass_input_.handle_xevent(dpy, win, ev);
            return true;
        }
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape) {
                cancel();
                return true;
            }
            if (ks == XK_Return || ks == XK_KP_Enter) {
                submit();
                return true;
            }
            pass_input_.handle_xevent(dpy, win, ev);
            return true;
        }
        if (ev.type == KeyRelease) {
            pass_input_.handle_xevent(dpy, win, ev);
            return true;
        }
        if (ev.type == MotionNotify) {
            int x = ev.xmotion.x, y = ev.xmotion.y;
            bool ch = r_cancel_.contains(x, y);
            bool oh = r_ok_.contains(x, y);
            if (ch != cancel_hover_ || oh != ok_hover_) {
                cancel_hover_ = ch;
                ok_hover_ = oh;
                redraw();
            }
            pass_input_.handle_xevent(dpy, win, ev);
            return true;
        }
        if (ev.type == ButtonRelease) {
            pass_input_.handle_xevent(dpy, win, ev);
            return true;
        }
        if (ev.type == ButtonPress) {
            const std::string message_text = error_msg_.empty()
                ? ("Action: " + action_desc_) : error_msg_;
            const ui::Rect message_rect{r_box_.x + 18, r_box_.y + 34, r_box_.w - 36, 24};
            if (fw::copy_text_on_right_click(dpy, win, ev, message_rect, message_text,
                    [this]() { copy_notice_ = "copied to clipboard"; redraw(); })) return true;
            if (ev.xbutton.button == Button1) {
                int x = ev.xbutton.x, y = ev.xbutton.y;
                if (r_ok_.contains(x, y)) {
                    submit();
                    return true;
                }
                if (r_cancel_.contains(x, y)) {
                    cancel();
                    return true;
                }
                if (pass_input_.rect().contains(x, y)) {
                    pass_input_.handle_xevent(dpy, win, ev);
                    return true;
                }
            }
            return true;
        }
        return false;
    }

private:
    fw::InputBox pass_input_;
    Window host_window_ = None;
    bool active_ = false;
    bool use_sudo_ = true;
    bool cancel_hover_ = false;
    bool ok_hover_ = false;
    std::string action_desc_;
    std::string error_msg_;
    std::string copy_notice_;
    std::string pending_cmd_;
    std::function<void(int exit_code, const std::string& output)> pending_cb_;
    ui::Rect r_box_{}, r_ok_{}, r_cancel_{};

    void redraw() { if (on_redraw) on_redraw(); }

    static void run_direct(bool use_sudo_nopw, const std::string& inner_cmd,
                           std::function<void(int exit_code, const std::string& output)> cb)
    {
        std::string wrapped = "(\n" + inner_cmd + "\n)\nprintf '\\n__XL_EXIT:%d__\\n' $?\n";
        std::string cmd = use_sudo_nopw
            ? ("sudo -n /bin/sh -c " + sysutil::shell_quote(wrapped) + " 2>&1")
            : ("/bin/sh -c " + sysutil::shell_quote(wrapped) + " 2>&1");
        wm().async.run(cmd, [cb](const std::string& out) {
            std::string body = out;
            body.erase(std::remove(body.begin(), body.end(), '\r'), body.end());
            int code = 1;
            auto exit_pos = body.rfind("__XL_EXIT:");
            if (exit_pos != std::string::npos) {
                code = std::atoi(body.c_str() + exit_pos + std::strlen("__XL_EXIT:"));
                body = body.substr(0, exit_pos);
            }
            if (cb) cb(code, sysutil::trim(body));
        });
    }

    void open_prompt(const std::string& desc, const std::string& cmd,
                     std::function<void(int exit_code, const std::string& output)> cb,
                     const std::string& err_msg)
    {
        active_ = true;
        // The password field can be logically focused while the terminal still
        // owns X11 keyboard focus. Re-focus the Settings/Start Menu host when
        // the asynchronous authorization probe finally opens this modal.
        if (host_window_ != None && wm().dpy) {
            XSetInputFocus(wm().dpy, host_window_, RevertToParent, CurrentTime);
            XFlush(wm().dpy);
        }
        cancel_hover_ = false;
        ok_hover_ = false;
        action_desc_ = desc;
        pending_cmd_ = cmd;
        pending_cb_ = std::move(cb);
        error_msg_ = err_msg;
        copy_notice_.clear();
        pass_input_.clear(false);
        pass_input_.set_password_mode(true);
        pass_input_.set_focused(true);
        pass_input_.set_placeholder(use_sudo_
            ? ("Password for " + current_username() + "...")
            : "Root password (su)...");
        redraw();
    }

    void submit() {
        std::string pw = pass_input_.text();
        if (pw.empty()) {
            error_msg_ = "Password cannot be empty";
            redraw();
            return;
        }
        bool use_sudo = use_sudo_;
        std::string acc = use_sudo ? current_username() : "root";
        std::string desc = action_desc_;
        std::string cmd = pending_cmd_;
        auto cb = std::move(pending_cb_);
        reset();
        redraw();

        run_privileged_with_password(acc, pw, use_sudo, cmd,
            [this, desc, cmd, cb](bool auth_failed, int exit_code, const std::string& out) mutable {
                if (auth_failed) {
                    open_prompt(desc, cmd, std::move(cb), out);
                    return;
                }
                if (cb) cb(exit_code, out);
            });
        std::fill(pw.begin(), pw.end(), '\0');
    }
};

} // namespace xlight::services
