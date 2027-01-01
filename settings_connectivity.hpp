// settings_connectivity.hpp - VPN and Remote Desktop controls for Xlight Settings.
#pragma once

#include <X11/Xlib.h>
#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "framework.hpp"
#include "widgets_controls.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class ConnectivityPanel {
public:
    enum class Mode { Vpn, RemoteDesktop };
    std::function<void()> on_redraw;

    ConnectivityPanel() {
        vpn_name_.set_placeholder("Connection name");
        vpn_gateway_.set_placeholder("VPN gateway (IPv4 or hostname)");
        vpn_user_.set_placeholder("Username (optional)");
        vpn_password_.set_placeholder("VPN password");
        vpn_password_.set_password_mode(true);
        vpn_psk_.set_placeholder("IPsec pre-shared key");
        vpn_psk_.set_password_mode(true);
        vpn_file_.set_placeholder("/path/to/client.conf (OpenVPN / WireGuard)");
        remote_name_.set_placeholder("Connection name");
        remote_host_.set_placeholder("Hostname or IP address");
        remote_port_.set_placeholder("Port (3389 RDP / 5900 VNC)");
        remote_user_.set_placeholder("Username (optional)");
        for (fw::InputBox* input : all_inputs()) {
            input->on_redraw = [this]() { redraw(); };
            input->on_change = [this](const std::string&) { persist_if_remembered(); };
        }
        remember_vpn_.on_change = [this](bool checked) { set_remember_enabled(checked); };
        remember_remote_.on_change = [this](bool checked) { set_remember_enabled(checked); };
    }

    void open(Mode mode) {
        reset();
        standalone_active_ = access("/run/xlight-vpn-active", R_OK) == 0;
        mode_ = mode;
        restore_remembered_form();
        if (mode_ == Mode::Vpn) refresh_vpn();
        else load_remote_profiles();
        redraw();
    }

    void reset() {
        for (fw::InputBox* input : all_inputs()) {
            input->set_focused(false);
            input->clear(false);
        }
        hover_ = -1;
        protocol_menu_open_ = false;
        protocol_option_rects_.clear();
        list_scroll_ = 0;
        vpn_profiles_.clear();
        remote_profiles_.clear();
        row_primary_.clear();
        row_delete_.clear();
        status_.clear();
        vpn_log_.clear();
        log_scroll_ = 0;
        log_rect_ = {};
        status_rect_ = {};
        busy_ = false;
    }

    void draw(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        const auto& t = theme::active_tokens();
        c.text(16, 29, mode_ == Mode::Vpn ? "VPN connections" : "Remote desktop connections",
               19, t.text_primary, true);
        const char* subtitle = mode_ == Mode::Vpn
            ? "Use NetworkManager profiles or standalone L2TP/IPsec when Wi-Fi is externally managed."
            : "Save RDP/VNC profiles; enter passwords in Remmina / VNC Viewer.";
        cairo_save(cr);
        cairo_rectangle(cr, 16, 36, std::max(0, w - 32), 26);
        cairo_clip(cr);
        c.text(16, 57, subtitle, 12.5, t.text_secondary);
        cairo_restore(cr);

        if (mode_ == Mode::Vpn) draw_vpn(cr, w, h);
        else draw_remote(cr, w, h);
    }

    bool on_motion(int x, int y) {
        int next = -1;
        if (protocol_menu_open_) {
            if (protocol_rect_.contains(x, y)) next = 1;
            else {
                for (size_t i = 0; i < protocol_option_rects_.size(); ++i) {
                    if (protocol_option_rects_[i].contains(x, y)) {
                        next = 200 + (int)i;
                        break;
                    }
                }
            }
        } else {
            if (protocol_rect_.contains(x, y)) next = 1;
            else if (add_rect_.contains(x, y)) next = 2;
            else if (refresh_rect_.contains(x, y)) next = 3;
            else if (direct_rect_.contains(x, y)) next = 4;
            for (size_t i = 0; i < row_primary_.size(); ++i) {
                if (row_primary_[i].contains(x, y)) next = 10 + (int)i;
                if (row_delete_[i].contains(x, y)) next = 100 + (int)i;
            }
        }
        if (next != hover_) { hover_ = next; redraw(); return true; }
        return false;
    }

    bool handle_xevent(Window win, XEvent& ev) {
        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            for (fw::InputBox* input : active_inputs())
                if (input->handle_xevent(wm().dpy, win, ev)) return true;
            return false;
        }
        if (ev.type == KeyPress) {
            for (fw::InputBox* input : active_inputs())
                if (input->is_focused() && input->handle_xevent(wm().dpy, win, ev)) return true;
            return false;
        }
        if (ev.type == MotionNotify) {
            for (fw::InputBox* input : active_inputs())
                if (input->handle_xevent(wm().dpy, win, ev)) return true;
            return on_motion(ev.xmotion.x, ev.xmotion.y);
        }
        if (ev.type == ButtonRelease) {
            for (fw::InputBox* input : active_inputs())
                if (input->handle_xevent(wm().dpy, win, ev)) return true;
            return false;
        }
        if (ev.type != ButtonPress) return false;
        const int x = ev.xbutton.x, y = ev.xbutton.y;
        if (fw::copy_text_on_right_click(wm().dpy, win, ev, status_rect_, status_,
                [this]() { status_ = "copied to clipboard"; redraw(); })) return true;
        if (mode_ == Mode::Vpn) {
            std::string log_text = "Connection log";
            if (vpn_log_.empty()) log_text += "\nConnect or disconnect to see progress here.";
            else for (const auto& entry : vpn_log_) log_text += "\n" + entry;
            if (fw::copy_text_on_right_click(wm().dpy, win, ev, log_rect_, log_text,
                    [this]() { status_ = "copied to clipboard"; redraw(); })) return true;
        }
        if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
            mode_ == Mode::Vpn && log_rect_.contains(x, y)) {
            const int rows = std::max(1, (log_rect_.h - 32) / 14);
            const int max_scroll = std::max(0, (int)vpn_log_.size() - rows);
            log_scroll_ = std::clamp(log_scroll_ +
                (ev.xbutton.button == Button4 ? 1 : -1), 0, max_scroll);
            redraw();
            return true;
        }
        if (ev.xbutton.button == Button1) {
            if (mode_ == Mode::Vpn && remember_vpn_.handle_press(x, y)) return true;
            if (mode_ == Mode::RemoteDesktop && remember_remote_.handle_press(x, y)) return true;
        }
        if (ev.xbutton.button == Button1 && protocol_menu_open_) {
            for (size_t i = 0; i < protocol_option_rects_.size(); ++i) {
                if (protocol_option_rects_[i].contains(x, y)) {
                    if (mode_ == Mode::Vpn) {
                        vpn_protocol_ = (int)i;
                        if (vpn_protocol_ != 0) {
                            vpn_password_.clear(false);
                            vpn_psk_.clear(false);
                        }
                    } else remote_protocol_ = (int)i;
                    persist_if_remembered();
                    protocol_menu_open_ = false;
                    hover_ = -1;
                    redraw();
                    return true;
                }
            }
            if (protocol_rect_.contains(x, y)) {
                protocol_menu_open_ = false;
                hover_ = -1;
                redraw();
                return true;
            }
            protocol_menu_open_ = false;
            hover_ = -1;
            redraw();
        }
        if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
            list_rect_.contains(x, y)) {
            const int count = mode_ == Mode::Vpn ? (int)vpn_profiles_.size() : (int)remote_profiles_.size();
            list_scroll_ = std::clamp(list_scroll_ + (ev.xbutton.button == Button4 ? -1 : 1),
                                      0, std::max(0, count - visible_rows_));
            redraw();
            return true;
        }
        for (fw::InputBox* input : active_inputs()) {
            if (input->rect().contains(x, y)) {
                focus_input(input);
                return input->handle_xevent(wm().dpy, win, ev);
            }
        }
        if (ev.xbutton.button == Button1) {
            focus_input(nullptr);
            return on_click(x, y);
        }
        return false;
    }

    bool on_click(int x, int y) {
        if (protocol_rect_.contains(x, y)) {
            protocol_menu_open_ = !protocol_menu_open_;
            hover_ = -1;
            redraw();
            return true;
        }
        if (refresh_rect_.contains(x, y) && mode_ == Mode::Vpn) {
            refresh_vpn();
            return true;
        }
        if (direct_rect_.contains(x, y) && mode_ == Mode::Vpn) {
            vpn_standalone_toggle();
            return true;
        }
        if (add_rect_.contains(x, y)) {
            if (mode_ == Mode::Vpn) add_vpn_profile();
            else add_remote_profile();
            return true;
        }
        if (mode_ == Mode::Vpn) {
            for (size_t i = 0; i < row_primary_.size(); ++i) {
                const size_t profile_index = (size_t)list_scroll_ + i;
                if (profile_index >= vpn_profiles_.size()) continue;
                if (row_primary_[i].contains(x, y)) {
                    const auto p = vpn_profiles_[profile_index];
                    if (p.active) vpn_down(p.uuid);
                    else vpn_up(p.uuid);
                    return true;
                }
                if (row_delete_[i].contains(x, y)) {
                    delete_vpn(vpn_profiles_[profile_index].uuid);
                    return true;
                }
            }
        } else {
            for (size_t i = 0; i < row_primary_.size(); ++i) {
                const size_t profile_index = (size_t)list_scroll_ + i;
                if (profile_index >= remote_profiles_.size()) continue;
                if (row_primary_[i].contains(x, y)) { launch_remote(remote_profiles_[profile_index]); return true; }
                if (row_delete_[i].contains(x, y)) { delete_remote(profile_index); return true; }
            }
        }
        return false;
    }

