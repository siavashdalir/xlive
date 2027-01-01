// popup_bluetooth.hpp - Bluetooth popup using bluetoothctl: power on/off, scan new devices, paired connect/disconnect.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "settings_ui.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class BluetoothPopup : public PopupBase {
public:
    struct BtDev {
        std::string mac;
        std::string display_name;
        bool paired = false;
        bool connected = false;
    };

private:
    Window w_ = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_ = false;
    int pw = 360, ph = 400;
    static constexpr int HDR_H = 44;

    bool powered = false;
    bool scanning = false;
    std::string scan_stream_buffer_;
    int scroll_y = 0;
    int total_h = 0;
    std::vector<BtDev> paired_devs;
    std::vector<BtDev> found_devs;

    struct HitBtn {
        ui::Rect r;
        std::function<void()> action;
    };
    std::vector<HitBtn> buttons;

public:
    Window win() const override { return w_; }
    bool is_open() const override { return open_; }

    void toggle(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (open_) { wm().close_popup(this); return; }
        scroll_y = 0;

        auto& api = wm();
        int x = std::clamp(anchor_cx - pw / 2, 8, std::max(8, api.scr_w - pw - 8));
        int y = (side == TaskbarSide::Bottom) ? (anchor_y - ph - 8) : (anchor_y + 8);
        y = std::clamp(y, 8, std::max(8, api.scr_h - ph - 8));

        XSetWindowAttributes a;
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask;
        w_ = XCreateWindow(api.dpy, api.root, x, y, (unsigned)pw, (unsigned)ph, 1,
                           ui::ctx().depth, InputOutput, ui::ctx().vis,
                           CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        set_ewmh_window_type(api.dpy, w_, "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU");
        cv = std::make_unique<ui::Canvas>(w_, pw, ph);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        XMapRaised(api.dpy, w_);
        open_ = true;
        api.open_popup(this, false);
        refresh_async();
    }

    void close() override {
        if (!open_) return;
        open_ = false;
        cv.reset();
        if (w_) { XDestroyWindow(wm().dpy, w_); w_ = 0; }
    }

    bool handle_xevent(XEvent& ev) override {
        if (!open_) return false;
        if (ev.type == Expose && ev.xexpose.window == w_ && cv) {
            cv->expose({ev.xexpose.x, ev.xexpose.y, ev.xexpose.width, ev.xexpose.height});
            return true;
        }
        if (ev.type == KeyPress && XLookupKeysym(&ev.xkey, 0) == XK_Escape) {
            wm().close_popup(this);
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
                for (auto& b : buttons) {
                    if (b.r.contains(x, y) && b.action) { b.action(); return true; }
                }
            }
            return true;
        }
        return false;
    }

