// popup_network.hpp - independent Linux wired-network and Wi-Fi provider popup.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <dirent.h>
#include <algorithm>
#include <cctype>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "settings_ui.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"
#include "network_manager.hpp"

class NetworkPopup : public PopupBase {
public:
    enum class NMType { NetworkManager, ConnMan, SystemdNetworkd, Wicked, Ifupdown, Raw };
    enum class WifiType { Unavailable, NetworkManager, Iwd, ConnMan };

    struct WiredIf {
        std::string iface;
        bool connected = false;
        bool enabled = false;
        std::string details;
        bool show_settings = false;
        bool can_toggle = true;
    };
    struct WifiNet {
        std::string ssid;
        int signal = 0;
        std::string security;
        bool in_use = false;
        std::string details;
        bool show_settings = false;
        std::string service_id;
    };

private:
    Window w_ = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_ = false;
    int pw = 360, ph = 430;
    static constexpr int HDR_H = 50;

    NMType nm = NMType::Raw;
    WifiType wifi_manager = WifiType::Unavailable;
    std::string nm_label = "Linux networking";
    bool scanning = false;
    std::string refresh_stream_buffer_;
    int scroll_y = 0;
    int total_h = 0;

    std::vector<WiredIf> wired;
    std::string wifi_iface;
    std::vector<WifiNet> wifis;

    // NetworkManager's SecretAgent owns the secure password round-trip. The
    // password is returned to NetworkManager over D-Bus, never placed in argv.
    xlight::network::NetworkManagerProvider network_manager_;
    bool network_manager_initialized_ = false;
    bool secret_agent_ready_snapshot_ = false;
    std::string status_message_;

    bool prompt_pw = false;
    std::string target_ssid;
    std::string secret_prompt_title = "Wi-Fi password";
    xlight::network::SecretCompletion pending_secret_completion_;
    fw::InputBox pw_box;

    struct HitBtn {
        ui::Rect r;
        std::function<void()> action;
        bool hovered = false;
    };
    std::vector<HitBtn> buttons;
    ui::Rect r_rescan{}, r_pw_connect{}, r_pw_cancel{}, status_message_rect_{};

public:
    NetworkPopup() {
        pw_box.set_placeholder("Network password or key...");
        pw_box.set_password_mode(true);
        pw_box.enable_reveal_toggle(true);
        pw_box.on_redraw = [this]() { if (cv) cv->invalidate_all(); };
        pw_box.on_submit = [this](const std::string&) { submit_wifi_password(); };
        // Keep NetworkManager's SecretAgent available while the popup is hidden so
        // VPN activation from Settings can still request credentials securely.
        detect_nm();
        if (nm == NMType::NetworkManager) initialize_network_manager();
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
        set_ewmh_window_type(api.dpy, w_, "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU");
        cv = std::make_unique<ui::Canvas>(w_, pw, ph);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        XMapRaised(api.dpy, w_);
        open_ = true;
        api.open_popup(this, true);
        if (open_ && nm == NMType::NetworkManager) initialize_network_manager();
        if (open_) refresh_async(true);
    }

    void close() override {
        if (!open_) return;
        cancel_secret_prompt(false);
        open_ = false;
        prompt_pw = false;
        pw_box.clear(false);
        pw_box.set_focused(false);
        cv.reset();
        if (w_) { XDestroyWindow(wm().dpy, w_); w_ = 0; }
    }

    void append_pollfds(std::vector<pollfd>& pfds) const {
        if (network_manager_initialized_) network_manager_.append_pollfds(pfds);
    }

    void handle_poll() {
        if (!network_manager_initialized_) return;
        network_manager_.handle_poll();
        update_secret_agent_state();
    }

    void tick() {
        if (!network_manager_initialized_) return;
        network_manager_.tick();
        update_secret_agent_state();
    }