private:
    struct VpnProfile { std::string name, uuid, type; bool active = false; };
    struct RemoteProfile {
        std::string name, protocol, host, port, username, path;
    };

    Mode mode_ = Mode::Vpn;
    int hover_ = -1, list_scroll_ = 0, visible_rows_ = 5, list_y_ = 276;
    int vpn_protocol_ = 0, remote_protocol_ = 0;
    bool busy_ = false;
    bool standalone_active_ = false;
    bool protocol_menu_open_ = false;
    std::vector<ui::Rect> protocol_option_rects_;
    std::string status_;
    std::vector<std::string> vpn_log_;
    fw::InputBox vpn_name_, vpn_gateway_, vpn_user_, vpn_password_, vpn_psk_, vpn_file_;
    fw::InputBox remote_name_, remote_host_, remote_port_, remote_user_;
    ui::controls::Checkbox remember_vpn_{"Remember these settings"};
    ui::controls::Checkbox remember_remote_{"Remember these settings"};
    ui::Rect protocol_rect_{}, add_rect_{}, direct_rect_{}, refresh_rect_{}, list_rect_{};
    ui::Rect log_rect_{}, status_rect_{};
    int log_scroll_ = 0;
    std::vector<ui::Rect> row_primary_, row_delete_;
    std::vector<VpnProfile> vpn_profiles_;
    std::vector<RemoteProfile> remote_profiles_;

    static const char* vpn_protocol_name(int i) {
        static const char* names[] = {"L2TP / IPsec", "OpenVPN (.ovpn)", "WireGuard (.conf)",
                                      "IKEv2 / strongSwan", "OpenConnect"};
        return names[std::clamp(i, 0, 4)];
    }
    static const char* vpn_type(int i) {
        static const char* names[] = {"l2tp", "openvpn", "wireguard", "strongswan", "openconnect"};
        return names[std::clamp(i, 0, 4)];
    }
    static const char* remote_protocol_name(int i) { return i == 0 ? "RDP" : "VNC"; }
    static const char* remote_protocol(int i) { return i == 0 ? "RDP" : "VNC"; }

    std::vector<fw::InputBox*> all_inputs() {
        return {&vpn_name_, &vpn_gateway_, &vpn_user_, &vpn_password_, &vpn_psk_, &vpn_file_,
                &remote_name_, &remote_host_, &remote_port_, &remote_user_};
    }
    std::vector<fw::InputBox*> active_inputs() {
        if (mode_ != Mode::Vpn)
            return {&remote_name_, &remote_host_, &remote_port_, &remote_user_};
        std::vector<fw::InputBox*> inputs{&vpn_name_, &vpn_gateway_, &vpn_user_};
        if (vpn_protocol_ == 0) {
            inputs.push_back(&vpn_password_);
            inputs.push_back(&vpn_psk_);
        }
        if (vpn_protocol_ == 1 || vpn_protocol_ == 2) inputs.push_back(&vpn_file_);
        return inputs;
    }
    void redraw() { if (on_redraw) on_redraw(); }
    void focus_input(fw::InputBox* selected) {
        for (fw::InputBox* input : active_inputs()) input->set_focused(input == selected);
    }

    static void draw_button(fw::Cairo& c, const ui::Rect& r, const std::string& label,
                            bool hover, bool primary = false) {
        const auto& t = theme::active_tokens();
        c.fill_stroke_rounded_rect(r.x, r.y, r.w, r.h, 6,
            primary ? (hover ? t.accent_hover : t.accent) : (hover ? t.surface_hover : t.surface_card),
            primary ? t.accent : t.border, 1);
        c.text_centered_raw(r, label, 12.5, primary ? t.on_accent : t.text_primary, true);
    }
    static void draw_input(fw::Cairo& c, fw::InputBox& input, const ui::Rect& r,
                           const char* label) {
        const auto& t = theme::active_tokens();
        // Keep the caption in its own row, well above the InputBox placeholder.
        c.text(r.x, r.y - 12, label, 11.0, t.text_secondary, true);
        input.set_rect(r);
        input.draw(c.raw());
    }

    ui::controls::Checkbox& active_remember_checkbox() {
        return mode_ == Mode::Vpn ? remember_vpn_ : remember_remote_;
    }

    static std::string hex_encode(const std::string& value) {
        static const char digits[] = "0123456789abcdef";
        std::string out;
        out.reserve(value.size() * 2);
        for (unsigned char ch : value) {
            out.push_back(digits[ch >> 4]);
            out.push_back(digits[ch & 0x0f]);
        }
        return out;
    }

    static bool hex_decode(const std::string& encoded, std::string& value) {
        if (encoded.size() % 2 != 0 || encoded.size() > 8192) return false;
        auto nibble = [](char ch) -> int {
            if (ch >= '0' && ch <= '9') return ch - '0';
            if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
            if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
            return -1;
        };
        value.clear();
        value.reserve(encoded.size() / 2);
        for (size_t i = 0; i < encoded.size(); i += 2) {
            int hi = nibble(encoded[i]), lo = nibble(encoded[i + 1]);
            if (hi < 0 || lo < 0) { value.clear(); return false; }
            value.push_back(static_cast<char>((hi << 4) | lo));
        }
        return value.find('\0') == std::string::npos;
    }

    std::string remembered_form_path() const {
        const std::string dir = sysutil::config_dir();
        return dir + (mode_ == Mode::Vpn ? "/vpn-form-settings" : "/remote-desktop-form-settings");
    }

    static bool write_private_file(const std::string& path, const std::string& contents) {
        const std::string dir = sysutil::config_dir();
        struct stat dir_st{};
        if (lstat(dir.c_str(), &dir_st) != 0 || !S_ISDIR(dir_st.st_mode) ||
            dir_st.st_uid != geteuid()) return false;

        const std::string tmp = path + ".tmp." + std::to_string((long long)getpid());
        int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd < 0) return false;
        bool ok = fchmod(fd, 0600) == 0;
        size_t offset = 0;
        while (ok && offset < contents.size()) {
            ssize_t n = write(fd, contents.data() + offset, contents.size() - offset);
            if (n < 0) { if (errno == EINTR) continue; ok = false; break; }
            offset += static_cast<size_t>(n);
        }
        if (ok && fsync(fd) != 0) ok = false;
        if (close(fd) != 0) ok = false;
        if (ok && std::rename(tmp.c_str(), path.c_str()) != 0) ok = false;
        if (!ok) unlink(tmp.c_str());
        return ok;
    }

    static bool read_private_file(const std::string& path, std::string& contents) {
        const std::string dir = sysutil::config_dir();
        struct stat dir_st{};
        if (lstat(dir.c_str(), &dir_st) != 0 || !S_ISDIR(dir_st.st_mode) ||
            dir_st.st_uid != geteuid()) return false;
        int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW);
        if (fd < 0) return false;
        struct stat st{};
        bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
                  st.st_uid == geteuid() && st.st_size >= 0 && st.st_size <= 16384;
        if (ok && fchmod(fd, 0600) != 0) ok = false;
        contents.clear();
        char buffer[1024];
        while (ok) {
            ssize_t n = read(fd, buffer, sizeof(buffer));
            if (n < 0) { if (errno == EINTR) continue; ok = false; break; }
            if (n == 0) break;
            contents.append(buffer, static_cast<size_t>(n));
            if (contents.size() > 16384) { ok = false; break; }
        }
        close(fd);
        if (!ok) contents.clear();
        return ok;
    }

    bool save_remembered_form() {
        std::vector<std::string> values;
        if (mode_ == Mode::Vpn) {
            values = {std::to_string(vpn_protocol_), vpn_name_.text(), vpn_gateway_.text(),
                      vpn_user_.text(), vpn_file_.text()};
        } else {
            values = {std::to_string(remote_protocol_), remote_name_.text(), remote_host_.text(),
                      remote_port_.text(), remote_user_.text()};
        }
        std::ostringstream out;
        out << "XLIVE-CONNECTIVITY-FORM-1\n";
        for (const auto& value : values) out << hex_encode(value) << '\n';
        return write_private_file(remembered_form_path(), out.str());
    }

    bool remove_remembered_form() {
        const std::string dir = sysutil::config_dir();
        struct stat dir_st{};
        if (lstat(dir.c_str(), &dir_st) != 0 || !S_ISDIR(dir_st.st_mode) ||
            dir_st.st_uid != geteuid()) return false;
        const std::string path = remembered_form_path();
        struct stat st{};
        if (lstat(path.c_str(), &st) != 0) return errno == ENOENT;
        if (!S_ISREG(st.st_mode) || st.st_uid != geteuid()) return false;
        return unlink(path.c_str()) == 0;
    }

    void persist_if_remembered() {
        if (!active_remember_checkbox().checked()) return;
        if (!save_remembered_form()) {
            (void)remove_remembered_form();
            status_ = "Could not securely save these form settings.";
            active_remember_checkbox().set_checked(false);
            redraw();
        }
    }

    void set_remember_enabled(bool enabled) {
        if (enabled) {
            if (save_remembered_form()) status_ = "These non-secret settings will be remembered on this device.";
            else {
                (void)remove_remembered_form();
                active_remember_checkbox().set_checked(false);
                status_ = "Could not securely save these form settings.";
            }
        } else {
            status_ = remove_remembered_form()
                ? "Remembered form settings were removed."
                : "Could not remove the remembered form settings.";
        }
        redraw();
    }

    void restore_remembered_form() {
        active_remember_checkbox().set_checked(false);
        std::string contents;
        if (!read_private_file(remembered_form_path(), contents)) return;
        std::istringstream input(contents);
        std::string line, values[5];
        if (!std::getline(input, line) || line != "XLIVE-CONNECTIVITY-FORM-1") return;
        for (std::string& value : values) {
            std::string encoded;
            if (!std::getline(input, encoded) || !hex_decode(encoded, value)) return;
        }
        char* end = nullptr;
        long protocol = std::strtol(values[0].c_str(), &end, 10);
        if (end == values[0].c_str() || *end != '\0') return;
        if (mode_ == Mode::Vpn) {
            if (protocol < 0 || protocol > 4) return;
            vpn_protocol_ = static_cast<int>(protocol);
            vpn_name_.set_text(values[1], true);
            vpn_gateway_.set_text(values[2], true);
            vpn_user_.set_text(values[3], true);
            vpn_file_.set_text(values[4], true);
        } else {
            if (protocol < 0 || protocol > 1) return;
            remote_protocol_ = static_cast<int>(protocol);
            remote_name_.set_text(values[1], true);
            remote_host_.set_text(values[2], true);
            remote_port_.set_text(values[3], true);
            remote_user_.set_text(values[4], true);
        }
        active_remember_checkbox().set_checked(true);
        status_ = "Restored remembered non-secret form settings.";
    }
    void draw_status(fw::Cairo& c, int y, int w) {
        const auto& t = theme::active_tokens();
        status_rect_ = {16, y - 16, std::max(0, w - 32), 22};
        cairo_save(c.raw());
        cairo_rectangle(c.raw(), status_rect_.x, status_rect_.y, status_rect_.w, status_rect_.h);
        cairo_clip(c.raw());
        if (!status_.empty()) c.text(16, y, status_, 11.5, t.text_secondary);
        cairo_restore(c.raw());
        if (busy_) c.text(std::max(16, w - 100), y, "Working...", 11.5, t.accent);
    }

    void draw_protocol_menu(fw::Cairo& c, int w) {
        const auto& t = theme::active_tokens();
        const int count = mode_ == Mode::Vpn ? 5 : 2;
        const int menu_x = protocol_rect_.x;
        const int menu_y = protocol_rect_.y + protocol_rect_.h + 8;
        const int menu_w = mode_ == Mode::Vpn ? std::min(286, w - 32) : std::min(190, w - 32);
        const int row_h = 42;
        protocol_option_rects_.clear();
        ui::Rect menu{menu_x, menu_y, menu_w, count * row_h + 8};
        c.fill_stroke_rounded_rect(menu.x, menu.y, menu.w, menu.h, 10,
                                   t.surface_card, t.border, 1.2);
        for (int i = 0; i < count; ++i) {
            ui::Rect option{menu_x + 5, menu_y + 4 + i * row_h, menu_w - 10, row_h};
            protocol_option_rects_.push_back(option);
            const bool selected = mode_ == Mode::Vpn ? vpn_protocol_ == i : remote_protocol_ == i;
            const bool hovered = hover_ == 200 + i;
            if (selected || hovered)
                c.fill_rounded_rect(option.x, option.y, option.w, option.h, 7,
                                    selected ? t.surface_selected : t.surface_hover);
            const std::string label = mode_ == Mode::Vpn ? vpn_protocol_name(i) : remote_protocol_name(i);
            c.text(option.x + 14, option.y + 27, label, 13.0,
                   selected ? t.text_primary : t.text_secondary, selected);
            if (selected) {
                c.stroke_circle(option.x + option.w - 18, option.y + 21, 5, 1.5, t.accent);
                c.fill_circle(option.x + option.w - 18, option.y + 21, 2.5, t.accent);
            }
        }
    }

    void draw_vpn(cairo_t* cr, int w, int h) {
        fw::Cairo c(cr);
        const auto& t = theme::active_tokens();
        const bool compact = w < 440;
        const bool import_file = vpn_protocol_ == 1 || vpn_protocol_ == 2;
        const bool direct_l2tp = vpn_protocol_ == 0;
        const int column_gap = 14;
        const int column_w = std::max(120, (w - 32 - column_gap) / 2);
        const int second_x = 16 + column_w + column_gap;
        const int second_w = std::max(120, w - 16 - second_x);

        protocol_rect_ = {16, 70, std::min(244, w - 32), 36};
        draw_button(c, protocol_rect_, std::string("VPN type: ") + vpn_protocol_name(vpn_protocol_) + "  v",
                    hover_ == 1);
        direct_rect_ = {};

        if (import_file) {
            vpn_name_.set_rect({}); vpn_name_.set_focused(false);
            vpn_gateway_.set_rect({}); vpn_user_.set_rect({});
            vpn_password_.set_rect({}); vpn_psk_.set_rect({});
            vpn_gateway_.set_focused(false); vpn_user_.set_focused(false);
            vpn_password_.set_focused(false); vpn_psk_.set_focused(false);
            draw_input(c, vpn_file_, {16, 148, w - 32, 36}, "CONFIG FILE PATH");
            c.text(16, 198, "The imported file supplies the profile name and settings.", 11.5, t.text_muted);
            remember_vpn_.set_rect({16, 220, std::min(280, w - 32), 26});
            remember_vpn_.draw(cr);
            remember_remote_.set_rect({});
            add_rect_ = {16, 254, 126, 36};
            refresh_rect_ = {152, 254, 112, 36};
            draw_status(c, 310, w);
            c.text(16, 340, "Saved VPN connections", 12.5, t.text_primary, true);
            list_y_ = 344;
        } else if (compact && direct_l2tp) {
            draw_input(c, vpn_name_, {16, 148, w - 32, 36}, "PROFILE NAME");
            vpn_file_.set_rect({}); vpn_file_.set_focused(false);
            draw_input(c, vpn_gateway_, {16, 212, w - 32, 36}, "VPN SERVER / GATEWAY");
            draw_input(c, vpn_user_, {16, 276, w - 32, 36}, "USERNAME");
            draw_input(c, vpn_password_, {16, 340, w - 32, 36}, "VPN PASSWORD");
            draw_input(c, vpn_psk_, {16, 404, w - 32, 36}, "IPSEC PRE-SHARED KEY");
            remember_vpn_.set_rect({16, 448, std::min(280, w - 32), 26});
            remember_vpn_.draw(cr);
            remember_remote_.set_rect({});
            add_rect_ = {16, 482, 100, 36};
            direct_rect_ = {124, 482, 132, 36};
            refresh_rect_ = {264, 482, 92, 36};
            draw_status(c, 538, w);
            c.text(16, 568, "Saved VPN connections", 12.5, t.text_primary, true);
            list_y_ = 572;
        } else if (compact) {
            draw_input(c, vpn_name_, {16, 148, w - 32, 36}, "PROFILE NAME");
            vpn_file_.set_rect({}); vpn_file_.set_focused(false);
            vpn_password_.set_rect({}); vpn_password_.set_focused(false);
            vpn_psk_.set_rect({}); vpn_psk_.set_focused(false);
            draw_input(c, vpn_gateway_, {16, 212, w - 32, 36}, "VPN SERVER / GATEWAY");
            draw_input(c, vpn_user_, {16, 276, w - 32, 36}, "USERNAME");
            remember_vpn_.set_rect({16, 320, std::min(280, w - 32), 26});
            remember_vpn_.draw(cr);
            remember_remote_.set_rect({});
            add_rect_ = {16, 354, 126, 36};
            refresh_rect_ = {152, 354, 112, 36};
            draw_status(c, 410, w);
            c.text(16, 440, "Saved VPN connections", 12.5, t.text_primary, true);
            list_y_ = 444;
        } else if (direct_l2tp) {
            draw_input(c, vpn_name_, {16, 148, column_w, 36}, "PROFILE NAME");
            vpn_file_.set_rect({}); vpn_file_.set_focused(false);
            draw_input(c, vpn_gateway_, {second_x, 148, second_w, 36}, "VPN SERVER / GATEWAY");
            draw_input(c, vpn_user_, {16, 212, column_w, 36}, "USERNAME");
            draw_input(c, vpn_password_, {second_x, 212, second_w, 36}, "VPN PASSWORD");
            draw_input(c, vpn_psk_, {16, 276, w - 32, 36}, "IPSEC PRE-SHARED KEY");
            remember_vpn_.set_rect({16, 320, std::min(280, w - 32), 26});
            remember_vpn_.draw(cr);
            remember_remote_.set_rect({});
            add_rect_ = {16, 354, 100, 36};
            direct_rect_ = {124, 354, 132, 36};
            refresh_rect_ = {264, 354, 92, 36};
            draw_status(c, 410, w);
            c.text(16, 440, "Saved VPN connections", 12.5, t.text_primary, true);
            list_y_ = 444;
        } else {
            draw_input(c, vpn_name_, {16, 148, column_w, 36}, "PROFILE NAME");
            vpn_file_.set_rect({}); vpn_file_.set_focused(false);
            vpn_password_.set_rect({}); vpn_password_.set_focused(false);
            vpn_psk_.set_rect({}); vpn_psk_.set_focused(false);
            draw_input(c, vpn_gateway_, {second_x, 148, second_w, 36}, "VPN SERVER / GATEWAY");
            draw_input(c, vpn_user_, {16, 212, column_w, 36}, "USERNAME");
            remember_vpn_.set_rect({16, 260, std::min(280, w - 32), 26});
            remember_vpn_.draw(cr);
            remember_remote_.set_rect({});
            add_rect_ = {16, 294, 126, 36};
            refresh_rect_ = {152, 294, 112, 36};
            draw_status(c, 350, w);
            c.text(16, 380, "Saved VPN connections", 12.5, t.text_primary, true);
            list_y_ = 384;
        }
        draw_button(c, add_rect_, "Add VPN", hover_ == 2, true);
        if (direct_rect_.w > 0)
            draw_button(c, direct_rect_, standalone_active_ ? "Disconnect direct" : "Connect direct",
                        hover_ == 4, !standalone_active_);
        draw_button(c, refresh_rect_, "Refresh", hover_ == 3);
        const int log_top = std::max(list_y_ + 64, h - 118);
        list_rect_ = {16, list_y_, w - 32, std::max(44, log_top - list_y_ - 4)};
        draw_vpn_rows(c, w, h);
        draw_vpn_log(c, w, h);
        if (protocol_menu_open_) draw_protocol_menu(c, w);
    }

    void log_vpn(const std::string& message) {
        if (message.empty()) return;
        // Keep a complete recent troubleshooting session; the UI only displays a
        // viewport, while right-click copies every retained line.
        vpn_log_.push_back(message);
        if (vpn_log_.size() > 256)
            vpn_log_.erase(vpn_log_.begin(), vpn_log_.begin() + 64);
    }

    void draw_vpn_log(fw::Cairo& c, int w, int h) {
        const auto& t = theme::active_tokens();
        const int top = std::max(list_y_ + 64, h - 118);
        const ui::Rect box{16, top, w - 32, std::max(74, h - top - 8)};
        log_rect_ = box;
        c.fill_stroke_rounded_rect(box.x, box.y, box.w, box.h, 7, t.surface_card, t.border, 1);
        c.text(box.x + 10, box.y + 18, "Connection log (right-click to copy full log)", 11.5, t.text_primary, true);
        cairo_save(c.raw());
        cairo_rectangle(c.raw(), box.x + 8, box.y + 25, box.w - 16, box.h - 29);
        cairo_clip(c.raw());
        if (vpn_log_.empty()) c.text(box.x + 10, box.y + 42, "Connect or disconnect to see progress here.", 10.5, t.text_muted);
        else {
            const int rows = std::max(1, (box.h - 32) / 14);
            const int max_scroll = std::max(0, (int)vpn_log_.size() - rows);
            log_scroll_ = std::clamp(log_scroll_, 0, max_scroll);
            const int first = std::max(0, (int)vpn_log_.size() - rows - log_scroll_);
            const int last = std::min((int)vpn_log_.size(), first + rows);
            for (int i = first; i < last; ++i) {
                std::string line = vpn_log_[(size_t)i];
                std::replace(line.begin(), line.end(), '\r', ' ');
                std::replace(line.begin(), line.end(), '\n', ' ');
                c.text(box.x + 10, box.y + 41 + (i - first) * 14, line, 10.0, t.text_secondary);
            }
        }
        cairo_restore(c.raw());
    }

    void draw_vpn_rows(fw::Cairo& c, int w, int /*h*/) {
        const auto& t = theme::active_tokens();
        row_primary_.clear(); row_delete_.clear();
        const int y0 = list_y_ + 6, row_h = 36;
        visible_rows_ = std::max(1, std::min(5, (list_rect_.h - 8) / 38));
        for (int r = 0; r < visible_rows_; ++r) {
            const int i = list_scroll_ + r;
            if (i >= (int)vpn_profiles_.size()) break;
            const auto& p = vpn_profiles_[(size_t)i];
            ui::Rect row{16, y0 + r * row_h, w - 32, 32};
            c.fill_stroke_rounded_rect(row.x, row.y, row.w, row.h, 5,
                p.active ? t.surface_selected : t.surface_card, t.border, 1);
            cairo_save(c.raw());
            cairo_rectangle(c.raw(), row.x + 8, row.y + 2, std::max(40, row.w - 174), row.h - 4);
            cairo_clip(c.raw());
            c.text(row.x + 10, row.y + 23, p.name + "  (" + p.type + ")",
                   12.5, t.text_primary, p.active);
            cairo_restore(c.raw());
            const bool direct = p.uuid == "xlight-standalone";
            ui::Rect primary{row.x + row.w - (direct ? 92 : 154), row.y + 3, direct ? 82 : 78, 26};
            ui::Rect del = direct ? ui::Rect{} : ui::Rect{row.x + row.w - 68, row.y + 3, 58, 26};
            row_primary_.push_back(primary); row_delete_.push_back(del);
            draw_button(c, primary, p.active ? "Disconnect" : "Connect", hover_ == 10 + r,
                        !p.active);
            if (!direct) draw_button(c, del, "Remove", hover_ == 100 + r);
        }
        if (vpn_profiles_.empty()) {
            cairo_save(c.raw());
            cairo_rectangle(c.raw(), 18, y0 + 4, std::max(0, w - 36), 48);
            cairo_clip(c.raw());
            c.text(18, y0 + 26, "No saved VPN profiles yet. Add a connection or import a configuration.", 12, t.text_muted);
            cairo_restore(c.raw());
        }
    }

    void draw_remote(cairo_t* cr, int w, int h) {
        log_rect_ = {};
        fw::Cairo c(cr);
        const auto& t = theme::active_tokens();
        const bool compact = w < 440;
        const int column_gap = 14;
        const int column_w = std::max(120, (w - 32 - column_gap) / 2);
        const int second_x = 16 + column_w + column_gap;

        protocol_rect_ = {16, 70, std::min(180, w - 32), 36};
        draw_button(c, protocol_rect_, std::string("Protocol: ") + remote_protocol_name(remote_protocol_) + "  v",
                    hover_ == 1);
        if (compact) {
            draw_input(c, remote_name_, {16, 148, w - 32, 36}, "PROFILE NAME");
            draw_input(c, remote_host_, {16, 212, w - 32, 36}, "HOSTNAME / IP");
            draw_input(c, remote_port_, {16, 276, 90, 36}, "PORT");
            draw_input(c, remote_user_, {122, 276, w - 138, 36}, "USERNAME (OPTIONAL)");
            remember_remote_.set_rect({16, 320, std::min(280, w - 32), 26});
            remember_remote_.draw(cr);
            remember_vpn_.set_rect({});
            add_rect_ = {16, 354, 154, 36};
            draw_status(c, 410, w);
            c.text(16, 440, "Saved remote desktop connections", 12.5, t.text_primary, true);
            list_y_ = 444;
        } else {
            draw_input(c, remote_name_, {16, 148, column_w, 36}, "PROFILE NAME");
            draw_input(c, remote_host_, {second_x, 148, w - 16 - second_x, 36}, "HOSTNAME / IP");
            draw_input(c, remote_port_, {16, 212, 90, 36}, "PORT");
            draw_input(c, remote_user_, {122, 212, w - 138, 36}, "USERNAME (OPTIONAL)");
            remember_remote_.set_rect({16, 260, std::min(280, w - 32), 26});
            remember_remote_.draw(cr);
            remember_vpn_.set_rect({});
            add_rect_ = {16, 294, 154, 36};
            draw_status(c, 350, w);
            c.text(16, 380, "Saved remote desktop connections", 12.5, t.text_primary, true);
            list_y_ = 384;
        }
        refresh_rect_ = {};
        draw_button(c, add_rect_, "Save connection", hover_ == 2, true);
        list_rect_ = {16, list_y_, w - 32, std::max(70, h - list_y_ - 10)};
        draw_remote_rows(c, w, h);
        if (protocol_menu_open_) draw_protocol_menu(c, w);
    }

    void draw_remote_rows(fw::Cairo& c, int w, int h) {
        const auto& t = theme::active_tokens();
        row_primary_.clear(); row_delete_.clear();
        const int y0 = list_y_ + 6, row_h = 36;
        visible_rows_ = std::max(1, std::min(5, (h - y0 - 8) / 38));
        for (int r = 0; r < visible_rows_; ++r) {
            const int i = list_scroll_ + r;
            if (i >= (int)remote_profiles_.size()) break;
            const auto& p = remote_profiles_[(size_t)i];
            ui::Rect row{16, y0 + r * row_h, w - 32, 32};
            c.fill_stroke_rounded_rect(row.x, row.y, row.w, row.h, 5, t.surface_card, t.border, 1);
            cairo_save(c.raw());
            cairo_rectangle(c.raw(), row.x + 8, row.y + 2, std::max(40, row.w - 174), row.h - 4);
            cairo_clip(c.raw());
            c.text(row.x + 10, row.y + 23,
                   p.name + "  (" + p.protocol + ")  " + p.host + ":" + p.port,
                   12.5, t.text_primary, true);
            cairo_restore(c.raw());
            ui::Rect primary{row.x + row.w - 154, row.y + 3, 78, 26};
            ui::Rect del{row.x + row.w - 68, row.y + 3, 58, 26};
            row_primary_.push_back(primary); row_delete_.push_back(del);
            draw_button(c, primary, "Connect", hover_ == 10 + r, true);
            draw_button(c, del, "Remove", hover_ == 100 + r);
        }
        if (remote_profiles_.empty()) {
            cairo_save(c.raw());
            cairo_rectangle(c.raw(), 18, y0 + 4, std::max(0, w - 36), 48);
            cairo_clip(c.raw());
            c.text(18, y0 + 26, "No saved remote desktop connections yet.", 12, t.text_muted);
            cairo_restore(c.raw());
        }
    }

    static std::string nmcli_path() {
        const char* paths[] = {"/usr/bin/nmcli", "/bin/nmcli", "/usr/sbin/nmcli", "/usr/local/bin/nmcli"};
        for (const char* p : paths) if (access(p, X_OK) == 0) return p;
        return {};
    }
    static std::string remmina_path() {
        const char* paths[] = {"/usr/bin/remmina", "/bin/remmina", "/usr/local/bin/remmina"};
        for (const char* p : paths) if (access(p, X_OK) == 0) return p;
        return {};
    }
    static std::string vncviewer_path() {
        const char* paths[] = {"/usr/bin/vncviewer", "/usr/bin/xtigervncviewer", "/usr/local/bin/vncviewer"};
        for (const char* p : paths) if (access(p, X_OK) == 0) return p;
        return {};
    }
    static std::string join_args(const std::vector<std::string>& args) {
        std::string command;
        for (const auto& arg : args) {
            if (!command.empty()) command += " ";
            command += sysutil::shell_quote(arg);
        }
        return command;
    }
    void run_command(const std::vector<std::string>& args,
                     std::function<void(bool, const std::string&)> completion) {
        if (args.empty()) { if (completion) completion(false, "No command was supplied."); return; }
        const std::string command = "timeout --signal=TERM 60s " + join_args(args) +
            " 2>&1; rc=$?; printf '\\n__XLIVE_RC=%d__\\n' \"$rc\"";
        wm().async.run(command, [completion = std::move(completion)](const std::string& output) {
            const std::string marker = "__XLIVE_RC=";
            size_t p = output.rfind(marker);
            if (p == std::string::npos) { if (completion) completion(false, output.empty() ? "Command timed out or did not return a result." : output); return; }
            int rc = std::atoi(output.c_str() + p + marker.size());
            std::string detail = output.substr(0, p);
            while (!detail.empty() && (detail.back() == '\n' || detail.back() == '\r')) detail.pop_back();
            if (completion) completion(rc == 0, rc == 124 ? "NetworkManager did not respond before the 60 second timeout." : detail);
        });
    }

    static std::vector<std::string> split_escaped(const std::string& line) {
        std::vector<std::string> fields(1);
        bool escaped = false;
        for (char ch : line) {
            if (escaped) { fields.back().push_back(ch); escaped = false; }
            else if (ch == '\\') escaped = true;
            else if (ch == ':') fields.emplace_back();
            else fields.back().push_back(ch);
        }
        if (escaped) fields.back().push_back('\\');
        return fields;
    }
    void refresh_vpn(const std::string& final_status = {}) {
        const std::string nm = nmcli_path();
        if (nm.empty()) {
            vpn_profiles_.clear();
            if (standalone_active_)
                vpn_profiles_.push_back({"Standalone L2TP/IPsec", "xlight-standalone", "direct", true});
            status_ = standalone_active_ ? "Standalone L2TP/IPsec connected." :
                "NetworkManager is unavailable. Use Connect direct for standalone L2TP/IPsec.";
            redraw();
            return;
        }
        busy_ = true; status_ = "Reading saved VPN profiles..."; redraw();
        log_vpn("Reading saved VPN profiles from NetworkManager.");
        run_command({nm, "--terse", "--escape", "yes", "--fields", "NAME,UUID,TYPE", "connection", "show"},
            [this, nm, final_status](bool ok, const std::string& output) {
                busy_ = false;
                if (!ok) { status_ = output.empty() ? "Could not read NetworkManager profiles." : output;
                    log_vpn("Profile read failed: " + status_); redraw(); return; }
                vpn_profiles_.clear();
                std::istringstream lines(output);
                std::string line;
                while (std::getline(lines, line)) {
                    auto f = split_escaped(line);
                    if (f.size() < 3) continue;
                    std::string type = f[2];
                    std::transform(type.begin(), type.end(), type.begin(), [](unsigned char c){ return (char)std::tolower(c); });
                    if (type == "vpn" && !f[1].empty()) vpn_profiles_.push_back({f[0], f[1], type, false});
                }
                run_command({nm, "--terse", "--escape", "yes", "--fields", "UUID", "connection", "show", "--active"},
                    [this, final_status](bool active_ok, const std::string& active_output) {
                        if (active_ok) {
                            std::istringstream active_lines(active_output); std::string uuid;
                            while (std::getline(active_lines, uuid)) {
                                uuid = sysutil::trim(uuid);
                                for (auto& p : vpn_profiles_) if (p.uuid == uuid) p.active = true;
                            }
                        }
                        if (standalone_active_)
                            vpn_profiles_.insert(vpn_profiles_.begin(),
                                {"Standalone L2TP/IPsec", "xlight-standalone", "direct", true});
                        status_ = !final_status.empty() ? final_status :
                            (vpn_profiles_.empty()
                                ? "No saved VPN profiles. Choose a protocol above to create or import one."
                                : std::to_string(vpn_profiles_.size()) + " saved VPN profile(s) found.");
                        list_scroll_ = 0; redraw();
                        log_vpn(status_);
                    });
            });
    }

    void add_vpn_profile() {
        if (busy_) return;
        const std::string nm = nmcli_path();
        if (nm.empty()) { status_ = "NetworkManager is required for profile management; no network manager was installed or changed."; redraw(); return; }
        const std::string name = sysutil::trim(vpn_name_.text());
        const std::string gateway = sysutil::trim(vpn_gateway_.text());
        const std::string user = sysutil::trim(vpn_user_.text());
        const bool importing = vpn_protocol_ == 1 || vpn_protocol_ == 2;
        if (!importing && (name.empty() || name.size() > 80 || name.find_first_of("\r\n") != std::string::npos)) {
            status_ = "Enter a valid connection name."; redraw(); return;
        }
        std::vector<std::string> args;
        if (importing) {
            const std::string path = sysutil::trim(vpn_file_.text());
            struct stat st{};
            if (path.empty() || stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || access(path.c_str(), R_OK) != 0) {
                status_ = "Select a readable regular configuration file."; redraw(); return;
            }
            args = {nm, "connection", "import", "type", vpn_protocol_ == 1 ? "openvpn" : "wireguard", "file", path};
        } else {
            if (gateway.empty() || gateway.size() > 253 ||
                gateway.find_first_of("\r\n\t ,") != std::string::npos) {
                status_ = "Enter a valid VPN gateway hostname or IP address."; redraw(); return;
            }
            std::string data;
            std::string type = vpn_type(vpn_protocol_);
            if ((vpn_protocol_ == 0 || vpn_protocol_ == 3) &&
                (!user.empty() && (user.size() > 128 || user.find_first_of("\r\n,") != std::string::npos))) {
                status_ = "Username contains unsupported characters."; redraw(); return;
            }
            if (vpn_protocol_ == 0) {
                data = "gateway=" + gateway +
                       ",ipsec-enabled=yes,machine-auth-type=psk,user-auth-type=password," 
                       "ipsec-psk-flags=2,password-flags=2";
                if (!user.empty()) data += ",user=" + user;
            } else if (vpn_protocol_ == 3) {
                data = "address=" + gateway + ",method=eap,virtual=yes,password-flags=2";
                if (!user.empty()) data += ",user=" + user;
            } else {
                data = "gateway=" + gateway + ",cookie-flags=2";
            }
            args = {nm, "connection", "add", "type", "vpn", "con-name", name,
                    "vpn-type", type};
            if (vpn_protocol_ == 4) {
                if (!user.empty()) { args.push_back("vpn.user-name"); args.push_back(user); }
            } else {
                args.push_back("vpn.data"); args.push_back(data);
            }
        }
        busy_ = true; status_ = "Creating VPN profile..."; redraw();
        log_vpn("Creating " + std::string(vpn_protocol_name(vpn_protocol_)) + " profile.");
        run_command(args, [this](bool ok, const std::string& detail) {
            busy_ = false;
            status_ = ok ? "VPN profile created. Activate it from the saved connections list." :
                           (detail.empty() ? "Could not create the VPN profile." : detail);
            if (ok) {
                log_vpn("VPN profile created.");
                vpn_name_.clear(false); vpn_gateway_.clear(false); vpn_user_.clear(false); vpn_file_.clear(false);
                refresh_vpn("VPN profile created.");
            } else { log_vpn("Profile creation failed: " + status_); redraw(); }
        });
    }

    void finish_vpn_activation(bool ok, const std::string& detail) {
        busy_ = false;
        if (ok) status_ = "VPN connected.";
        else {
            std::string lower = detail;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return (char)std::tolower(c); });
            if (lower.find("secret") != std::string::npos || lower.find("agent") != std::string::npos ||
                lower.find("password") != std::string::npos) {
                status_ = "VPN authentication needs an active NetworkManager SecretAgent. Xlight does not store VPN secrets.";
                if (!detail.empty()) status_ += " " + detail;
            } else status_ = detail.empty()
                ? "VPN connection failed. Check the VPN plugin and server settings." : detail;
        }
        log_vpn(status_);
        refresh_vpn(status_);
    }

    static bool nm_connection_type_is_base(const std::string& type) {
        static const char* types[] = {
            "802-3-ethernet", "802-11-wireless", "gsm", "cdma", "bluetooth",
            "wimax", "infiniband", "adsl", "pppoe"
        };
        for (const char* candidate : types) if (type == candidate) return true;
        return false;
    }

    static std::string nm_vpn_data_value(const std::string& data, const std::string& key) {
        size_t start = 0;
        while (start < data.size()) {
            size_t end = data.find_first_of(",\r\n", start);
            if (end == std::string::npos) end = data.size();
            const std::string item = sysutil::trim(data.substr(start, end - start));
            const size_t equal = item.find('=');
            if (equal != std::string::npos &&
                sysutil::trim(item.substr(0, equal)) == key) {
                std::string value = sysutil::trim(item.substr(equal + 1));
                if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                    value = value.substr(1, value.size() - 2);
                return value;
            }
            start = end + 1;
        }
        return {};
    }

    void activate_vpn_with_networkmanager(const std::string& nm, const std::string& uuid) {
        busy_ = true;
        status_ = "Requesting VPN activation from NetworkManager...";
        log_vpn("An active NetworkManager physical base profile exists; NetworkManager will select the VPN base device using its default route.");
        log_vpn("Xlight's SecretAgent is registered for interactive VPN credentials.");
        redraw();
        run_command({nm, "--wait", "45", "connection", "up", "uuid", uuid},
            [this](bool ok, const std::string& detail) {
                if (ok) {
                    log_vpn("NetworkManager reports that the VPN activation command succeeded.");
                    finish_vpn_activation(true, {});
                    return;
                }
                log_vpn("NetworkManager activation failed: " +
                        (detail.empty() ? std::string("no diagnostic output") : detail));
                std::string lower = detail;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return (char)std::tolower(c); });
                if (lower.find("no secrets") != std::string::npos ||
                    lower.find("no agents") != std::string::npos ||
                    lower.find("secrets were required") != std::string::npos) {
                    finish_vpn_activation(false,
                        "NetworkManager could not obtain VPN credentials. Check the Xlight SecretAgent and retry. " + detail);
                    return;
                }
                finish_vpn_activation(false, detail);
            });
    }

    void vpn_up(const std::string& uuid) {
        const std::string nm = nmcli_path();
        if (nm.empty()) {
            log_vpn("NetworkManager executable is unavailable; saved profiles cannot be activated.");
            status_ = "NetworkManager is unavailable. Use Connect direct for standalone L2TP/IPsec.";
            redraw();
            return;
        }
        busy_ = true;
        status_ = "Checking NetworkManager base connection...";
        log_vpn("Checking active NetworkManager base connections before VPN activation.");
        redraw();
        run_command({nm, "--terse", "--escape", "yes", "--fields", "UUID,TYPE",
                     "connection", "show", "--active"},
            [this, nm, uuid](bool ok, const std::string& active_output) {
                if (!ok) {
                    log_vpn("Could not inspect active NetworkManager profiles: " + active_output);
                    busy_ = false;
                    status_ = "Could not inspect NetworkManager's active connections. See the connection log.";
                    redraw();
                    return;
                }
                bool has_base = false;
                std::string active_summary;
                std::istringstream lines(active_output);
                std::string line;
                while (std::getline(lines, line)) {
                    const auto fields = split_escaped(line);
                    if (fields.size() < 2) continue;
                    const std::string type = sysutil::trim(fields[1]);
                    if (!active_summary.empty()) active_summary += ", ";
                    active_summary += type;
                    if (nm_connection_type_is_base(type)) has_base = true;
                }
                log_vpn("NetworkManager active profile types: " +
                        (active_summary.empty() ? std::string("(none)") : active_summary));
                if (has_base) {
                    activate_vpn_with_networkmanager(nm, uuid);
                    return;
                }

                log_vpn("No active NetworkManager physical base profile was found. Externally managed links do not satisfy NetworkManager's VPN parent-connection requirement.");
                run_command({nm, "--terse", "--escape", "yes", "--fields",
                             "DEVICE,TYPE,STATE", "device", "status"},
                    [this](bool device_ok, const std::string& devices) {
                        if (device_ok) {
                            std::istringstream rows(devices);
                            std::string row;
                            while (std::getline(rows, row))
                                if (!sysutil::trim(row).empty())
                                    log_vpn("NetworkManager device: " + row);
                        } else {
                            log_vpn("NetworkManager device status unavailable: " + devices);
                        }
                    });

                run_command({nm, "-g", "vpn.service-type", "connection", "show", "uuid", uuid},
                    [this, nm, uuid](bool type_ok, const std::string& service_type) {
                        if (!type_ok) {
                            busy_ = false;
                            status_ = "Could not identify the saved VPN backend: " + service_type;
                            log_vpn(status_);
                            redraw();
                            return;
                        }
                        const std::string service = sysutil::trim(service_type);
                        log_vpn("Saved profile VPN service type: " + service);
                        if (service.find("l2tp") == std::string::npos) {
                            busy_ = false;
                            status_ = "No active NetworkManager base connection. This saved VPN type cannot use Xlight's standalone L2TP/IPsec fallback.";
                            log_vpn(status_);
                            redraw();
                            return;
                        }
                        run_command({nm, "-g", "vpn.user-name", "connection", "show", "uuid", uuid},
                            [this, nm, uuid](bool profile_user_ok, const std::string& profile_user_output) {
                                std::string profile_user = profile_user_ok ? sysutil::trim(profile_user_output) : std::string{};
                                if (profile_user == "--") profile_user.clear();
                                run_command({nm, "-g", "vpn.data", "connection", "show", "uuid", uuid},
                                    [this, profile_user](bool data_ok, const std::string& data) {
                                        busy_ = false;
                                        if (!data_ok) {
                                            status_ = "Could not read the saved L2TP profile's non-secret gateway settings: " + data;
                                            log_vpn(status_);
                                            redraw();
                                            return;
                                        }
                                        const std::string gateway = nm_vpn_data_value(data, "gateway");
                                        const std::string data_user = nm_vpn_data_value(data, "user");
                                        const std::string user = !profile_user.empty() ? profile_user : data_user;
                                        if (gateway.empty()) {
                                            status_ = "The saved L2TP profile has no readable gateway. Enter it in the VPN gateway field and choose Connect direct.";
                                            log_vpn(status_);
                                            redraw();
                                            return;
                                        }
                                        vpn_protocol_ = 0;
                                        vpn_gateway_.set_text(gateway);
                                        if (!user.empty()) vpn_user_.set_text(user);
                                        log_vpn("The saved profile is L2TP/IPsec. Switching to Xlight's standalone backend without changing the current network manager.");
                                        if (vpn_password_.text().empty() || vpn_psk_.text().empty()) {
                                            status_ = "NetworkManager has no active base connection. The saved gateway and any saved username were loaded; enter a username if needed, plus the VPN password and IPsec pre-shared key, then click Connect on the saved profile again or choose Connect direct.";
                                            log_vpn("Standalone fallback needs the PPP password and IPsec PSK; NetworkManager profile secrets are intentionally not exported.");
                                            redraw();
                                            return;
                                        }
                                        status_ = "Starting standalone L2TP/IPsec because NetworkManager has no active base connection...";
                                        log_vpn("Starting standalone L2TP/IPsec with the saved gateway and username.");
                                        redraw();
                                        vpn_standalone_toggle();
                                    });
                            });
                    });
            });
    }

    void vpn_down(const std::string& uuid) {
        if (uuid == "xlight-standalone") {
            vpn_standalone_toggle();
            return;
        }
        const std::string nm = nmcli_path();
        if (nm.empty()) return;
        busy_ = true; status_ = "Disconnecting VPN..."; redraw();
        run_command({nm, "connection", "down", "uuid", uuid},
            [this](bool ok, const std::string& detail) {
                busy_ = false; status_ = ok ? "VPN disconnected." : detail;
                refresh_vpn(status_);
            });
    }
    static void wipe_secret(std::string& value) {
        volatile char* bytes = value.empty() ? nullptr : &value[0];
        for (size_t i = 0; i < value.size(); ++i) bytes[i] = 0;
        value.clear();
    }

    static std::string json_escape(const std::string& value) {
        std::string out;
        for (unsigned char ch : value) {
            switch (ch) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (ch < 0x20) return {};
                    out.push_back(static_cast<char>(ch));
            }
        }
        return out;
    }

    void vpn_standalone_toggle() {
        if (busy_) return;
        if (access("/usr/bin/pkexec", X_OK) != 0 ||
            access("/usr/local/libexec/xlight-vpn-helper", X_OK) != 0) {
            status_ = "Standalone VPN support is not installed. Re-run sudo make install.";
            redraw();
            return;
        }
        std::string payload;
        if (standalone_active_) {
            payload = "{\"operation\":\"stop\"}";
            status_ = "Disconnecting standalone L2TP/IPsec...";
        } else {
            const std::string gateway = sysutil::trim(vpn_gateway_.text());
            const std::string username = vpn_user_.text();
            if (!safe_profile_text(gateway, 253) || !safe_profile_text(username, 128) ||
                !safe_profile_text(vpn_password_.text(), 768) ||
                !safe_profile_text(vpn_psk_.text(), 768)) {
                status_ = "Enter the VPN gateway, username, password and IPsec pre-shared key.";
                redraw();
                return;
            }
            const std::string j_gateway = json_escape(gateway);
            const std::string j_user = json_escape(username);
            std::string j_password = json_escape(vpn_password_.text());
            std::string j_psk = json_escape(vpn_psk_.text());
            if (j_gateway.empty() || j_user.empty() || j_password.empty() || j_psk.empty()) {
                wipe_secret(j_password);
                wipe_secret(j_psk);
                status_ = "VPN credentials contain unsupported control characters.";
                redraw();
                return;
            }
            payload = "{\"operation\":\"start\",\"gateway\":\"" + j_gateway +
                      "\",\"username\":\"" + j_user + "\",\"password\":\"" +
                      j_password + "\",\"psk\":\"" + j_psk + "\"}";
            wipe_secret(j_password);
            wipe_secret(j_psk);
            status_ = "Authorizing and starting standalone L2TP/IPsec...";
        }
        busy_ = true;
        log_vpn(status_);
        redraw();
        auto pending_log_line = std::make_shared<std::string>();
        wm().async.run("/usr/bin/pkexec /usr/local/libexec/xlight-vpn-helper", payload,
            [this, pending_log_line](const std::string& output) {
                // Flush a final line that did not end with a newline.
                const std::string final_line = sysutil::trim(*pending_log_line);
                if (!final_line.empty()) log_vpn(final_line);
                pending_log_line->clear();
                busy_ = false;
                const std::string detail = sysutil::trim(output);
                if (detail.find("Standalone L2TP/IPsec connected.") != std::string::npos) {
                    standalone_active_ = true;
                    status_ = "Standalone L2TP/IPsec connected.";
                } else if (detail.find("Standalone L2TP/IPsec disconnected.") != std::string::npos ||
                           detail.find("No standalone Xlight VPN session is active.") != std::string::npos) {
                    standalone_active_ = false;
                    status_ = "Standalone L2TP/IPsec disconnected.";
                } else {
                    status_ = detail.empty() ? "Standalone VPN operation failed or was cancelled." : detail;
                }
                standalone_active_ = access("/run/xlight-vpn-active", R_OK) == 0;
                vpn_password_.clear(false);
                vpn_psk_.clear(false);
                log_vpn(status_);
                refresh_vpn(status_);
            },
            [this, pending_log_line](const std::string& chunk) {
                // AsyncRunner delivers stdout/stderr while the helper is running.
                // Publish complete lines immediately so a stalled VPN stage is visible.
                pending_log_line->append(chunk);
                size_t newline = 0;
                while ((newline = pending_log_line->find('\\n')) != std::string::npos) {
                    const std::string line = sysutil::trim(pending_log_line->substr(0, newline));
                    pending_log_line->erase(0, newline + 1);
                    if (!line.empty()) log_vpn(line);
                }
                redraw();
            });
        std::fill(payload.begin(), payload.end(), '\0');
        vpn_password_.clear(false);
        vpn_psk_.clear(false);
    }

    void delete_vpn(const std::string& uuid) {
        const std::string nm = nmcli_path();
        if (nm.empty()) return;
        busy_ = true; status_ = "Removing VPN profile..."; redraw();
        run_command({nm, "connection", "delete", "uuid", uuid},
            [this](bool ok, const std::string& detail) {
                busy_ = false; status_ = ok ? "VPN profile removed." : detail;
                refresh_vpn(status_);
            });
    }

    static bool safe_profile_text(const std::string& s, size_t max_len) {
        return !s.empty() && s.size() <= max_len &&
               s.find('\0') == std::string::npos &&
               s.find('\r') == std::string::npos &&
               s.find('\n') == std::string::npos;
    }
    static std::string safe_component(const std::string& s) {
        std::string out;
        for (unsigned char c : s) {
            if (std::isalnum(c) || c == '-' || c == '_') out.push_back((char)c);
            else if (c == ' ' && !out.empty() && out.back() != '-') out.push_back('-');
            if (out.size() >= 48) break;
        }
        while (!out.empty() && out.back() == '-') out.pop_back();
        return out.empty() ? "connection" : out;
    }
    static std::string remote_dir() {
        std::string dir = sysutil::config_dir() + "/remote-desktop";
        if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return {};
        struct stat st{};
        if (lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) return {};
        if (chmod(dir.c_str(), 0700) != 0) return {};
        return dir;
    }
    void load_remote_profiles() {
        remote_profiles_.clear();
        const std::string dir = remote_dir();
        if (dir.empty()) { status_ = "The remote-desktop profile directory is unsafe or unavailable."; redraw(); return; }
        DIR* d = opendir(dir.c_str());
        if (!d) { status_ = "Could not open the Xlight remote-desktop profile directory."; redraw(); return; }
        while (dirent* ent = readdir(d)) {
            const std::string file = ent->d_name;
            if (file.size() < 9 || file.rfind("xlight-", 0) != 0 ||
                file.substr(file.size() - 8) != ".remmina") continue;
            const std::string path = dir + "/" + file;
            struct stat st{};
            if (lstat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) continue;
            if (chmod(path.c_str(), 0600) != 0) continue;
            std::ifstream in(path);
            if (!in) continue;
            RemoteProfile p; p.path = path;
            std::string line;
            while (std::getline(in, line)) {
                size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string key = line.substr(0, eq), val = line.substr(eq + 1);
                if (key == "name") p.name = val;
                else if (key == "protocol") p.protocol = val;
                else if (key == "server") {
                    size_t colon = val.rfind(':');
                    if (colon != std::string::npos) { p.host = val.substr(0, colon); p.port = val.substr(colon + 1); }
                } else if (key == "username") p.username = val;
            }
            if ((p.protocol == "RDP" || p.protocol == "VNC") && !p.host.empty()) remote_profiles_.push_back(std::move(p));
        }
        closedir(d);
        std::sort(remote_profiles_.begin(), remote_profiles_.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        status_ = remote_profiles_.empty() ? "No saved remote desktop connections yet." :
                  std::to_string(remote_profiles_.size()) + " saved connection(s).";
        list_scroll_ = 0; redraw();
    }
    void add_remote_profile() {
        const std::string name = sysutil::trim(remote_name_.text());
        const std::string host = sysutil::trim(remote_host_.text());
        const std::string user = sysutil::trim(remote_user_.text());
        std::string port = sysutil::trim(remote_port_.text());
        if (port.empty()) port = remote_protocol_ == 0 ? "3389" : "5900";
        char* end = nullptr;
        long port_num = std::strtol(port.c_str(), &end, 10);
        if (!safe_profile_text(name, 80) || !safe_profile_text(host, 253) ||
            !std::all_of(host.begin(), host.end(), [](unsigned char ch) {
                return std::isalnum(ch) || ch == '.' || ch == '-' || ch == ':' ||
                       ch == '[' || ch == ']' || ch == '%' || ch == '_';
            }) ||
            (!user.empty() && !safe_profile_text(user, 128)) ||
            end == port.c_str() || *end != '\0' || port_num < 1 || port_num > 65535) {
            status_ = "Enter a valid name, host, optional username and TCP port."; redraw(); return;
        }
        RemoteProfile p;
        p.name = name; p.protocol = remote_protocol(remote_protocol_);
        p.host = host; p.port = port; p.username = user;
        const std::string dir = remote_dir();
        if (dir.empty()) { status_ = "The remote-desktop profile directory is unsafe or unavailable."; redraw(); return; }
        std::string base = "xlight-" + safe_component(name);
        p.path = dir + "/" + base + ".remmina";
        for (int n = 2; access(p.path.c_str(), F_OK) == 0; ++n)
            p.path = dir + "/" + base + "-" + std::to_string(n) + ".remmina";
        std::string server = host;
        if (host.find(':') != std::string::npos && host.front() != '[') server = "[" + host + "]";
        server += ":" + port;
        std::string contents = "[remmina]\nname=" + name + "\nprotocol=" + p.protocol +
            "\nserver=" + server + "\nusername=" + user + "\n";
        int fd = ::open(p.path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd < 0) { status_ = "Could not safely create the profile file."; redraw(); return; }
        if (fchmod(fd, 0600) != 0) {
            close(fd); unlink(p.path.c_str());
            status_ = "Could not secure the connection profile permissions."; redraw(); return;
        }
        size_t off = 0;
        bool ok = true;
        while (off < contents.size()) {
            ssize_t n = write(fd, contents.data() + off, contents.size() - off);
            if (n < 0) { if (errno == EINTR) continue; ok = false; break; }
            off += (size_t)n;
        }
        if (fsync(fd) != 0) ok = false;
        close(fd);
        if (!ok) { unlink(p.path.c_str()); status_ = "Could not write the connection profile."; redraw(); return; }
        remote_profiles_.push_back(std::move(p));
        remote_name_.clear(false); remote_host_.clear(false); remote_port_.clear(false); remote_user_.clear(false);
        status_ = "Connection saved. Connect to launch Remmina or TigerVNC Viewer.";
        redraw();
    }
    void launch_remote(const RemoteProfile& p) {
        if (p.protocol == "RDP") {
            const std::string remmina = remmina_path();
            if (remmina.empty()) { status_ = "Remmina is not installed. Run make to install the remote desktop client."; redraw(); return; }
            wm().async.run(sysutil::shell_quote(remmina) + " -c " + sysutil::shell_quote(p.path),
                [this](const std::string&) {});
        } else {
            const std::string viewer = vncviewer_path();
            if (viewer.empty()) {
                const std::string remmina = remmina_path();
                if (remmina.empty()) { status_ = "Install Remmina or TigerVNC Viewer to connect to VNC servers."; redraw(); return; }
                wm().async.run(sysutil::shell_quote(remmina) + " -c " + sysutil::shell_quote(p.path),
                    [this](const std::string&) {});
            } else {
                std::string host = p.host.find(':') != std::string::npos && p.host.front() != '['
                    ? "[" + p.host + "]" : p.host;
                // TigerVNC uses host::port for an explicit TCP port; host:display
                // would interpret the value as a display number instead.
                std::string target = host + "::" + p.port;
                wm().async.run(sysutil::shell_quote(viewer) + " " + sysutil::shell_quote(target),
                    [this](const std::string&) {});
            }
        }
        status_ = "Launching " + p.protocol + " connection. Enter credentials in the client.";
        redraw();
    }
    void delete_remote(size_t index) {
        if (index >= remote_profiles_.size()) return;
        const std::string path = remote_profiles_[index].path;
        if (unlink(path.c_str()) != 0) { status_ = "Could not remove the saved profile."; redraw(); return; }
        remote_profiles_.erase(remote_profiles_.begin() + (long)index);
        status_ = "Remote desktop profile removed.";
        redraw();
    }
};