private:
    static std::string strip_ansi(const std::string& in) {
        std::string out;
        out.reserve(in.size());
        for (size_t i = 0; i < in.size(); i++) {
            unsigned char c = (unsigned char)in[i];
            if (c == 0x1B) {
                if (i + 1 < in.size() && in[i + 1] == '[') {
                    i += 2;
                    while (i < in.size() && !((in[i] >= 'A' && in[i] <= 'Z') || (in[i] >= 'a' && in[i] <= 'z'))) i++;
                }
                continue;
            }
            if (c == 0x01 || c == 0x02 || c == '\r') continue;
            out += (char)c;
        }
        return out;
    }

    static bool is_mac_like(const std::string& text, const std::string& mac) {
        std::string t = sysutil::lower_str(sysutil::trim(text));
        if (t.empty()) return true;
        std::string m_colon = sysutil::lower_str(mac);
        std::string m_dash = m_colon;
        std::string m_under = m_colon;
        for (char& c : m_dash) if (c == ':') c = '-';
        for (char& c : m_under) if (c == ':') c = '_';
        if (t == m_colon || t == m_dash || t == m_under || t == "dev_" + m_under) return true;
        // Also check generic 6-octet hex patterns like AA-BB-CC-DD-EE-FF
        if (t.size() == 17) {
            bool hex_mac = true;
            for (int i = 0; i < 17; i++) {
                if ((i % 3) == 2) { if (t[i] != ':' && t[i] != '-' && t[i] != '_') { hex_mac = false; break; } }
                else if (!std::isxdigit((unsigned char)t[i])) { hex_mac = false; break; }
            }
            if (hex_mac) return true;
        }
        return false;
    }

    static std::string vendor_from_id(unsigned int vid) {
        switch (vid) {
        case 0x0002: return "Intel";
        case 0x0006: return "Microsoft";
        case 0x000A: return "Qualcomm";
        case 0x000F: return "Broadcom";
        case 0x001D: return "Qualcomm";
        case 0x0046: return "MediaTek";
        case 0x004C: return "Apple";
        case 0x0057: return "Harman/JBL";
        case 0x005D: return "Realtek";
        case 0x0075: return "Samsung";
        case 0x0087: return "Garmin";
        case 0x009E: return "Bose";
        case 0x00CC: return "Beats";
        case 0x00E0: return "Google";
        case 0x012D: return "Sony";
        case 0x0154: return "Pebble";
        case 0x0171: return "Amazon";
        case 0x02D2: return "Huawei";
        case 0x038F: return "Xiaomi";
        case 0x046D: return "Logitech";
        case 0x0499: return "Yamaha";
        case 0x054C: return "Sony";
        case 0x057E: return "Nintendo";
        case 0x0B05: return "ASUS";
        case 0x103C: return "HP";
        case 0x1532: return "Razer";
        case 0x17EF: return "Lenovo";
        case 0x28DE: return "Valve";
        case 0x301A: return "Anker";
        default: return "";
        }
    }

    static std::string icon_to_type(const std::string& ic) {
        std::string s = sysutil::lower_str(ic);
        if (s == "audio-headset") return "Headset";
        if (s == "audio-headphones") return "Headphones";
        if (s == "audio-card" || s == "audio-speakers") return "Speaker";
        if (s == "input-keyboard") return "Keyboard";
        if (s == "input-mouse") return "Mouse";
        if (s == "input-gaming") return "Controller";
        if (s == "input-tablet") return "Tablet";
        if (s == "phone") return "Phone";
        if (s == "computer") return "PC";
        if (s == "camera-photo" || s == "camera-video") return "Camera";
        return "";
    }

    void refresh_async() {
        std::string cmd =
            "echo '===SHOW==='; bluetoothctl show 2>/dev/null; "
            "echo '===PAIRED==='; (bluetoothctl devices Paired 2>/dev/null || bluetoothctl paired-devices 2>/dev/null); "
            "echo '===ALL==='; bluetoothctl devices 2>/dev/null; "
            "echo '===CONN==='; bluetoothctl devices Connected 2>/dev/null; "
            "echo '===INFO==='; "
            "for m in $(bluetoothctl devices 2>/dev/null | sed 's/\\x1b\\[[0-9;]*[A-Za-z]//g' | awk '/Device /{print $2}'); do "
            "  echo \"MAC $m\"; bluetoothctl info \"$m\" 2>/dev/null; "
            "done";
        wm().async.run(cmd, [this](const std::string& raw) {
            parse_state(strip_ansi(raw));
            if (open_ && cv) cv->invalidate_all();
        });
    }

    struct DevMeta {
        std::string name;
        std::string alias;
        std::string icon;
        std::string brand;
        bool connected = false;
        bool paired = false;
    };

    static std::vector<std::pair<std::string, std::string>> parse_dev_lines(const std::string& block) {
        std::vector<std::pair<std::string, std::string>> res;
        std::istringstream iss(block);
        std::string line;
        while (std::getline(iss, line)) {
            auto pos = line.find("Device ");
            if (pos == std::string::npos) continue;
            std::istringstream ls(line.substr(pos + 7));
            std::string mac, name;
            ls >> mac;
            std::getline(ls, name);
            name = sysutil::trim(name);
            if (mac.size() == 17 && mac[2] == ':') res.push_back({mac, name});
        }
        return res;
    }

    static std::string format_display(const std::string& mac, const std::string& raw_name, const DevMeta& m) {
        std::string primary;
        if (!is_mac_like(m.name, mac)) primary = m.name;
        else if (!is_mac_like(m.alias, mac)) primary = m.alias;
        else if (!is_mac_like(raw_name, mac)) primary = raw_name;

        std::string type_lbl = icon_to_type(m.icon);
        std::string extra;
        if (!m.brand.empty() &&
            sysutil::lower_str(primary).find(sysutil::lower_str(m.brand)) == std::string::npos) {
            extra = m.brand;
        }
        if (!type_lbl.empty() &&
            sysutil::lower_str(primary).find(sysutil::lower_str(type_lbl)) == std::string::npos) {
            if (!extra.empty()) extra += " ";
            extra += type_lbl;
        }

        if (!primary.empty()) {
            std::string out = primary;
            if (!is_mac_like(m.alias, mac) && m.alias != primary) {
                out += " (" + m.alias + ")";
            }
            if (!extra.empty()) out += " [" + extra + "]";
            return out;
        }
        if (!extra.empty()) return extra + " (" + mac + ")";
        return mac;
    }

    void parse_state(const std::string& out) {
        std::string show_b, paired_b, all_b, conn_b, info_b, sec;
        std::istringstream iss(out);
        std::string line;
        while (std::getline(iss, line)) {
            if (line.rfind("===", 0) == 0) { sec = line; continue; }
            if (sec == "===SHOW===") show_b += line + "\n";
            else if (sec == "===PAIRED===") paired_b += line + "\n";
            else if (sec == "===ALL===") all_b += line + "\n";
            else if (sec == "===CONN===") conn_b += line + "\n";
            else if (sec == "===INFO===") info_b += line + "\n";
        }
        powered = (show_b.find("Powered: yes") != std::string::npos);

        // Parse per-MAC info blocks
        std::map<std::string, DevMeta> meta;
        {
            std::istringstream is_info(info_b);
            std::string il, cur_mac;
            while (std::getline(is_info, il)) {
                std::string t = sysutil::trim(il);
                if (t.rfind("MAC ", 0) == 0) {
                    cur_mac = sysutil::trim(t.substr(4));
                    continue;
                }
                if (cur_mac.empty()) continue;
                auto& m = meta[cur_mac];
                if (t.rfind("Name:", 0) == 0) m.name = sysutil::trim(t.substr(5));
                else if (t.rfind("Alias:", 0) == 0) m.alias = sysutil::trim(t.substr(6));
                else if (t.rfind("Icon:", 0) == 0) m.icon = sysutil::trim(t.substr(5));
                else if (t.rfind("Connected: yes", 0) == 0) m.connected = true;
                else if (t.rfind("Paired: yes", 0) == 0) m.paired = true;
                else if (t.rfind("Modalias:", 0) == 0 && m.brand.empty()) {
                    auto vp = t.find(":v");
                    if (vp != std::string::npos && vp + 6 <= t.size()) {
                        unsigned int vid = (unsigned int)std::strtoul(t.substr(vp + 2, 4).c_str(), nullptr, 16);
                        m.brand = vendor_from_id(vid);
                    }
                } else if (t.rfind("ManufacturerData Key:", 0) == 0 && m.brand.empty()) {
                    auto xp = t.find("0x");
                    if (xp != std::string::npos) {
                        unsigned int vid = (unsigned int)std::strtoul(t.c_str() + xp, nullptr, 16);
                        m.brand = vendor_from_id(vid);
                    }
                }
            }
        }

        auto conn_list = parse_dev_lines(conn_b);
        for (auto& c : conn_list) meta[c.first].connected = true;

        paired_devs.clear();
        auto paired_list = parse_dev_lines(paired_b);
        std::map<std::string, bool> seen_paired;
        for (auto& p : paired_list) {
            seen_paired[p.first] = true;
            const auto& m = meta[p.first];
            paired_devs.push_back({p.first, format_display(p.first, p.second, m), true, m.connected});
        }

        auto all_list = parse_dev_lines(all_b);
        found_devs.clear();
        for (auto& d : all_list) {
            const auto& m = meta[d.first];
            if (seen_paired[d.first] || m.paired) {
                if (!seen_paired[d.first]) {
                    seen_paired[d.first] = true;
                    paired_devs.push_back({d.first, format_display(d.first, d.second, m), true, m.connected});
                }
                continue;
            }
            found_devs.push_back({d.first, format_display(d.first, d.second, m), false, m.connected});
        }
    }

    void toggle_power() {
        std::string cmd = std::string("bluetoothctl power ") + (powered ? "off" : "on") + " >/dev/null 2>&1";
        powered = !powered;
        if (cv) cv->invalidate_all();
        wm().async.run(cmd, [this](const std::string&) { if (open_) refresh_async(); });
    }

    void scan_new_devices() {
        if (!powered || scanning) return;
        scanning = true;
        scan_stream_buffer_.clear();
        if (cv) cv->invalidate_all();
        wm().async.run("bluetoothctl --timeout 8 scan on 2>&1", [this](const std::string&) {
            scanning = false;
            if (open_) refresh_async();
            if (cv) cv->invalidate_all();
        }, [this](const std::string& chunk) {
            if (!open_) return;
            scan_stream_buffer_ += strip_ansi(chunk);
            size_t nl = 0;
            while ((nl = scan_stream_buffer_.find('\n')) != std::string::npos) {
                std::string line = sysutil::trim(scan_stream_buffer_.substr(0, nl));
                scan_stream_buffer_.erase(0, nl + 1);
                auto entries = parse_dev_lines(line);
                for (const auto& entry : entries) {
                    auto paired = std::find_if(paired_devs.begin(), paired_devs.end(),
                        [&](const BtDev& d) { return d.mac == entry.first; });
                    if (paired != paired_devs.end()) continue;
                    auto found = std::find_if(found_devs.begin(), found_devs.end(),
                        [&](const BtDev& d) { return d.mac == entry.first; });
                    if (found == found_devs.end())
                        found_devs.push_back({entry.first, entry.second.empty() ? entry.first : entry.second, false, false});
                    else if (!entry.second.empty()) found->display_name = entry.second;
                    if (cv) cv->invalidate_all();
                }
            }
        });
    }

    void connect_toggle(const BtDev& d) {
        std::string cmd = std::string("bluetoothctl ") + (d.connected ? "disconnect " : "connect ") +
                          sysutil::shell_quote(d.mac) + " >/dev/null 2>&1";
        wm().async.run(cmd, [this](const std::string&) { if (open_) refresh_async(); });
    }

    void pair_and_connect(const BtDev& d) {
        std::string m = sysutil::shell_quote(d.mac);
        std::string cmd = "bluetoothctl trust " + m + " >/dev/null 2>&1; "
                          "bluetoothctl pair " + m + " >/dev/null 2>&1 && "
                          "bluetoothctl connect " + m + " >/dev/null 2>&1";
        wm().async.run(cmd, [this](const std::string&) { if (open_) refresh_async(); });
    }

    void draw_btn(cairo_t* cr, const ui::Rect& r, const char* txt, const ui::Color& bg, std::function<void()> cb) {
        buttons.push_back({r, std::move(cb)});
        fw::Cairo c(cr);
        c.fill_rounded_rect(r.x, r.y, r.w, r.h, 5, bg);
        const std::string shown = lang::translate(txt ? txt : "");
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10.5);
        cairo_text_extents_t te; cairo_text_extents(cr, shown.c_str(), &te);
        c.set_color(theme::text_active);
        c.show_text_raw(r.x + (r.w - te.width) / 2.0, r.y + (r.h + te.height) / 2.0 - 1, shown);
    }

    static void draw_clipped_label(cairo_t* cr, const std::string& text, int x, int y, int max_w) {
        cairo_save(cr);
        cairo_rectangle(cr, x, y - 16, std::max(0, max_w), 24);
        cairo_clip(cr);
        fw::Cairo(cr).text(x, y, text, 12.0, theme::text_active, false);
        cairo_restore(cr);
    }

    void draw(cairo_t* cr) {
        buttons.clear();
        fw::Cairo c(cr);
        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        c.fill_rect(0, 0, pw, HDR_H, theme::title_active);
        c.fill_rect(0, HDR_H - 1, pw, 1, theme::border_inactive);

        c.text(14, 19, "Bluetooth", 13.0, theme::text_active, true);
        const int connected_count = (int)std::count_if(paired_devs.begin(), paired_devs.end(),
            [](const BtDev& d) { return d.connected; });
        std::string adapter_state = !powered ? "Powered off" :
            (scanning ? "Powered · Discovering nearby devices" :
             "Powered · " + std::to_string(connected_count) + " connected");
        c.text(14, 35, adapter_state, 9.0,
               scanning ? theme::accent : (connected_count ? theme::accent : theme::text_inactive), false);

        draw_btn(cr, {pw - 64, 10, 52, 24}, powered ? "ON" : "OFF",
                 powered ? theme::accent : theme::btn_neutral,
                 [this]() { toggle_power(); });

        cairo_save(cr);
        cairo_rectangle(cr, 0, HDR_H, pw, ph - HDR_H);
        cairo_clip(cr);

        int y = HDR_H + 10 - scroll_y;

        draw_btn(cr, {12, y, pw - 24, 30},
                 scanning ? "Scanning for devices..." : "Find / Add New Device",
                 scanning ? theme::btn_neutral : theme::title_active,
                 [this]() { scan_new_devices(); });
        y += 40;

        c.text(14, y + 12, "Paired Devices", 11.0, theme::accent, true);
        y += 20;

        if (paired_devs.empty()) {
            c.text(16, y + 14, powered ? "No paired devices" : "Bluetooth is off",
                   11.5, theme::text_inactive, false);
            y += 24;
        } else {
            for (const auto& d : paired_devs) {
                if (y + 36 >= HDR_H && y <= ph) {
                    c.fill_rounded_rect(10, y, pw - 20, 36, 6,
                                        d.connected ? ui::Color::hex(0x1E2634) : theme::title_inactive);

                    draw_clipped_label(cr, d.display_name, 18, y + 21, pw - 128);
                    c.text(18, y + 32, d.connected ? "Connected" : "Paired · Disconnected",
                           8.0, d.connected ? theme::accent : theme::text_inactive, false);

                    BtDev copy = d;
                    draw_btn(cr, {pw - 102, y + 6, 84, 24},
                             d.connected ? "Disconnect" : "Connect",
                             d.connected ? theme::btn_close : theme::accent,
                             [this, copy]() { connect_toggle(copy); });
                }
                y += 40;
            }
        }

        if (!found_devs.empty()) {
            y += 8;
            c.text(14, y + 12, "Available Devices", 11.0, theme::accent, true);
            y += 20;

            for (const auto& d : found_devs) {
                if (y + 36 >= HDR_H && y <= ph) {
                    c.fill_rounded_rect(10, y, pw - 20, 36, 6, theme::title_inactive);

                    draw_clipped_label(cr, d.display_name, 18, y + 22, pw - 112);

                    BtDev copy = d;
                    draw_btn(cr, {pw - 86, y + 6, 68, 24}, "Pair", theme::accent,
                             [this, copy]() { pair_and_connect(copy); });
                }
                y += 40;
            }
        }

        total_h = (y + scroll_y) - HDR_H + 12;
        cairo_restore(cr);
    }
};