    int timeout_ms() const {
        return network_manager_initialized_ ? network_manager_.timeout_ms() : -1;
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
                    cancel_secret_prompt(true);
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
            if (fw::copy_text_on_right_click(wm().dpy, w_, ev, status_message_rect_, status_message_,
                    [this]() { status_message_ = "copied to clipboard"; if (cv) cv->invalidate_all(); })) return true;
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
                        cancel_secret_prompt(true);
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
        const bool has_nm =
            system("command -v nmcli >/dev/null 2>&1 && (pgrep -x NetworkManager >/dev/null 2>&1 || systemctl is-active --quiet NetworkManager.service)") == 0;
        const bool has_iwd =
            system("command -v iwctl >/dev/null 2>&1 && (pgrep -x iwd >/dev/null 2>&1 || systemctl is-active --quiet iwd.service)") == 0;
        const bool has_connman =
            system("command -v connmanctl >/dev/null 2>&1 && (pgrep -x connmand >/dev/null 2>&1 || systemctl is-active --quiet connman.service)") == 0;
        const bool has_networkd =
            system("command -v networkctl >/dev/null 2>&1 && systemctl is-active --quiet systemd-networkd.service") == 0;
        const bool has_wicked =
            system("command -v wicked >/dev/null 2>&1 && (pgrep -x wickedd >/dev/null 2>&1 || systemctl is-active --quiet wicked.service || systemctl is-active --quiet wickedd.service)") == 0;
        const bool has_ifupdown =
            system("command -v ifquery >/dev/null 2>&1 && command -v ifup >/dev/null 2>&1 && command -v ifdown >/dev/null 2>&1 && [ -f /etc/network/interfaces ] && ifquery --list 2>/dev/null | grep -qv '^lo'") == 0;

        // Wired/IP configuration and Wi-Fi authentication are separate Linux
        // layers. systemd-networkd may own Ethernet while iwd owns Wi-Fi.
        if (has_nm) nm = NMType::NetworkManager;
        else if (has_connman) nm = NMType::ConnMan;
        else if (has_networkd) nm = NMType::SystemdNetworkd;
        else if (has_wicked) nm = NMType::Wicked;
        else if (has_ifupdown) nm = NMType::Ifupdown;
        else nm = NMType::Raw;

        if (has_nm) wifi_manager = WifiType::NetworkManager;
        else if (has_connman) wifi_manager = WifiType::ConnMan;
        else if (has_iwd) wifi_manager = WifiType::Iwd;
        else wifi_manager = WifiType::Unavailable;

        switch (nm) {
            case NMType::NetworkManager: nm_label = "NetworkManager"; break;
            case NMType::ConnMan: nm_label = "ConnMan"; break;
            case NMType::SystemdNetworkd: nm_label = "systemd-networkd"; break;
            case NMType::Wicked: nm_label = "Wicked"; break;
            case NMType::Ifupdown: nm_label = "ifupdown"; break;
            default: nm_label = "Linux links"; break;
        }
        if (wifi_manager == WifiType::Iwd) nm_label += " + iwd Wi-Fi";
        else if (wifi_manager == WifiType::ConnMan && nm != NMType::ConnMan) nm_label += " + ConnMan Wi-Fi";
        else if (wifi_manager == WifiType::Unavailable) nm_label += " (no Wi-Fi provider)";
    }

