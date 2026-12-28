// popup_network.hpp - OS Network Manager detector + wired / connected Wi-Fi / Wi-Fi scanner popup.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <algorithm>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "settings_ui.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class NetworkPopup : public PopupBase {
public:
    enum class NMType { NetworkManager, Iwd, ConnMan, SystemdNetworkd, Raw };

    struct WiredIf {
        std::string iface;
        bool connected = false;
        bool enabled = false;
        std::string details;
        bool show_settings = false;
    };
    struct WifiNet {
        std::string ssid;
        int signal = 0;
        std::string security;
        bool in_use = false;
        std::string details;
        bool show_settings = false;
    };

private:
    Window w_ = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_ = false;
    int pw = 360, ph = 430;
    static constexpr int HDR_H = 44;

    NMType nm = NMType::Raw;
    std::string nm_label = "System";
    bool scanning = false;
    int scroll_y = 0;
    int total_h = 0;

    std::vector<WiredIf> wired;
    std::string wifi_iface;
    std::vector<WifiNet> wifis;

    // Optional inline password prompt for connecting to secured Wi-Fi
    bool prompt_pw = false;
    std::string target_ssid;
    fw::InputBox pw_box;

    struct HitBtn {
        ui::Rect r;
        std::function<void()> action;
        bool hovered = false;
    };
    std::vector<HitBtn> buttons;
    ui::Rect r_rescan{}, r_pw_connect{}, r_pw_cancel{};

public:
    NetworkPopup() {
        pw_box.set_placeholder("Wi-Fi Password...");
        pw_box.set_password_mode(true);
        pw_box.enable_reveal_toggle(true);
        pw_box.on_redraw = [this]() { if (cv) cv->invalidate_all(); };
        pw_box.on_submit = [this](const std::string&) { submit_wifi_password(); };
    }
    ~NetworkPopup() override { close(); }

    Window win() const override { return w_; }
    bool is_open() const override { return open_; }

    void toggle(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (open_) { wm().close_popup(this); return; }
        detect_nm();
        scroll_y = 0;
        prompt_pw = false;
        pw_box.clear(false);
        pw_box.set_password_mode(true);
        pw_box.set_placeholder("Wi-Fi Password...");
        pw_box.set_focused(false);

        auto& api = wm();
        int x = std::clamp(anchor_cx - pw / 2, 8, std::max(8, api.scr_w - pw - 8));
        int y = (side == TaskbarSide::Bottom) ? (anchor_y - ph - 8) : (anchor_y + 8);
        y = std::clamp(y, 8, std::max(8, api.scr_h - ph - 8));

        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
        w_ = XCreateWindow(api.dpy, api.root, x, y, (unsigned)pw, (unsigned)ph, 1,
                           ui::ctx().depth, InputOutput, ui::ctx().vis,
                           CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        cv = std::make_unique<ui::Canvas>(w_, pw, ph);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        XMapRaised(api.dpy, w_);
        open_ = true;
        api.open_popup(this, true);
        refresh_async(false);
    }

    void close() override {
        if (!open_) return;
        open_ = false;
        prompt_pw = false;
        pw_box.clear(false);
        pw_box.set_focused(false);
        cv.reset();
        if (w_) { XDestroyWindow(wm().dpy, w_); w_ = 0; }
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_) return false;
        if (ev.type == Expose && ev.xexpose.window == w_ && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (prompt_pw && (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear)) {
            return pw_box.handle_xevent(wm().dpy, w_, ev);
        }
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (prompt_pw) {
                if (pw_box.handle_xevent(wm().dpy, w_, ev)) return true;
                if (ks == XK_Escape) {
                    pw_box.clear(false);
                    pw_box.set_focused(false);
                    prompt_pw = false;
                    if (cv) cv->invalidate_all();
                    return true;
                }
                return true;
            }
            if (ks == XK_Escape) { wm().close_popup(this); return true; }
            return true;
        }
        if (prompt_pw &&
            (ev.type == ButtonPress || ev.type == ButtonRelease || ev.type == MotionNotify)) {
            if (pw_box.handle_xevent(wm().dpy, w_, ev)) return true;
            if (ev.type == ButtonPress && ev.xbutton.button == Button1 &&
                !pw_box.rect().contains(ev.xbutton.x, ev.xbutton.y)) pw_box.set_focused(false);
        }
        if (ev.type == MotionNotify && ev.xmotion.window == w_) {
            bool changed = false;
            for (auto& b : buttons) {
                bool h = b.r.contains(ev.xmotion.x, ev.xmotion.y);
                if (h != b.hovered) { b.hovered = h; changed = true; }
            }
            if (changed && cv) cv->invalidate_all();
            return true;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == w_) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (x < 0 || y < 0 || x >= pw || y >= ph) { wm().close_popup(this); return true; }
            if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                int max_s = std::max(0, total_h - (ph - HDR_H));
                scroll_y = std::clamp(scroll_y + (ev.xbutton.button == Button4 ? -30 : 30), 0, max_s);
                if (cv) cv->invalidate_all();
                return true;
            }
            if (ev.xbutton.button == Button1) {
                if (r_rescan.contains(x, y)) { refresh_async(true); return true; }
                if (prompt_pw) {
                    if (r_pw_connect.contains(x, y)) { submit_wifi_password(); return true; }
                    if (r_pw_cancel.contains(x, y)) {
                        pw_box.clear(false); pw_box.set_focused(false); prompt_pw = false;
                        if (cv) cv->invalidate_all();
                        return true;
                    }
                    return true;
                }
                for (auto& b : buttons) {
                    if (b.r.contains(x, y) && b.action) { b.action(); return true; }
                }
            }
            return true;
        }
        return false;
    }