    void refresh_async(bool rescan) {
        scanning = true;
        if (cv) cv->invalidate_all();

        std::string cmd;
        if (nm == NMType::NetworkManager) {
            cmd = "echo '===DEV==='; nmcli -t -f DEVICE,TYPE,STATE,CONNECTION dev status 2>/dev/null; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null; ";
            if (rescan) {
                cmd += "nmcli device wifi rescan >/dev/null 2>&1 || true; "
                       "for pass in 1 2 3 4 5 6 7 8; do "
                       "echo '===WIFI==='; nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list --rescan no 2>/dev/null; "
                       "sleep 1; done";
            } else {
                cmd += "echo '===WIFI==='; nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list --rescan auto 2>/dev/null";
            }
        } else {
            cmd = "echo '===SYSNET==='; "
                  "for d in /sys/class/net/*; do "
                  "n=$(basename \"$d\"); [ \"$n\" = lo ] && continue; "
                  "state=$(cat \"$d/operstate\" 2>/dev/null); "
                  "kind=ethernet; [ -d \"$d/wireless\" ] && kind=wifi; "
                  "echo \"$n:$state:$kind\"; done; "
                  "echo '===IP==='; ip -4 -o addr show 2>/dev/null; ";
            if (nm == NMType::SystemdNetworkd)
                cmd += "echo '===NETWORKD==='; networkctl --no-pager --no-legend list 2>/dev/null; ";
            if (wifi_manager == WifiType::Iwd) {
                cmd += "for d in /sys/class/net/*; do "
                       "[ -d \"$d/wireless\" ] || continue; n=$(basename \"$d\"); "
                       "echo '===IWCTL==='; echo \"IFACE:$n\"; ";
                if (rescan) {
                    cmd += "iwctl station \"$n\" scan >/dev/null 2>&1 || true; "
                           "for pass in 1 2 3 4 5 6 7 8; do "
                           "echo '===IWCTL==='; echo \"IFACE:$n\"; "
                           "TERM=dumb iwctl station \"$n\" get-networks 2>/dev/null; sleep 1; done; ";
                } else {
                    cmd += "echo '===IWCTL==='; echo \"IFACE:$n\"; "
                           "TERM=dumb iwctl station \"$n\" get-networks 2>/dev/null; ";
                }
                cmd += "done; ";
            } else if (wifi_manager == WifiType::ConnMan) {
                if (rescan) cmd += "connmanctl scan wifi >/dev/null 2>&1 || true; ";
                cmd += "echo '===CONNMAN==='; connmanctl services 2>/dev/null; ";
            }
        }

        refresh_stream_buffer_.clear();
        wm().async.run(cmd, [this](const std::string& out) {
            if (refresh_stream_buffer_.empty()) refresh_stream_buffer_ = out;
            parse_refresh(refresh_stream_buffer_);
            scanning = false;
            if (open_ && cv) cv->invalidate_all();
        }, [this](const std::string& chunk) {
            if (!open_) return;
            refresh_stream_buffer_ += chunk;
            // Re-parse the accumulated provider output as it arrives. This
            // exposes interface/status sections before slower Wi-Fi discovery
            // commands have completed, while retaining earlier entries.
            parse_refresh(refresh_stream_buffer_);
            if (cv) cv->invalidate_all();
        });
    }

    static std::string trim_text(std::string value) {
        const auto first = value.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return {};
        const auto last = value.find_last_not_of(" \t\r\n");
        return value.substr(first, last - first + 1);
    }

    static std::string strip_ansi(std::string value) {
        for (size_t pos = 0; (pos = value.find('\x1b', pos)) != std::string::npos;) {
            if (pos + 1 < value.size() && value[pos + 1] == '[') {
                size_t end = pos + 2;
                while (end < value.size() && !(value[end] >= '@' && value[end] <= '~')) ++end;
                if (end < value.size()) value.erase(pos, end - pos + 1);
                else value.erase(pos);
            } else value.erase(pos, 1);
        }
        return value;
    }