private:
    void detect_nm() {
        if (system("pgrep -x NetworkManager >/dev/null 2>&1") == 0 &&
            system("command -v nmcli >/dev/null 2>&1") == 0) {
            nm = NMType::NetworkManager; nm_label = "NetworkManager";
        } else if (system("pgrep -x iwd >/dev/null 2>&1") == 0 &&
                   system("command -v iwctl >/dev/null 2>&1") == 0) {
            nm = NMType::Iwd; nm_label = "iwd";
        } else if (system("pgrep -x connmand >/dev/null 2>&1") == 0 &&
                   system("command -v connmanctl >/dev/null 2>&1") == 0) {
            nm = NMType::ConnMan; nm_label = "ConnMan";
        } else if (system("pgrep -x wickedd >/dev/null 2>&1 || systemctl is-active wicked.service >/dev/null 2>&1 || systemctl is-active wickedd.service >/dev/null 2>&1") == 0) {
            nm = NMType::Raw; nm_label = "Wicked";
        } else if (system("systemctl is-active systemd-networkd >/dev/null 2>&1") == 0) {
            nm = NMType::SystemdNetworkd; nm_label = "systemd-networkd";
        } else if (system("command -v ifquery >/dev/null 2>&1 && [ -x /etc/init.d/networking ] && ifquery --list 2>/dev/null | grep -qv '^lo
    }

    void refresh_async(bool rescan) {
        scanning = true;
        if (cv) cv->invalidate_all();

        // Gather wired + wifi status in one non-blocking shell script
        std::string cmd;
        if (nm == NMType::NetworkManager) {
            cmd = "echo '===DEV==='; nmcli -t -f DEVICE,TYPE,STATE,CONNECTION dev status 2>/dev/null; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null; "
                  "echo '===WIFI==='; nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list " +
                  std::string(rescan ? "--rescan yes" : "--rescan auto") + " 2>/dev/null";
        } else if (nm == NMType::Iwd) {
            cmd = "echo '===SYSNET==='; for d in /sys/class/net/*; do n=$(basename $d); echo \"$n:$(cat $d/operstate 2>/dev/null):$(cat $d/address 2>/dev/null)\"; done; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null; "
                  "echo '===IWCTL==='; iwctl station list 2>/dev/null";
        } else {
            cmd = "echo '===SYSNET==='; for d in /sys/class/net/*; do n=$(basename $d); echo \"$n:$(cat $d/operstate 2>/dev/null):$(cat $d/address 2>/dev/null)\"; done; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null";
        }

        wm().async.run(cmd, [this](const std::string& out) {
            parse_refresh(out);
            scanning = false;
            if (open_ && cv) cv->invalidate_all();
        });
    }

    static std::vector<std::string> split_escaped(const std::string& s, char sep) {
        std::vector<std::string> out;
        std::string cur;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '\\' && i + 1 < s.size()) { cur += s[++i]; }
            else if (s[i] == sep) { out.push_back(cur); cur.clear(); }
            else cur += s[i];
        }
        out.push_back(cur);
        return out;
    }

    void parse_refresh(const std::string& out) {
        std::map<std::string, bool> old_wired_set;
        for (auto& w : wired) old_wired_set[w.iface] = w.show_settings;
        std::map<std::string, bool> old_wifi_set;
        for (auto& w : wifis) old_wifi_set[w.ssid] = w.show_settings;

        wired.clear();
        wifis.clear();
        wifi_iface.clear();

        std::map<std::string, std::string> ip_map;
        std::istringstream iss(out);
        std::string line, sec;
        while (std::getline(iss, line)) {
            if (line.rfind("===", 0) == 0) { sec = line; continue; }
            if (sec == "===IP===") {
                std::istringstream ls(line);
                std::string idx, ifn, fam, addr;
                ls >> idx >> ifn >> fam >> addr;
                if (!ifn.empty() && !addr.empty()) ip_map[ifn] = addr;
            } else if (sec == "===DEV===") {
                auto cols = split_escaped(line, ':');
                if (cols.size() >= 3) {
                    if (cols[1] == "ethernet") {
                        WiredIf w;
                        w.iface = cols[0];
                        w.connected = (cols[2] == "connected");
                        w.enabled = (cols[2] != "unavailable" && cols[2] != "unmanaged" && cols[2] != "disconnected");
                        if (cols[2] == "connecting") w.enabled = true;
                        w.show_settings = old_wired_set[w.iface];
                        w.details = "State: " + cols[2];
                        wired.push_back(std::move(w));
                    } else if (cols[1] == "wifi") {
                        wifi_iface = cols[0];
                    }
                }
            } else if (sec == "===SYSNET===") {
                auto cols = split_escaped(line, ':');
                if (cols.size() >= 2 && cols[0] != "lo") {
                    if (cols[0].rfind("wl", 0) == 0) {
                        wifi_iface = cols[0];
                    } else if (cols[0].rfind("en", 0) == 0 || cols[0].rfind("eth", 0) == 0) {
                        WiredIf w;
                        w.iface = cols[0];
                        w.connected = (cols[1] == "up");
                        w.enabled = (cols[1] == "up");
                        w.show_settings = old_wired_set[w.iface];
                        w.details = "State: " + cols[1] + (cols.size() > 2 ? "  MAC: " + cols[2] : "");
                        wired.push_back(std::move(w));
                    }
                }
            } else if (sec == "===WIFI===") {
                auto cols = split_escaped(line, ':');
                if (cols.size() >= 4) {
                    std::string ssid = cols[1];
                    if (ssid.empty()) continue;
                    bool in_use = (cols[0] == "*");
                    int sig = std::atoi(cols[2].c_str());
                    std::string sec_str = cols[3];
                    bool dup = false;
                    for (auto& existing : wifis) {
                        if (existing.ssid == ssid) {
                            if (in_use) existing.in_use = true;
                            existing.signal = std::max(existing.signal, sig);
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        WifiNet net{ssid, sig, sec_str, in_use, "", old_wifi_set[ssid]};
                        net.details = "Security: " + (sec_str.empty() ? "Open" : sec_str);
                        wifis.push_back(std::move(net));
                    }
                }
            }
        }
        for (auto& w : wired) {
            if (ip_map.count(w.iface)) w.details += "  IP: " + ip_map[w.iface];
        }
        for (auto& net : wifis) {
            if (net.in_use && !wifi_iface.empty() && ip_map.count(wifi_iface)) {
                net.details += "  IP: " + ip_map[wifi_iface];
            }
        }
        // Sort available Wi-Fi by signal descending (keep in_use separated in draw)
        std::sort(wifis.begin(), wifis.end(), [](const WifiNet& a, const WifiNet& b) {
            if (a.in_use != b.in_use) return a.in_use > b.in_use;
            return a.signal > b.signal;
        });
    }

    void toggle_wired(const WiredIf& w) {
        std::string cmd;
        if (nm == NMType::NetworkManager) {
            cmd = std::string("nmcli device ") + (w.connected ? "disconnect " : "connect ") + sysutil::shell_quote(w.iface);
        } else {
            cmd = std::string("ip link set ") + sysutil::shell_quote(w.iface) + (w.connected ? " down" : " up");
        }
        wm().async.run(cmd, [this](const std::string&) { if (open_) refresh_async(false); });
    }

    void disconnect_wifi() {
        std::string cmd;
        if (nm == NMType::NetworkManager && !wifi_iface.empty()) {
            cmd = "nmcli device disconnect " + sysutil::shell_quote(wifi_iface);
        } else if (nm == NMType::Iwd && !wifi_iface.empty()) {
            cmd = "iwctl station " + sysutil::shell_quote(wifi_iface) + " disconnect";
        }
        if (!cmd.empty()) {
            wm().async.run(cmd, [this](const std::string&) { if (open_) refresh_async(false); });
        }
    }

    void submit_wifi_password() {
        if (!prompt_pw) return;
        std::string ssid = target_ssid;
        std::string secret = pw_box.text();
        pw_box.clear(false);
        pw_box.set_focused(false);
        prompt_pw = false;
        connect_wifi(ssid, secret);
        if (!secret.empty()) {
            volatile char* q = &secret[0];
            for (size_t i = 0; i < secret.size(); ++i) q[i] = 0;
        }
        if (cv) cv->invalidate_all();
    }

    void connect_wifi(const std::string& ssid, const std::string& password = "") {
        const bool password_supplied = !password.empty();
        std::string cmd;
        if (nm == NMType::NetworkManager) {
            cmd = "nmcli dev wifi connect " + sysutil::shell_quote(ssid);
            if (!password.empty()) cmd += " password " + sysutil::shell_quote(password);
        } else if (nm == NMType::Iwd && !wifi_iface.empty()) {
            if (!password.empty())
                cmd = "iwctl --passphrase " + sysutil::shell_quote(password) + " station " +
                      sysutil::shell_quote(wifi_iface) + " connect " + sysutil::shell_quote(ssid);
            else
                cmd = "iwctl station " + sysutil::shell_quote(wifi_iface) + " connect " + sysutil::shell_quote(ssid);
        }
        if (cmd.empty()) return;
        scanning = true;
        if (cv) cv->invalidate_all();
        // Do not retain a second plaintext copy of the entered secret in the
        // asynchronous completion callback. The child shell still receives
        // the command required by the current (pre-SecretAgent) backend path.
        wm().async.run(cmd, [this, ssid, password_supplied](const std::string& out) {
            if (open_ && !password_supplied &&
                (out.find("Secrets were required") != std::string::npos ||
                 out.find("password") != std::string::npos)) {
                target_ssid = ssid;
                pw_box.clear(false);
                pw_box.set_password_mode(true);
                pw_box.set_rect({16, HDR_H + 50, pw - 32, 34});
                pw_box.set_focused(true);
                prompt_pw = true;
                scanning = false;
                if (cv) cv->invalidate_all();
                return;
            }
            if (open_) refresh_async(false);
        });
    }

    void draw_btn(cairo_t* cr, const ui::Rect& r, const char* txt, const ui::Color& bg, std::function<void()> cb) {
        buttons.push_back({r, std::move(cb), false});
        fw::Cairo c(cr);
        c.fill_rounded_rect(r.x, r.y, r.w, r.h, 5, bg);
        const std::string shown = lang::translate(txt ? txt : "");
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10.5);
        cairo_text_extents_t te; cairo_text_extents(cr, shown.c_str(), &te);
        c.set_color(theme::text_active);
        c.show_text_raw(r.x + (r.w - te.width) / 2.0, r.y + (r.h + te.height) / 2.0 - 1, shown);
    }

    void draw(cairo_t* cr) {
        buttons.clear();
        fw::Cairo c(cr);
        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        // Header
        c.fill_rect(0, 0, pw, HDR_H, theme::title_active);
        c.fill_rect(0, HDR_H - 1, pw, 1, theme::border_inactive);

        c.text(14, 27, "Network  (" + nm_label + ")", 13.0, theme::text_active, true);

        r_rescan = {pw - 76, 10, 64, 24};
        c.fill_rounded_rect(r_rescan.x, r_rescan.y, r_rescan.w, r_rescan.h, 5,
                            scanning ? theme::btn_neutral : theme::accent);
        c.text(r_rescan.x + (scanning ? 8 : 14), r_rescan.y + 16,
               scanning ? "Scan..." : "Scan", 11.0, theme::text_active, true);

        if (prompt_pw) {
            c.text(16, HDR_H + 34, "Password for " + target_ssid, 12.5, theme::text_active, true);
            pw_box.set_rect({16, HDR_H + 50, pw - 32, 34});
            pw_box.draw(cr);
            r_pw_connect = {16, HDR_H + 96, 100, 30};
            r_pw_cancel  = {126, HDR_H + 96, 84, 30};
            draw_btn(cr, r_pw_connect, "Connect", theme::accent, nullptr);
            draw_btn(cr, r_pw_cancel,  "Cancel",  theme::btn_neutral, nullptr);
            return;
        }

        cairo_save(cr);
        cairo_rectangle(cr, 0, HDR_H, pw, ph - HDR_H);
        cairo_clip(cr);

        int y = HDR_H + 10 - scroll_y;

        // 1. Wired section on top
        bool any_wired = !wired.empty();
        if (any_wired) {
            c.text(14, y + 12, "Wired", 11.0, theme::accent, true);
            y += 20;

            for (size_t i = 0; i < wired.size(); i++) {
                const auto& w = wired[i];
                c.fill_rounded_rect(10, y, pw - 20, 38, 6, theme::title_inactive);

                c.text(18, y + 23, w.iface + (w.connected ? "  (Connected)" : ""),
                       12.0, w.connected ? theme::text_active : theme::text_inactive, true);

                draw_btn(cr, {pw - 118, y + 7, 68, 24}, w.connected ? "Disable" : "Enable",
                         w.connected ? theme::btn_close : theme::accent,
                         [this, w]() { toggle_wired(w); });

                ui::Rect r_set{pw - 44, y + 7, 26, 24};
                buttons.push_back({r_set, [this, i]() {
                    if (i < wired.size()) { wired[i].show_settings = !wired[i].show_settings; if (cv) cv->invalidate_all(); }
                }, false});
                c.fill_rounded_rect(r_set.x, r_set.y, r_set.w, r_set.h, 5, theme::btn_neutral);
                SettingsView::draw_gear_icon(cr, r_set.x + 13, r_set.y + 12, 6.5, theme::text_active);
                y += 42;

                if (w.show_settings) {
                    c.text(18, y + 12, w.details, 10.5, theme::text_inactive, false);
                    y += 20;
                }
            }
            y += 6;
        }

        // 2. Connected Wi-Fi below wired
        for (size_t i = 0; i < wifis.size(); i++) {
            if (!wifis[i].in_use) continue;
            c.text(14, y + 12, "Connected Wi-Fi", 11.0, theme::accent, true);
            y += 20;

            const auto& net = wifis[i];
            c.fill_rounded_rect(10, y, pw - 20, 38, 6, ui::Color::hex(0x1E2634));

            c.text(18, y + 23, net.ssid + " (" + std::to_string(net.signal) + "%)",
                   12.0, theme::text_active, true);

            draw_btn(cr, {pw - 126, y + 7, 76, 24}, "Disconnect", theme::btn_close,
                     [this]() { disconnect_wifi(); });

            ui::Rect r_set{pw - 44, y + 7, 26, 24};
            buttons.push_back({r_set, [this, i]() {
                if (i < wifis.size()) { wifis[i].show_settings = !wifis[i].show_settings; if (cv) cv->invalidate_all(); }
            }, false});
            c.fill_rounded_rect(r_set.x, r_set.y, r_set.w, r_set.h, 5, theme::btn_neutral);
            SettingsView::draw_gear_icon(cr, r_set.x + 13, r_set.y + 12, 6.5, theme::text_active);
            y += 42;

            if (net.show_settings) {
                c.text(18, y + 12, net.details, 10.5, theme::text_inactive, false);
                y += 20;
            }
            y += 6;
            break;
        }

        // 3. Available Wi-Fi Networks
        c.text(14, y + 12, "Wi-Fi Networks", 11.0, theme::accent, true);
        y += 20;

        bool any_avail = false;
        for (size_t i = 0; i < wifis.size(); i++) {
            const auto& net = wifis[i];
            if (net.in_use) continue;
            any_avail = true;
            if (y + 34 >= HDR_H && y <= ph) {
                c.fill_rounded_rect(10, y, pw - 20, 34, 6, theme::title_inactive);

                c.text(18, y + 21, net.ssid, 12.0, theme::text_active, false);
                c.text(pw - 118, y + 21, std::to_string(net.signal) + "%", 10.5, theme::text_inactive, false);

                std::string ssid = net.ssid;
                draw_btn(cr, {pw - 82, y + 5, 64, 24}, "Connect", theme::accent,
                         [this, ssid]() { connect_wifi(ssid); });
            }
            y += 38;
        }
        if (!any_avail) {
            c.text(16, y + 16, scanning ? "Searching for networks..." : "No Wi-Fi networks found",
                   12.0, theme::text_inactive, false);
            y += 28;
        }
        total_h = (y + scroll_y) - HDR_H + 12;
        cairo_restore(cr);
    }
};") == 0) {
            nm = NMType::Raw; nm_label = "ifupdown";
        } else {
            nm = NMType::Raw; nm_label = "Linux Net";
        }
    }

    void refresh_async(bool rescan) {
        scanning = true;
        if (cv) cv->invalidate_all();

        // Gather wired + wifi status in one non-blocking shell script
        std::string cmd;
        if (nm == NMType::NetworkManager) {
            cmd = "echo '===DEV==='; nmcli -t -f DEVICE,TYPE,STATE,CONNECTION dev status 2>/dev/null; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null; "
                  "echo '===WIFI==='; nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list " +
                  std::string(rescan ? "--rescan yes" : "--rescan auto") + " 2>/dev/null";
        } else if (nm == NMType::Iwd) {
            cmd = "echo '===SYSNET==='; for d in /sys/class/net/*; do n=$(basename $d); echo \"$n:$(cat $d/operstate 2>/dev/null):$(cat $d/address 2>/dev/null)\"; done; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null; "
                  "echo '===IWCTL==='; iwctl station list 2>/dev/null";
        } else {
            cmd = "echo '===SYSNET==='; for d in /sys/class/net/*; do n=$(basename $d); echo \"$n:$(cat $d/operstate 2>/dev/null):$(cat $d/address 2>/dev/null)\"; done; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null";
        }

        wm().async.run(cmd, [this](const std::string& out) {
            parse_refresh(out);
            scanning = false;
            if (open_ && cv) cv->invalidate_all();
        });
    }

    static std::vector<std::string> split_escaped(const std::string& s, char sep) {
        std::vector<std::string> out;
        std::string cur;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '\\' && i + 1 < s.size()) { cur += s[++i]; }
            else if (s[i] == sep) { out.push_back(cur); cur.clear(); }
            else cur += s[i];
        }
        out.push_back(cur);
        return out;
    }

    void parse_refresh(const std::string& out) {
        std::map<std::string, bool> old_wired_set;
        for (auto& w : wired) old_wired_set[w.iface] = w.show_settings;
        std::map<std::string, bool> old_wifi_set;
        for (auto& w : wifis) old_wifi_set[w.ssid] = w.show_settings;

        wired.clear();
        wifis.clear();
        wifi_iface.clear();

        std::map<std::string, std::string> ip_map;
        std::istringstream iss(out);
        std::string line, sec;
        while (std::getline(iss, line)) {
            if (line.rfind("===", 0) == 0) { sec = line; continue; }
            if (sec == "===IP===") {
                std::istringstream ls(line);
                std::string idx, ifn, fam, addr;
                ls >> idx >> ifn >> fam >> addr;
                if (!ifn.empty() && !addr.empty()) ip_map[ifn] = addr;
            } else if (sec == "===DEV===") {
                auto cols = split_escaped(line, ':');
                if (cols.size() >= 3) {
                    if (cols[1] == "ethernet") {
                        WiredIf w;
                        w.iface = cols[0];
                        w.connected = (cols[2] == "connected");
                        w.enabled = (cols[2] != "unavailable" && cols[2] != "unmanaged" && cols[2] != "disconnected");
                        if (cols[2] == "connecting") w.enabled = true;
                        w.show_settings = old_wired_set[w.iface];
                        w.details = "State: " + cols[2];
                        wired.push_back(std::move(w));
                    } else if (cols[1] == "wifi") {
                        wifi_iface = cols[0];
                    }
                }
            } else if (sec == "===SYSNET===") {
                auto cols = split_escaped(line, ':');
                if (cols.size() >= 2 && cols[0] != "lo") {
                    if (cols[0].rfind("wl", 0) == 0) {
                        wifi_iface = cols[0];
                    } else if (cols[0].rfind("en", 0) == 0 || cols[0].rfind("eth", 0) == 0) {
                        WiredIf w;
                        w.iface = cols[0];
                        w.connected = (cols[1] == "up");
                        w.enabled = (cols[1] == "up");
                        w.show_settings = old_wired_set[w.iface];
                        w.details = "State: " + cols[1] + (cols.size() > 2 ? "  MAC: " + cols[2] : "");
                        wired.push_back(std::move(w));
                    }
                }
            } else if (sec == "===WIFI===") {
                auto cols = split_escaped(line, ':');
                if (cols.size() >= 4) {
                    std::string ssid = cols[1];
                    if (ssid.empty()) continue;
                    bool in_use = (cols[0] == "*");
                    int sig = std::atoi(cols[2].c_str());
                    std::string sec_str = cols[3];
                    bool dup = false;
                    for (auto& existing : wifis) {
                        if (existing.ssid == ssid) {
                            if (in_use) existing.in_use = true;
                            existing.signal = std::max(existing.signal, sig);
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        WifiNet net{ssid, sig, sec_str, in_use, "", old_wifi_set[ssid]};
                        net.details = "Security: " + (sec_str.empty() ? "Open" : sec_str);
                        wifis.push_back(std::move(net));
                    }
                }
            }
        }
        for (auto& w : wired) {
            if (ip_map.count(w.iface)) w.details += "  IP: " + ip_map[w.iface];
        }
        for (auto& net : wifis) {
            if (net.in_use && !wifi_iface.empty() && ip_map.count(wifi_iface)) {
                net.details += "  IP: " + ip_map[wifi_iface];
            }
        }
        // Sort available Wi-Fi by signal descending (keep in_use separated in draw)
        std::sort(wifis.begin(), wifis.end(), [](const WifiNet& a, const WifiNet& b) {
            if (a.in_use != b.in_use) return a.in_use > b.in_use;
            return a.signal > b.signal;
        });
    }

    void toggle_wired(const WiredIf& w) {
        std::string cmd;
        if (nm == NMType::NetworkManager) {
            cmd = std::string("nmcli device ") + (w.connected ? "disconnect " : "connect ") + sysutil::shell_quote(w.iface);
        } else {
            cmd = std::string("ip link set ") + sysutil::shell_quote(w.iface) + (w.connected ? " down" : " up");
        }
        wm().async.run(cmd, [this](const std::string&) { if (open_) refresh_async(false); });
    }

    void disconnect_wifi() {
        std::string cmd;
        if (nm == NMType::NetworkManager && !wifi_iface.empty()) {
            cmd = "nmcli device disconnect " + sysutil::shell_quote(wifi_iface);
        } else if (nm == NMType::Iwd && !wifi_iface.empty()) {
            cmd = "iwctl station " + sysutil::shell_quote(wifi_iface) + " disconnect";
        }
        if (!cmd.empty()) {
            wm().async.run(cmd, [this](const std::string&) { if (open_) refresh_async(false); });
        }
    }

    void submit_wifi_password() {
        if (!prompt_pw) return;
        std::string ssid = target_ssid;
        std::string secret = pw_box.text();
        pw_box.clear(false);
        pw_box.set_focused(false);
        prompt_pw = false;
        connect_wifi(ssid, secret);
        if (!secret.empty()) {
            volatile char* q = &secret[0];
            for (size_t i = 0; i < secret.size(); ++i) q[i] = 0;
        }
        if (cv) cv->invalidate_all();
    }

    void connect_wifi(const std::string& ssid, const std::string& password = "") {
        const bool password_supplied = !password.empty();
        std::string cmd;
        if (nm == NMType::NetworkManager) {
            cmd = "nmcli dev wifi connect " + sysutil::shell_quote(ssid);
            if (!password.empty()) cmd += " password " + sysutil::shell_quote(password);
        } else if (nm == NMType::Iwd && !wifi_iface.empty()) {
            if (!password.empty())
                cmd = "iwctl --passphrase " + sysutil::shell_quote(password) + " station " +
                      sysutil::shell_quote(wifi_iface) + " connect " + sysutil::shell_quote(ssid);
            else
                cmd = "iwctl station " + sysutil::shell_quote(wifi_iface) + " connect " + sysutil::shell_quote(ssid);
        }
        if (cmd.empty()) return;
        scanning = true;
        if (cv) cv->invalidate_all();
        // Do not retain a second plaintext copy of the entered secret in the
        // asynchronous completion callback. The child shell still receives
        // the command required by the current (pre-SecretAgent) backend path.
        wm().async.run(cmd, [this, ssid, password_supplied](const std::string& out) {
            if (open_ && !password_supplied &&
                (out.find("Secrets were required") != std::string::npos ||
                 out.find("password") != std::string::npos)) {
                target_ssid = ssid;
                pw_box.clear(false);
                pw_box.set_password_mode(true);
                pw_box.set_rect({16, HDR_H + 50, pw - 32, 34});
                pw_box.set_focused(true);
                prompt_pw = true;
                scanning = false;
                if (cv) cv->invalidate_all();
                return;
            }
            if (open_) refresh_async(false);
        });
    }

    void draw_btn(cairo_t* cr, const ui::Rect& r, const char* txt, const ui::Color& bg, std::function<void()> cb) {
        buttons.push_back({r, std::move(cb), false});
        fw::Cairo c(cr);
        c.fill_rounded_rect(r.x, r.y, r.w, r.h, 5, bg);
        const std::string shown = lang::translate(txt ? txt : "");
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10.5);
        cairo_text_extents_t te; cairo_text_extents(cr, shown.c_str(), &te);
        c.set_color(theme::text_active);
        c.show_text_raw(r.x + (r.w - te.width) / 2.0, r.y + (r.h + te.height) / 2.0 - 1, shown);
    }

    void draw(cairo_t* cr) {
        buttons.clear();
        fw::Cairo c(cr);
        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        // Header
        c.fill_rect(0, 0, pw, HDR_H, theme::title_active);
        c.fill_rect(0, HDR_H - 1, pw, 1, theme::border_inactive);

        c.text(14, 27, "Network  (" + nm_label + ")", 13.0, theme::text_active, true);

        r_rescan = {pw - 76, 10, 64, 24};
        c.fill_rounded_rect(r_rescan.x, r_rescan.y, r_rescan.w, r_rescan.h, 5,
                            scanning ? theme::btn_neutral : theme::accent);
        c.text(r_rescan.x + (scanning ? 8 : 14), r_rescan.y + 16,
               scanning ? "Scan..." : "Scan", 11.0, theme::text_active, true);

        if (prompt_pw) {
            c.text(16, HDR_H + 34, "Password for " + target_ssid, 12.5, theme::text_active, true);
            pw_box.set_rect({16, HDR_H + 50, pw - 32, 34});
            pw_box.draw(cr);
            r_pw_connect = {16, HDR_H + 96, 100, 30};
            r_pw_cancel  = {126, HDR_H + 96, 84, 30};
            draw_btn(cr, r_pw_connect, "Connect", theme::accent, nullptr);
            draw_btn(cr, r_pw_cancel,  "Cancel",  theme::btn_neutral, nullptr);
            return;
        }

        cairo_save(cr);
        cairo_rectangle(cr, 0, HDR_H, pw, ph - HDR_H);
        cairo_clip(cr);

        int y = HDR_H + 10 - scroll_y;

        // 1. Wired section on top
        bool any_wired = !wired.empty();
        if (any_wired) {
            c.text(14, y + 12, "Wired", 11.0, theme::accent, true);
            y += 20;

            for (size_t i = 0; i < wired.size(); i++) {
                const auto& w = wired[i];
                c.fill_rounded_rect(10, y, pw - 20, 38, 6, theme::title_inactive);

                c.text(18, y + 23, w.iface + (w.connected ? "  (Connected)" : ""),
                       12.0, w.connected ? theme::text_active : theme::text_inactive, true);

                draw_btn(cr, {pw - 118, y + 7, 68, 24}, w.connected ? "Disable" : "Enable",
                         w.connected ? theme::btn_close : theme::accent,
                         [this, w]() { toggle_wired(w); });

                ui::Rect r_set{pw - 44, y + 7, 26, 24};
                buttons.push_back({r_set, [this, i]() {
                    if (i < wired.size()) { wired[i].show_settings = !wired[i].show_settings; if (cv) cv->invalidate_all(); }
                }, false});
                c.fill_rounded_rect(r_set.x, r_set.y, r_set.w, r_set.h, 5, theme::btn_neutral);
                SettingsView::draw_gear_icon(cr, r_set.x + 13, r_set.y + 12, 6.5, theme::text_active);
                y += 42;

                if (w.show_settings) {
                    c.text(18, y + 12, w.details, 10.5, theme::text_inactive, false);
                    y += 20;
                }
            }
            y += 6;
        }

        // 2. Connected Wi-Fi below wired
        for (size_t i = 0; i < wifis.size(); i++) {
            if (!wifis[i].in_use) continue;
            c.text(14, y + 12, "Connected Wi-Fi", 11.0, theme::accent, true);
            y += 20;

            const auto& net = wifis[i];
            c.fill_rounded_rect(10, y, pw - 20, 38, 6, ui::Color::hex(0x1E2634));

            c.text(18, y + 23, net.ssid + " (" + std::to_string(net.signal) + "%)",
                   12.0, theme::text_active, true);

            draw_btn(cr, {pw - 126, y + 7, 76, 24}, "Disconnect", theme::btn_close,
                     [this]() { disconnect_wifi(); });

            ui::Rect r_set{pw - 44, y + 7, 26, 24};
            buttons.push_back({r_set, [this, i]() {
                if (i < wifis.size()) { wifis[i].show_settings = !wifis[i].show_settings; if (cv) cv->invalidate_all(); }
            }, false});
            c.fill_rounded_rect(r_set.x, r_set.y, r_set.w, r_set.h, 5, theme::btn_neutral);
            SettingsView::draw_gear_icon(cr, r_set.x + 13, r_set.y + 12, 6.5, theme::text_active);
            y += 42;

            if (net.show_settings) {
                c.text(18, y + 12, net.details, 10.5, theme::text_inactive, false);
                y += 20;
            }
            y += 6;
            break;
        }

        // 3. Available Wi-Fi Networks
        c.text(14, y + 12, "Wi-Fi Networks", 11.0, theme::accent, true);
        y += 20;

        bool any_avail = false;
        for (size_t i = 0; i < wifis.size(); i++) {
            const auto& net = wifis[i];
            if (net.in_use) continue;
            any_avail = true;
            if (y + 34 >= HDR_H && y <= ph) {
                c.fill_rounded_rect(10, y, pw - 20, 34, 6, theme::title_inactive);

                c.text(18, y + 21, net.ssid, 12.0, theme::text_active, false);
                c.text(pw - 118, y + 21, std::to_string(net.signal) + "%", 10.5, theme::text_inactive, false);

                std::string ssid = net.ssid;
                draw_btn(cr, {pw - 82, y + 5, 64, 24}, "Connect", theme::accent,
                         [this, ssid]() { connect_wifi(ssid); });
            }
            y += 38;
        }
        if (!any_avail) {
            c.text(16, y + 16, scanning ? "Searching for networks..." : "No Wi-Fi networks found",
                   12.0, theme::text_inactive, false);
            y += 28;
        }
        total_h = (y + scroll_y) - HDR_H + 12;
        cairo_restore(cr);
    }
};