    static bool parse_iwd_network_line(const std::string& raw, WifiNet& net) {
        std::string line = trim_text(strip_ansi(raw));
        if (line.empty() || line.find("Network name") != std::string::npos ||
            line.find("Available networks") != std::string::npos ||
            line.find("----") != std::string::npos) return false;

        bool in_use = false;
        if (line[0] == '>' || line[0] == '*') {
            in_use = true;
            line = trim_text(line.substr(1));
        }

        std::string ssid, security, signal;
        if (!line.empty() && line[0] == '"') {
            const size_t close = line.find('"', 1);
            if (close == std::string::npos) return false;
            ssid = line.substr(1, close - 1);
            std::istringstream tail(line.substr(close + 1));
            if (!(tail >> security >> signal)) return false;
        } else {
            const size_t end = line.find_last_not_of(" \t");
            if (end == std::string::npos) return false;
            const size_t signal_sep = line.find_last_of(" \t", end);
            if (signal_sep == std::string::npos) return false;
            signal = line.substr(signal_sep + 1, end - signal_sep);
            const size_t security_end = line.find_last_not_of(" \t", signal_sep);
            if (security_end == std::string::npos) return false;
            const size_t security_sep = line.find_last_of(" \t", security_end);
            if (security_sep == std::string::npos) return false;
            security = line.substr(security_sep + 1, security_end - security_sep);
            ssid = trim_text(line.substr(0, security_sep));
        }
        ssid = trim_text(ssid);
        if (ssid.empty()) return false;
        int strength = signal.find('*') != std::string::npos
            ? (int)std::count(signal.begin(), signal.end(), '*') * 20
            : std::clamp(std::atoi(signal.c_str()), 0, 100);
        std::string security_lower = security;
        std::transform(security_lower.begin(), security_lower.end(), security_lower.begin(),
                       [](unsigned char ch) { return (char)std::tolower(ch); });
        if (security_lower == "open" || security_lower == "none") security.clear();
        net = WifiNet{ssid, strength, security, in_use, "", false, {}};
        net.details = "Security: " + (security.empty() ? "Open" : security);
        return true;
    }

    static bool parse_connman_service_line(const std::string& raw, WifiNet& net) {
        const std::string line = trim_text(raw);
        if (line.empty()) return false;
        std::istringstream words(line);
        std::vector<std::string> columns;
        std::string word;
        while (words >> word) columns.push_back(word);
        if (columns.size() < 2) return false;
        const std::string service = columns.back();
        if (service.rfind("wifi_", 0) != 0 && service.find("/wifi_") == std::string::npos) return false;

        const size_t service_pos = line.rfind(service);
        if (service_pos == std::string::npos) return false;
        std::string label = trim_text(line.substr(0, service_pos));
        const size_t first_space = label.find_first_of(" \t");
        bool in_use = false;
        if (first_space != std::string::npos) {
            const std::string flags = label.substr(0, first_space);
            const bool marker = !flags.empty() &&
                std::all_of(flags.begin(), flags.end(), [](char ch) { return ch == '*' || ch == 'A' || ch == 'O' || ch == 'C' || ch == 'R'; });
            if (marker) {
                in_use = flags.find('C') != std::string::npos;
                label = trim_text(label.substr(first_space + 1));
            }
        }
        if (label.empty()) return false;
        const bool open = service.find("_managed_none") != std::string::npos ||
                          service.find("_adhoc_none") != std::string::npos;
        net = WifiNet{label, 0, open ? "" : "secured", in_use, "", false, service};
        net.details = "ConnMan service: " + service + (open ? "  Security: Open" : "  Security: secured");
        return true;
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
                if (cols.size() >= 3 && cols[0] != "lo") {
                    if (cols[2] == "wifi") {
                        wifi_iface = cols[0];
                    } else {
                        WiredIf w;
                        w.iface = cols[0];
                        w.connected = (cols[1] == "up");
                        w.enabled = (cols[1] == "up");
                        w.show_settings = old_wired_set[w.iface];
                        w.can_toggle = (nm != NMType::ConnMan);
                        w.details = "State: " + cols[1];
                        wired.push_back(std::move(w));
                    }
                }
            } else if (sec == "===NETWORKD===") {
                std::istringstream ls(line);
                std::string index, iface, type, operational, setup;
                if (ls >> index >> iface >> type >> operational >> setup) {
                    for (auto& w : wired) {
                        if (w.iface != iface) continue;
                        w.connected = operational == "routable" || operational == "degraded" ||
                                      operational == "carrier" || operational == "enslaved";
                        w.enabled = operational != "off";
                        w.details = "systemd-networkd: " + operational + " / " + setup;
                        break;
                    }
                }
            } else if (sec == "===IWCTL===") {
                if (line.rfind("IFACE:", 0) == 0) {
                    wifi_iface = line.substr(6);
                } else {
                    WifiNet net;
                    if (parse_iwd_network_line(line, net)) {
                        auto it = std::find_if(wifis.begin(), wifis.end(), [&](const WifiNet& n) { return n.ssid == net.ssid; });
                        if (it == wifis.end()) wifis.push_back(std::move(net));
                        else {
                            it->in_use = it->in_use || net.in_use;
                            it->signal = std::max(it->signal, net.signal);
                            if (!net.security.empty()) it->security = net.security;
                        }
                    }
                }
            } else if (sec == "===CONNMAN===") {
                WifiNet net;
                if (parse_connman_service_line(line, net)) {
                    auto it = std::find_if(wifis.begin(), wifis.end(), [&](const WifiNet& n) { return n.service_id == net.service_id; });
                    if (it == wifis.end()) wifis.push_back(std::move(net));
                    else it->in_use = it->in_use || net.in_use;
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
                        WifiNet net{ssid, sig, sec_str, in_use, "", old_wifi_set[ssid], {}};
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
        if (!w.can_toggle) {
            status_message_ = "ConnMan controls Ethernet automatically; use its technology controls to change Ethernet power.";
            if (cv) cv->invalidate_all();
            return;
        }
        const std::string iface = sysutil::shell_quote(w.iface);
        std::string cmd;
        switch (nm) {
            case NMType::NetworkManager:
                cmd = std::string("nmcli device ") + (w.connected ? "disconnect " : "connect ") + iface;
                break;
            case NMType::SystemdNetworkd:
                cmd = std::string("networkctl ") + (w.connected ? "down " : "up ") + iface;
                break;
            case NMType::Wicked:
                cmd = std::string("wicked ") + (w.connected ? "ifdown " : "ifup ") + iface;
                break;
            case NMType::Ifupdown:
                cmd = std::string(w.connected ? "ifdown " : "ifup ") + iface;
                break;
            case NMType::Raw:
                cmd = "ip link set " + iface + (w.connected ? " down" : " up");
                break;
            case NMType::ConnMan:
                break;
        }
        if (cmd.empty()) return;
        scanning = true;
        status_message_ = "Updating " + w.iface + "...";
        if (cv) cv->invalidate_all();
        wm().async.run(cmd, [this](const std::string& output) {
            scanning = false;
            const std::string detail = trim_text(output);
            status_message_ = detail.empty() ? "Network interface command completed." : detail.substr(0, 120);
            if (open_) refresh_async(false);
            if (cv) cv->invalidate_all();
        });
    }

    void disconnect_wifi() {
        std::string cmd;
        if (wifi_manager == WifiType::NetworkManager && !wifi_iface.empty()) {
            cmd = "nmcli device disconnect " + sysutil::shell_quote(wifi_iface);
        } else if (wifi_manager == WifiType::Iwd && !wifi_iface.empty()) {
            cmd = "iwctl station " + sysutil::shell_quote(wifi_iface) + " disconnect";
        } else if (wifi_manager == WifiType::ConnMan) {
            auto it = std::find_if(wifis.begin(), wifis.end(), [](const WifiNet& net) {
                return net.in_use && !net.service_id.empty();
            });
            if (it != wifis.end()) cmd = "connmanctl disconnect " + sysutil::shell_quote(it->service_id);
        }
        if (cmd.empty()) return;
        scanning = true;
        wm().async.run(cmd, [this](const std::string& output) {
            scanning = false;
            const std::string detail = trim_text(output);
            status_message_ = detail.empty() ? "Wi-Fi disconnect request completed." : detail.substr(0, 120);
            if (open_) refresh_async(false);
            if (cv) cv->invalidate_all();
        });
    }

    void submit_wifi_password() {
        if (!prompt_pw || !pending_secret_completion_) return;
        std::string secret = pw_box.text();
        if (secret.empty()) {
            status_message_ = "Enter the requested credential before continuing.";
            if (cv) cv->invalidate_all();
            return;
        }
        auto completion = std::move(pending_secret_completion_);
        prompt_pw = false;
        pw_box.clear(false);
        pw_box.set_focused(false);
        status_message_ = "Sending credentials securely to NetworkManager...";
        scanning = true;
        if (cv) cv->invalidate_all();
        completion(true, std::move(secret));
    }

    void cancel_secret_prompt(bool show_message) {
        auto completion = std::move(pending_secret_completion_);
        prompt_pw = false;
        pw_box.clear(false);
        pw_box.set_focused(false);
        if (completion) completion(false, {});
        if (show_message) status_message_ = "Network authentication was cancelled.";
        if (cv) cv->invalidate_all();
    }

    bool initialize_network_manager() {
        if (network_manager_initialized_) return network_manager_.available();
        const auto result = network_manager_.initialize(
            [this](const xlight::network::SecretRequest& request,
                   xlight::network::SecretCompletion completion) {
                show_secret_prompt(request, std::move(completion));
            });
        network_manager_initialized_ = network_manager_.available();
        secret_agent_ready_snapshot_ = network_manager_.secret_agent_ready();
        status_message_ = result.message;
        if (cv) cv->invalidate_all();
        return network_manager_.available();
    }

    void show_secret_prompt(const xlight::network::SecretRequest& request,
                            xlight::network::SecretCompletion completion) {
        if (!completion) {
            return;
        }
        if (!open_) {
            toggle(wm().scr_w / 2, wm().scr_h / 2, TaskbarSide::Bottom);
        }
        if (!open_) {
            if (completion) completion(false, {});
            return;
        }
        if (pending_secret_completion_) cancel_secret_prompt(false);
        const bool vpn_secret = request.setting_name == "vpn";
        if (vpn_secret) {
            if (request.secret_name == "ipsec-psk")
                secret_prompt_title = "VPN IPsec pre-shared key";
            else if (request.secret_name == "password")
                secret_prompt_title = "VPN password";
            else
                secret_prompt_title = request.secret_name.empty()
                    ? "VPN credential" : "VPN " + request.secret_name;
        } else {
            secret_prompt_title = request.setting_name == "802-1x"
                ? "Enterprise Wi-Fi password" : "Wi-Fi password";
        }
        target_ssid = request.ssid.empty() ? "VPN connection" : request.ssid;
        pending_secret_completion_ = std::move(completion);
        pw_box.clear(false);
        pw_box.set_password_mode(true);
        pw_box.set_rect({16, HDR_H + 50, pw - 32, 34});
        pw_box.set_focused(true);
        prompt_pw = true;
        scanning = false;
        status_message_ = "Enter the requested credential. It is sent to NetworkManager for this session only.";
        if (wm().dpy && w_) {
            XSetInputFocus(wm().dpy, w_, RevertToPointerRoot, CurrentTime);
            XFlush(wm().dpy);
        }
        if (cv) cv->invalidate_all();
    }

    void update_secret_agent_state() {
        const bool ready = network_manager_.secret_agent_ready();
        if (ready != secret_agent_ready_snapshot_) {
            secret_agent_ready_snapshot_ = ready;
            if (ready) status_message_ = "Secure Wi-Fi sign-in is ready.";
            if (cv) cv->invalidate_all();
        } else if (!ready && network_manager_.available() &&
                   !network_manager_.secret_agent_initializing() &&
                   !network_manager_.secret_agent_error().empty()) {
            status_message_ = "Wi-Fi password prompt unavailable: " +
                              network_manager_.secret_agent_error();
            if (status_message_.size() > 120) {
                status_message_.resize(117);
                status_message_ += "...";
            }
            if (cv) cv->invalidate_all();
        }
    }

    void connect_wifi(const std::string& ssid, const std::string& security = "", const std::string& service_id = "") {
        if (ssid.empty()) return;
        if (wifi_manager == WifiType::NetworkManager) {
            if (!initialize_network_manager()) {
                status_message_ = network_manager_.detail().empty()
                    ? "NetworkManager is unavailable." : network_manager_.detail();
                if (cv) cv->invalidate_all();
                return;
            }
            if (!security.empty() && !network_manager_.secret_agent_ready()) {
                status_message_ = network_manager_.secret_agent_initializing()
                    ? "Secure Wi-Fi sign-in is starting. Retry in a moment."
                    : (network_manager_.secret_agent_error().empty()
                        ? network_manager_.detail()
                        : "Wi-Fi password prompt unavailable: " + network_manager_.secret_agent_error());
                if (cv) cv->invalidate_all();
                return;
            }
            scanning = true;
            status_message_ = "Connecting to " + ssid + "...";
            if (cv) cv->invalidate_all();
            const bool started = network_manager_.connect_wifi(
                ssid, "", [this](const xlight::network::Result& result) {
                    scanning = false;
                    status_message_ = result.message;
                    if (status_message_.size() > 120) {
                        status_message_.resize(117);
                        status_message_ += "...";
                    }
                    if (open_) refresh_async(false);
                    if (cv) cv->invalidate_all();
                });
            if (!started) {
                scanning = false;
                status_message_ = network_manager_.detail().empty()
                    ? "NetworkManager could not start the connection attempt."
                    : network_manager_.detail();
                if (cv) cv->invalidate_all();
            }
            return;
        }
        if (wifi_manager == WifiType::Iwd && !wifi_iface.empty()) {
            if (!security.empty()) {
                status_message_ = "Password-protected iwd connections are not supported by this secure connection path yet.";
                if (cv) cv->invalidate_all();
                return;
            }
            scanning = true;
            if (cv) cv->invalidate_all();
            const std::string cmd = "iwctl station " + sysutil::shell_quote(wifi_iface) +
                                    " connect " + sysutil::shell_quote(ssid);
            wm().async.run(cmd, [this](const std::string& output) {
                scanning = false;
                const std::string detail = trim_text(output);
                status_message_ = detail.empty() ? "iwd connection request completed." : detail.substr(0, 120);
                if (open_) refresh_async(false);
                if (cv) cv->invalidate_all();
            });
            return;
        }
        if (wifi_manager == WifiType::ConnMan) {
            if (service_id.empty()) {
                status_message_ = "ConnMan did not provide a service identifier for this Wi-Fi network.";
                if (cv) cv->invalidate_all();
                return;
            }
            if (!security.empty()) {
                status_message_ = "This ConnMan network requires an interactive ConnMan agent. Xlive currently connects to open/saved services only.";
                if (cv) cv->invalidate_all();
                return;
            }
            scanning = true;
            status_message_ = "Connecting to " + ssid + "...";
            if (cv) cv->invalidate_all();
            wm().async.run("connmanctl connect " + sysutil::shell_quote(service_id),
                [this](const std::string& output) {
                    scanning = false;
                    const std::string detail = trim_text(output);
                    status_message_ = detail.empty() ? "ConnMan connection request finished." : detail.substr(0, 120);
                    if (open_) refresh_async(false);
                    if (cv) cv->invalidate_all();
                });
            return;
        }
        status_message_ = "No supported Wi-Fi service is active on this system.";
        if (cv) cv->invalidate_all();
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

        c.text(14, 17, "Network", 13.0, theme::text_active, true);
        std::string connection_state = scanning ? "Refreshing connection status..." : "No active connection";
        for (const auto& link : wired) if (link.connected) { connection_state = "Wired · " + link.iface + " connected"; break; }
        for (const auto& net : wifis) if (net.in_use) { connection_state = "Wi-Fi · " + net.ssid + " connected"; break; }
        // Keep provider metadata in its own bounded line so it never runs
        // underneath the Scan control on narrow taskbar popups.
        c.text(14, 30, nm_label.substr(0, 34), 8.5, theme::text_inactive, false);
        c.text(14, 41, connection_state.substr(0, 39), 8.0,
               scanning ? theme::accent : theme::text_inactive, false);

        r_rescan = {pw - 76, 10, 64, 24};
        c.fill_rounded_rect(r_rescan.x, r_rescan.y, r_rescan.w, r_rescan.h, 5,
                            scanning ? theme::btn_neutral : theme::accent);
        c.text(r_rescan.x + (scanning ? 8 : 14), r_rescan.y + 16,
               scanning ? "Scan..." : "Scan", 11.0, theme::text_active, true);

        if (prompt_pw) {
            c.text(16, HDR_H + 34, secret_prompt_title + " for " + target_ssid,
                   12.5, theme::text_active, true);
            pw_box.set_rect({16, HDR_H + 50, pw - 32, 34});
            pw_box.draw(cr);
            if (!status_message_.empty()) {
                status_message_rect_ = {16, HDR_H + 82, pw - 32, 20};
                c.text(16, HDR_H + 96, status_message_.substr(0, 50), 9.5, theme::text_inactive, false);
            } else status_message_rect_ = {};
            r_pw_connect = {16, HDR_H + 116, 100, 30};
            r_pw_cancel  = {126, HDR_H + 116, 84, 30};
            draw_btn(cr, r_pw_connect, "Connect", theme::accent, nullptr);
            draw_btn(cr, r_pw_cancel,  "Cancel",  theme::btn_neutral, nullptr);
            return;
        }

        cairo_save(cr);
        cairo_rectangle(cr, 0, HDR_H, pw, ph - HDR_H);
        cairo_clip(cr);

        if (!status_message_.empty()) {
            status_message_rect_ = {14, HDR_H + 3, pw - 28, 22};
            c.text(14, HDR_H + 16, status_message_.substr(0, 54), 9.5, theme::text_inactive, false);
        } else status_message_rect_ = {};
        int y = HDR_H + (status_message_.empty() ? 10 : 30) - scroll_y;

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

                if (w.can_toggle) {
                    draw_btn(cr, {pw - 118, y + 7, 68, 24}, w.connected ? "Disable" : "Enable",
                             w.connected ? theme::btn_close : theme::accent,
                             [this, w]() { toggle_wired(w); });
                } else {
                    c.text(pw - 116, y + 23, "Auto", 10.0, theme::text_inactive, true);
                }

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

            c.text(18, y + 23, net.ssid + (net.signal > 0 ? " (" + std::to_string(net.signal) + "%)" : ""),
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
                if (net.signal > 0)
                c.text(pw - 118, y + 21, std::to_string(net.signal) + "%", 10.5, theme::text_inactive, false);

                std::string ssid = net.ssid;
                std::string security = net.security;
                std::string service_id = net.service_id;
                draw_btn(cr, {pw - 82, y + 5, 64, 24}, "Connect", theme::accent,
                         [this, ssid, security, service_id]() { connect_wifi(ssid, security, service_id); });
            }
            y += 38;
        }
        if (!any_avail) {
            const char* empty_wifi = scanning ? "Searching for networks..." :
                (wifi_manager == WifiType::Unavailable ? "No Wi-Fi service detected" : "No Wi-Fi networks found");
            c.text(16, y + 16, empty_wifi, 12.0, theme::text_inactive, false);
            y += 28;
        }
        total_h = (y + scroll_y) - HDR_H + 12;
        cairo_restore(cr);
    }
};

