// popup_volume.hpp - Volume, mute and persistent audio-output selection.
#pragma once
#include <X11/Xlib.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <utility>

#include "settings_ui.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class VolumePopup : public PopupBase {
    enum class Backend { NoBackend, Wpctl, Pactl, Amixer };
    struct Sink { std::string name; std::string id; std::string key; bool profile = false; };
    Backend backend = Backend::NoBackend;
    Window w_ = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_ = false;
    int pw = 330, ph = 176;
    int anchor_cx_ = 0, anchor_y_ = 0;
    TaskbarSide anchor_side_ = TaskbarSide::Bottom;
    int vol = 50;
    bool muted = false, dragging = false, hover_mute = false, scanning_ = false;
    uint64_t refresh_seq_ = 0;
    int sink_scroll_ = 0;
    std::string default_sink_;
    std::vector<Sink> sinks_;
    ui::Rect r_slider{}, r_mute{}, r_sink_list{};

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
            if (pos != std::string::npos)
                vol = std::clamp((int)(std::atof(s.c_str() + pos + 7) * 100.0 + 0.5), 0, 100);
            muted = s.find("[MUTED]") != std::string::npos;
        } else if (backend == Backend::Pactl) {
            std::string s = sysutil::exec_sync("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null");
            auto pct = s.find('%');
            if (pct != std::string::npos) {
                size_t p = pct;
                while (p > 0 && std::isdigit((unsigned char)s[p - 1])) --p;
                vol = std::clamp(std::atoi(s.substr(p, pct - p).c_str()), 0, 100);
            }
            muted = sysutil::exec_sync("pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null").find("yes") != std::string::npos;
        } else if (backend == Backend::Amixer) {
            std::string s = sysutil::exec_sync("amixer get Master 2>/dev/null");
            auto lb = s.find('['), rb = s.find("%]", lb == std::string::npos ? 0 : lb);
            if (lb != std::string::npos && rb != std::string::npos)
                vol = std::clamp(std::atoi(s.substr(lb + 1, rb - lb - 1).c_str()), 0, 100);
            muted = s.find("[off]") != std::string::npos;
        }
        refresh_sinks();
    }

    void toggle(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (open_) { wm().close_popup(this); return; }
        anchor_cx_ = anchor_cx;
        anchor_y_ = anchor_y;
        anchor_side_ = side;
        ph = popup_height_for_sinks();
        auto& api = wm();
        int x = std::clamp(anchor_cx - pw / 2, 8, std::max(8, api.scr_w - pw - 8));
        int y = side == TaskbarSide::Bottom ? anchor_y - ph - 8 : anchor_y + 8;
        y = std::clamp(y, 8, std::max(8, api.scr_h - ph - 8));
        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.background_pixel = theme::frame_bg.pixel();
        a.border_pixel = theme::border_inactive.pixel();
        a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
        w_ = XCreateWindow(api.dpy, api.root, x, y, (unsigned)pw, (unsigned)ph, 1,
                           ui::ctx().depth, InputOutput, ui::ctx().vis,
                           CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWEventMask, &a);
        set_ewmh_window_type(api.dpy, w_, "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU");
        cv = std::make_unique<ui::Canvas>(w_, pw, ph);
        cv->background = [this](cairo_t* cr, const ui::Rect&, ui::Canvas&) { draw(cr); };
        XMapRaised(api.dpy, w_);
        open_ = true;
        dragging = false;
        api.open_popup(this, false);
        refresh_async();
    }

    void close() override {
        if (!open_) return;
        open_ = false; dragging = false; cv.reset();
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
                if (r_sink_list.contains(x, y) && !sinks_.empty()) {
                    int max_scroll = std::max(0, (int)sinks_.size() - 5);
                    sink_scroll_ = std::clamp(sink_scroll_ + (ev.xbutton.button == Button4 ? -1 : 1), 0, max_scroll);
                    if (cv) cv->invalidate_all();
                } else set_volume(vol + (ev.xbutton.button == Button4 ? 5 : -5));
                return true;
            }
            if (ev.xbutton.button == Button1) {
                if (r_mute.contains(x, y)) { toggle_mute(); return true; }
                if (r_slider.contains(x, y)) { dragging = true; update_from_x(x); return true; }
                if (r_sink_list.contains(x, y) && !sinks_.empty()) {
                    int row = (y - r_sink_list.y) / 27 + sink_scroll_;
                    if (row >= 0 && row < (int)sinks_.size()) select_sink(sinks_[(size_t)row].key);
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
        if (ev.type == ButtonRelease && ev.xbutton.window == w_) { dragging = false; return true; }
        return false;
    }

private:
    static std::string config_path() {
        const char* home = std::getenv("HOME");
        const char* xdg = std::getenv("XDG_CONFIG_HOME");
        std::string base = xdg && *xdg ? xdg : (home && *home ? std::string(home) + "/.config" : "/tmp");
        return base + "/xlight/audio-output";
    }
    static std::string shell_quote(const std::string& value) {
        std::string out = "'";
        for (char ch : value) { if (ch == '\'') out += "'\\''"; else out += ch; }
        return out + "'";
    }

    static std::string property_value(const std::string& output, const std::string& key) {
        std::istringstream lines(output);
        std::string line;
        const std::string marker = key + " = ";
        while (std::getline(lines, line)) {
            const auto pos = line.find(marker);
            if (pos == std::string::npos) continue;
            std::string value = line.substr(pos + marker.size());
            const auto first = value.find_first_not_of(" \\t");
            if (first == std::string::npos) return {};
            value.erase(0, first);
            const auto last = value.find_last_not_of(" \\t\\r");
            value.erase(last + 1);
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                value = value.substr(1, value.size() - 2);
            return value;
        }
        return {};
    }

    static std::string trim_line_value(std::string value) {
        const auto first = value.find_first_not_of(" \\t");
        if (first == std::string::npos) return {};
        value.erase(0, first);
        const auto last = value.find_last_not_of(" \\t\\r");
        value.erase(last + 1);
        return value;
    }

    static std::string fallback_output_label(const std::string& node_name,
                                             const std::string& nick) {
        if (!nick.empty() && nick != node_name) return nick;
        if (node_name.rfind("bluez_output.", 0) == 0)
            return "Bluetooth audio output";
        if (node_name.rfind("alsa_output.usb-", 0) == 0)
            return "USB audio output";
        if (node_name.rfind("alsa_output.", 0) == 0) {
            const auto dot = node_name.find_last_of('.');
            const std::string profile = dot == std::string::npos ? std::string() : node_name.substr(dot + 1);
            if (profile.find("hdmi") != std::string::npos)
                return "HDMI audio output";
            if (profile.find("analog") != std::string::npos)
                return "Built-in speakers";
            if (profile.find("surround") != std::string::npos)
                return "Built-in surround speakers";
            return "Built-in audio output";
        }
        return "Audio output";
    }

    static std::string spa_property(const std::string& block, const std::string& property,
                                    const std::string& value_type) {
        std::istringstream lines(block);
        std::string line;
        const std::string marker = "Param:Profile:" + property;
        bool awaiting_value = false;
        while (std::getline(lines, line)) {
            if (line.find(marker) != std::string::npos) {
                const auto same_line_value = line.find(value_type);
                if (same_line_value != std::string::npos) {
                    std::string value = trim_line_value(
                        line.substr(same_line_value + value_type.size()));
                    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                        value = value.substr(1, value.size() - 2);
                    return value;
                }
                awaiting_value = true;
                continue;
            }
            if (!awaiting_value) continue;
            if (line.find("Prop: key") != std::string::npos ||
                line.find("Object:") != std::string::npos) {
                awaiting_value = false;
                continue;
            }
            const auto value_pos = line.find(value_type);
            if (value_pos == std::string::npos) continue;
            std::string value = trim_line_value(line.substr(value_pos + value_type.size()));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
                value = value.substr(1, value.size() - 2);
            return value;
        }
        return {};
    }

    static bool profile_has_output(const std::string& name, const std::string& block) {
        if (block.find("Audio/Sink") != std::string::npos) return true;
        return name.find("output") != std::string::npos ||
               name.find("a2dp") != std::string::npos ||
               name.find("headset") != std::string::npos ||
               name.find("handsfree") != std::string::npos ||
               name == "pro-audio";
    }
    struct AudioSnapshot {
        bool has_wpctl = false;
        bool has_pw_cli = false;
        bool has_pactl = false;
        std::string wpctl_status;
        std::map<std::string, std::string> wpctl_inspect;
        std::map<std::string, std::string> pw_profile;
        std::map<std::string, std::string> pw_enum_profile;
        std::string pactl_cards;
        std::string pactl_sinks;
        std::string pactl_short_sinks;
        std::string pactl_default_sink;
    };

    int popup_height_for_sinks() const {
        if (sinks_.empty()) return 150;
        return 132 + std::min(5, (int)sinks_.size()) * 27;
    }

    void update_popup_geometry() {
        if (!open_ || !w_ || !cv) return;
        int nph = popup_height_for_sinks();
        if (nph != ph) {
            ph = nph;
            auto& api = wm();
            int x = std::clamp(anchor_cx_ - pw / 2, 8, std::max(8, api.scr_w - pw - 8));
            int y = anchor_side_ == TaskbarSide::Bottom ? anchor_y_ - ph - 8 : anchor_y_ + 8;
            y = std::clamp(y, 8, std::max(8, api.scr_h - ph - 8));
            XMoveResizeWindow(api.dpy, w_, x, y, (unsigned)pw, (unsigned)ph);
            cv->resize(pw, ph);
        }
        cv->invalidate_all();
    }

    void apply_volume_output(const std::string& vol_out, const std::string& mute_out) {
        if (backend == Backend::Wpctl) {
            auto pos = vol_out.find("Volume:");
            if (pos != std::string::npos)
                vol = std::clamp((int)(std::atof(vol_out.c_str() + pos + 7) * 100.0 + 0.5), 0, 100);
            muted = vol_out.find("[MUTED]") != std::string::npos;
        } else if (backend == Backend::Pactl) {
            auto pct = vol_out.find('%');
            if (pct != std::string::npos) {
                size_t p = pct;
                while (p > 0 && std::isdigit((unsigned char)vol_out[p - 1])) --p;
                vol = std::clamp(std::atoi(vol_out.substr(p, pct - p).c_str()), 0, 100);
            }
            muted = mute_out.find("yes") != std::string::npos;
        } else if (backend == Backend::Amixer) {
            auto lb = vol_out.find('['), rb = vol_out.find("%]", lb == std::string::npos ? 0 : lb);
            if (lb != std::string::npos && rb != std::string::npos)
                vol = std::clamp(std::atoi(vol_out.substr(lb + 1, rb - lb - 1).c_str()), 0, 100);
            muted = vol_out.find("[off]") != std::string::npos;
        }
    }

    void refresh_async() {
        const uint64_t seq = ++refresh_seq_;
        scanning_ = true;
        if (open_ && cv) cv->invalidate_all();

        const std::string cmd =
            "has_wpctl=0; has_pw_cli=0; has_pactl=0; has_amixer=0; "
            "command -v wpctl >/dev/null 2>&1 && has_wpctl=1; "
            "command -v pw-cli >/dev/null 2>&1 && has_pw_cli=1; "
            "command -v pactl >/dev/null 2>&1 && has_pactl=1; "
            "command -v amixer >/dev/null 2>&1 && has_amixer=1; "
            "printf '__XL_HDR__:TOOLS:%s:%s:%s:%s\\n' \"$has_wpctl\" \"$has_pw_cli\" \"$has_pactl\" \"$has_amixer\"; "
            "printf '__XL_HDR__:WPCTL_VOL\\n'; "
            "[ \"$has_wpctl\" -eq 1 ] && wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null; "
            "printf '__XL_HDR__:PACTL_VOL\\n'; "
            "[ \"$has_pactl\" -eq 1 ] && pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null; "
            "printf '__XL_HDR__:PACTL_MUTE\\n'; "
            "[ \"$has_pactl\" -eq 1 ] && pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null; "
            "printf '__XL_HDR__:AMIXER_VOL\\n'; "
            "[ \"$has_amixer\" -eq 1 ] && amixer get Master 2>/dev/null; "
            "printf '__XL_HDR__:WPCTL_STATUS\\n'; "
            "status=''; "
            "if [ \"$has_wpctl\" -eq 1 ]; then "
            "  status=$(wpctl status 2>/dev/null); "
            "  printf '%s\\n' \"$status\"; "
            "  ids=$(printf '%s\\n' \"$status\" | awk '"
            "    /Devices:/ { sect=1; next } "
            "    /Sinks:/ { sect=2; next } "
            "    /Sink endpoints:|Sources:|Streams:|Video/ { sect=0 } "
            "    sect>0 { line=$0; sub(/^[^0-9]*/, \"\", line); "
            "      if (match(line, /^[0-9]+\\./)) print substr(line, 1, RLENGTH-1) }'); "
            "  for id in $ids; do "
            "    printf '__XL_HDR__:INSPECT:%s\\n' \"$id\"; "
            "    wpctl inspect \"$id\" 2>/dev/null; "
            "  done; "
            "  if [ \"$has_pw_cli\" -eq 1 ]; then "
            "    dev_ids=$(printf '%s\\n' \"$status\" | awk '"
            "      /Devices:/ { in_dev=1; next } "
            "      /Sinks:/ { in_dev=0 } "
            "      in_dev { line=$0; sub(/^[^0-9]*/, \"\", line); "
            "        if (match(line, /^[0-9]+\\./)) print substr(line, 1, RLENGTH-1) }'); "
            "    for did in $dev_ids; do "
            "      printf '__XL_HDR__:PW_PROF:%s\\n' \"$did\"; "
            "      pw-cli enum-params \"$did\" Profile 2>/dev/null; "
            "      printf '__XL_HDR__:PW_ENUM:%s\\n' \"$did\"; "
            "      pw-cli enum-params \"$did\" EnumProfile 2>/dev/null; "
            "    done; "
            "  fi; "
            "fi; "
            "if [ \"$has_pactl\" -eq 1 ]; then "
            "  printf '__XL_HDR__:PACTL_CARDS\\n'; pactl list cards 2>/dev/null; "
            "  printf '__XL_HDR__:PACTL_SINKS\\n'; pactl list sinks 2>/dev/null; "
            "  printf '__XL_HDR__:PACTL_SHORT\\n'; pactl list short sinks 2>/dev/null; "
            "  printf '__XL_HDR__:PACTL_DEF\\n'; pactl get-default-sink 2>/dev/null; "
            "fi; "
            "printf '__XL_HDR__:END\\n'";

        wm().async.run(cmd, [this, seq](const std::string& raw) {
            if (seq != refresh_seq_) return;
            scanning_ = false;
            AudioSnapshot snap;
            std::string wpctl_vol, pactl_vol, pactl_mute, amixer_vol;
            bool has_amixer = false;

            std::istringstream lines(raw);
            std::string line, cur_hdr, cur_arg, cur_body;
            auto flush_section = [&]() {
                if (cur_hdr.empty()) return;
                if (cur_hdr == "WPCTL_VOL") wpctl_vol = cur_body;
                else if (cur_hdr == "PACTL_VOL") pactl_vol = cur_body;
                else if (cur_hdr == "PACTL_MUTE") pactl_mute = cur_body;
                else if (cur_hdr == "AMIXER_VOL") amixer_vol = cur_body;
                else if (cur_hdr == "WPCTL_STATUS") snap.wpctl_status = cur_body;
                else if (cur_hdr == "INSPECT") snap.wpctl_inspect[cur_arg] = cur_body;
                else if (cur_hdr == "PW_PROF") snap.pw_profile[cur_arg] = cur_body;
                else if (cur_hdr == "PW_ENUM") snap.pw_enum_profile[cur_arg] = cur_body;
                else if (cur_hdr == "PACTL_CARDS") snap.pactl_cards = cur_body;
                else if (cur_hdr == "PACTL_SINKS") snap.pactl_sinks = cur_body;
                else if (cur_hdr == "PACTL_SHORT") snap.pactl_short_sinks = cur_body;
                else if (cur_hdr == "PACTL_DEF") snap.pactl_default_sink = cur_body;
                cur_body.clear();
            };

            const std::string prefix = "__XL_HDR__:";
            while (std::getline(lines, line)) {
                if (line.rfind(prefix, 0) == 0) {
                    flush_section();
                    const std::string rest = line.substr(prefix.size());
                    const auto colon = rest.find(':');
                    cur_hdr = colon == std::string::npos ? rest : rest.substr(0, colon);
                    cur_arg = colon == std::string::npos ? std::string() : rest.substr(colon + 1);
                    if (cur_hdr == "TOOLS") {
                        // Format: has_wpctl:has_pw_cli:has_pactl:has_amixer
                        snap.has_wpctl = cur_arg.size() >= 1 && cur_arg[0] == '1';
                        snap.has_pw_cli = cur_arg.size() >= 3 && cur_arg[2] == '1';
                        snap.has_pactl = cur_arg.size() >= 5 && cur_arg[4] == '1';
                        has_amixer = cur_arg.size() >= 7 && cur_arg[6] == '1';
                        cur_hdr.clear();
                    }
                    continue;
                }
                cur_body += line;
                cur_body += '\n';
            }
            flush_section();

            if (backend == Backend::NoBackend) {
                if (snap.has_wpctl && !wpctl_vol.empty()) backend = Backend::Wpctl;
                else if (snap.has_pactl) backend = Backend::Pactl;
                else if (has_amixer) backend = Backend::Amixer;
            }
            if (backend == Backend::Wpctl) apply_volume_output(wpctl_vol, {});
            else if (backend == Backend::Pactl) apply_volume_output(pactl_vol, pactl_mute);
            else if (backend == Backend::Amixer) apply_volume_output(amixer_vol, {});

            parse_sinks(snap);
            update_popup_geometry();
            if (on_state_changed) on_state_changed();
        });
    }

    void refresh_sinks() {
        AudioSnapshot snap;
        snap.has_wpctl = system("command -v wpctl >/dev/null 2>&1") == 0;
        snap.has_pw_cli = system("command -v pw-cli >/dev/null 2>&1") == 0;
        snap.has_pactl = system("command -v pactl >/dev/null 2>&1") == 0;
        if (snap.has_wpctl)
            snap.wpctl_status = sysutil::exec_sync("wpctl status 2>/dev/null");
        parse_sinks(snap);
    }

    void parse_sinks(const AudioSnapshot& snap) {
        sinks_.clear();
        default_sink_.clear();

        auto get_inspect = [&](const std::string& id) -> std::string {
            auto it = snap.wpctl_inspect.find(id);
            if (it != snap.wpctl_inspect.end()) return it->second;
            return sysutil::exec_sync(("wpctl inspect " + id + " 2>/dev/null").c_str());
        };
        auto get_pw_profile = [&](const std::string& id) -> std::string {
            auto it = snap.pw_profile.find(id);
            if (it != snap.pw_profile.end()) return it->second;
            return sysutil::exec_sync(("pw-cli enum-params " + id + " Profile 2>/dev/null").c_str());
        };
        auto get_pw_enum = [&](const std::string& id) -> std::string {
            auto it = snap.pw_enum_profile.find(id);
            if (it != snap.pw_enum_profile.end()) return it->second;
            return sysutil::exec_sync(("pw-cli enum-params " + id + " EnumProfile 2>/dev/null").c_str());
        };

        // PipeWire's normal status view displays node descriptions intended
        // for people. Do not use --name here: it deliberately prints internal
        // identifiers such as alsa_output.pci-0000_00_1b.0. These names are
        // retained separately as stable selection keys.
        if (snap.has_wpctl) {
            const std::string& status = snap.wpctl_status;
            std::istringstream input(status);
            std::string line;
            bool in_sinks = false;
            while (std::getline(input, line)) {
                const bool is_default = line.find('*') != std::string::npos;
                const auto first = line.find_first_not_of(" \\t│├└─*");
                if (first == std::string::npos) continue;
                const std::string trimmed = line.substr(first);
                if (trimmed.rfind("Sinks:", 0) == 0) { in_sinks = true; continue; }
                if (!in_sinks) continue;
                if (trimmed.find(':') != std::string::npos &&
                    trimmed.find('.') == std::string::npos) break;

                size_t p = 0;
                while (p < trimmed.size() && std::isdigit((unsigned char)trimmed[p])) ++p;
                if (p == 0 || p >= trimmed.size() || trimmed[p] != '.') continue;
                const std::string id = trimmed.substr(0, p);
                size_t name_start = p + 1;
                while (name_start < trimmed.size() && trimmed[name_start] == ' ') ++name_start;
                std::string display = trimmed.substr(name_start);
                const auto meta = display.find(" [vol:");
                if (meta != std::string::npos) display.resize(meta);
                display = trim_line_value(display);
                if (display.empty()) continue;

                const std::string inspect = get_inspect(id);
                std::string node_name = property_value(inspect, "node.name");
                const std::string nick = property_value(inspect, "node.nick");
                if (display == node_name || display.empty()) {
                    const std::string description = property_value(inspect, "node.description");
                    const std::string device_description = property_value(inspect, "device.description");
                    const std::string profile = property_value(inspect, "device.profile.description");
                    if (!description.empty() && description != node_name) display = description;
                    else if (!device_description.empty() && !profile.empty())
                        display = device_description + " — " + profile;
                    else if (!device_description.empty() && device_description != node_name)
                        display = device_description;
                    else display = fallback_output_label(node_name, nick);
                }
                if (node_name.empty()) node_name = display;

                Sink sink{display, id, "wpctl:" + node_name};
                if (is_default) default_sink_ = sink.key;
                sinks_.push_back(std::move(sink));
            }
        }

        // Enumerate native PipeWire device profiles. This works on older
        // WirePlumber versions where wpctl has set-profile but no get-profile,
        // and does not require the PulseAudio compatibility bridge.
        std::vector<Sink> profile_sinks;
        if (snap.has_pw_cli && snap.has_wpctl) {
            const std::string& status = snap.wpctl_status;
            std::istringstream device_lines(status);
            std::string line;
            bool in_devices = false;
            while (std::getline(device_lines, line)) {
                const auto first = line.find_first_not_of(" \\t│├└─*");
                if (first == std::string::npos) continue;
                const std::string trimmed = line.substr(first);
                if (trimmed.rfind("Devices:", 0) == 0) { in_devices = true; continue; }
                if (trimmed.rfind("Sinks:", 0) == 0) { in_devices = false; continue; }
                if (!in_devices) continue;

                size_t digit_end = 0;
                while (digit_end < trimmed.size() &&
                       std::isdigit((unsigned char)trimmed[digit_end])) ++digit_end;
                if (digit_end == 0 || digit_end >= trimmed.size() || trimmed[digit_end] != '.')
                    continue;
                const std::string device_id = trimmed.substr(0, digit_end);
                const std::string inspect = get_inspect(device_id);
                const std::string media_class = property_value(inspect, "media.class");
                const std::string device_api = property_value(inspect, "device.api");
                const std::string device_name = property_value(inspect, "device.name");
                const std::string device_description = property_value(inspect, "device.description");
                std::string active_profile = property_value(inspect, "device.profile.name");
                const bool audio_device = media_class == "Audio/Device" ||
                    device_name.rfind("alsa_card.", 0) == 0 ||
                    device_name.rfind("bluez_card.", 0) == 0 ||
                    device_api == "alsa" || device_api == "bluez5";
                if (!audio_device) continue;

                const std::string stable_device_name = device_name.empty()
                    ? property_value(inspect, "node.name") : device_name;
                if (stable_device_name.empty()) continue;

                const std::string current_output = get_pw_profile(device_id);
                if (active_profile.empty())
                    active_profile = spa_property(current_output, "name", "String ");
                const std::string enum_output = get_pw_enum(device_id);
                std::istringstream profile_lines(enum_output);
                std::string profile_line, profile_block;
                auto add_profile_block = [&]() {
                    if (profile_block.empty()) return;
                    const std::string index = spa_property(profile_block, "index", "Int ");
                    const std::string name = spa_property(profile_block, "name", "String ");
                    const std::string description = spa_property(profile_block, "description", "String ");
                    if (index.empty() || name.empty() || name == "off" ||
                        name == active_profile || !profile_has_output(name, profile_block) ||
                        profile_block.find("ParamAvailability:no") != std::string::npos ||
                        profile_block.find("ParamAvailability:No") != std::string::npos)
                        return;

                    std::string label = device_description.empty() ? "Audio device" : device_description;
                    if (stable_device_name.rfind("bluez_card.", 0) == 0)
                        label = "Bluetooth — " + label;
                    if (!description.empty()) label += " — " + description;
                    else label += " — " + name;
                    profile_sinks.push_back({label, device_id,
                        "pwprofile|" + stable_device_name + "|" + index, true});
                };
                while (std::getline(profile_lines, profile_line)) {
                    if (trim_line_value(profile_line).rfind("Object:", 0) == 0) {
                        add_profile_block();
                        profile_block.clear();
                    }
                    profile_block += profile_line;
                    profile_block += '\n';
                }
                add_profile_block();
            }
        }

        // PulseAudio-compatible profile discovery remains as the fallback
        // for native PulseAudio and for PipeWire installations without pw-cli.
        if (profile_sinks.empty() && snap.has_pactl) {
            const std::string cards = snap.pactl_cards.empty()
                ? sysutil::exec_sync("pactl list cards 2>/dev/null")
                : snap.pactl_cards;
            std::istringstream card_lines(cards);
            std::string line, card_name, card_description, active_profile;
            std::vector<std::string> card_profiles;
            bool in_profiles = false;
            auto flush_card_profiles = [&]() {
                if (card_name.empty()) return;
                std::string device_label = card_description.empty() ? "Audio device" : card_description;
                if (card_name.rfind("bluez_card", 0) == 0)
                    device_label = "Bluetooth — " + device_label;
                for (const auto& profile_line : card_profiles) {
                    const auto sep = profile_line.find(": ");
                    if (sep == std::string::npos) continue;
                    const std::string profile_name = trim_line_value(profile_line.substr(0, sep));
                    const std::string details = profile_line.substr(sep + 2);
                    if (profile_name.empty() || profile_name == active_profile) continue;
                    if (details.find("sinks: 0") != std::string::npos) continue;
                    if (details.find("available: no") != std::string::npos) continue;
                    std::string profile_description = details;
                    const auto metadata = profile_description.find(" (sinks:");
                    if (metadata != std::string::npos) profile_description.resize(metadata);
                    profile_description = trim_line_value(profile_description);
                    if (profile_description.empty()) profile_description = profile_name;
                    const std::string label = device_label + " — " + profile_description;
                    profile_sinks.push_back({label, {}, "profile|" + card_name + "|" + profile_name, true});
                }
                card_profiles.clear();
            };
            while (std::getline(card_lines, line)) {
                const std::string trimmed = trim_line_value(line);
                if (trimmed.rfind("Card #", 0) == 0) {
                    flush_card_profiles();
                    card_name.clear();
                    card_description.clear();
                    active_profile.clear();
                    in_profiles = false;
                } else if (trimmed.rfind("Name:", 0) == 0) {
                    card_name = trim_line_value(trimmed.substr(5));
                } else if (trimmed.rfind("device.description =", 0) == 0) {
                    card_description = property_value(trimmed, "device.description");
                } else if (trimmed == "Profiles:") {
                    in_profiles = true;
                } else if (in_profiles && trimmed.rfind("Active Profile:", 0) == 0) {
                    active_profile = trim_line_value(trimmed.substr(15));
                    in_profiles = false;
                } else if (in_profiles && !trimmed.empty()) {
                    card_profiles.push_back(trimmed);
                }
            }
            flush_card_profiles();
        }

        // Native PulseAudio and PipeWire-Pulse: use each sink's Description
        // for the visible label, and Name only as its routing identifier.
        if (sinks_.empty() && snap.has_pactl) {
            const std::string listing = snap.pactl_sinks.empty()
                ? sysutil::exec_sync("pactl list sinks 2>/dev/null")
                : snap.pactl_sinks;
            std::istringstream input(listing);
            std::string line, sink_name, description;
            auto add_sink = [&]() {
                if (sink_name.empty()) return;
                const std::string label = description.empty() ? sink_name : description;
                sinks_.push_back({label, {}, sink_name});
                sink_name.clear();
                description.clear();
            };
            while (std::getline(input, line)) {
                const std::string trimmed = trim_line_value(line);
                if (trimmed.rfind("Sink #", 0) == 0) {
                    add_sink();
                } else if (trimmed.rfind("Name:", 0) == 0) {
                    sink_name = trim_line_value(trimmed.substr(5));
                } else if (trimmed.rfind("Description:", 0) == 0) {
                    description = trim_line_value(trimmed.substr(12));
                }
            }
            add_sink();

            // Older servers or minimal pactl implementations may not provide
            // the full description block. Keep routing available as a fallback.
            if (sinks_.empty()) {
                std::istringstream short_input(snap.pactl_short_sinks.empty()
                    ? sysutil::exec_sync("pactl list short sinks 2>/dev/null")
                    : snap.pactl_short_sinks);
                while (std::getline(short_input, line)) {
                    std::istringstream fields(line);
                    std::string index, name;
                    if (fields >> index >> name) sinks_.push_back({name, index, name});
                }
            }
            const std::string pulse_default = trim_line_value(snap.pactl_default_sink.empty()
                ? sysutil::exec_sync("pactl get-default-sink 2>/dev/null")
                : snap.pactl_default_sink);
            if (!pulse_default.empty()) default_sink_ = pulse_default;
        }

        for (auto& profile_sink : profile_sinks)
            sinks_.push_back(std::move(profile_sink));

        if (!sinks_.empty()) {
            if (default_sink_.empty()) {
                std::ifstream saved(config_path());
                std::getline(saved, default_sink_);
            }
            sink_scroll_ = std::clamp(sink_scroll_, 0, std::max(0, (int)sinks_.size() - 5));
            return;
        }

        // ALSA/JACK-only sessions do not expose a portable, session-wide
        // output-selection API. Do not show hardware cards as if they could
        // be selected; report no selectable route rather than misroute audio.
        std::ifstream saved(config_path());
        std::getline(saved, default_sink_);
        sink_scroll_ = 0;
    }
    void select_sink(const std::string& key) {
        if (key.empty() || key == default_sink_) return;
        std::string command;
        const std::string persisted = key;
        if (key.rfind("pwprofile|", 0) == 0) {
            auto it = std::find_if(sinks_.begin(), sinks_.end(),
                [&](const Sink& sink) { return sink.key == key; });
            if (it == sinks_.end() || it->id.empty()) return;
            const auto split = key.find_last_of('|');
            if (split == std::string::npos) return;
            const std::string index = key.substr(split + 1);
            if (index.empty() || !std::all_of(index.begin(), index.end(),
                [](unsigned char ch) { return std::isdigit(ch); })) return;
            const std::string quoted_device_id = shell_quote(it->id);
            command = "( pw-cli set-param " + it->id +
                " Profile '{ index: " + index + ", save: true }' >/dev/null 2>&1 || exit 10; "
                "attempt=0; while [ \"$attempt\" -lt 24 ]; do "
                "for sink_id in $(wpctl status 2>/dev/null | awk '"
                "/Sinks:/ { in_sinks=1; next } "
                "/Sink endpoints:/ { in_sinks=0 } "
                "in_sinks { line=$0; sub(/^[^0-9]*/, \"\", line); "
                "if (match(line, /^[0-9]+\\./)) print substr(line, 1, RLENGTH-1) }'); do "
                "sink_device_id=$(wpctl inspect \"$sink_id\" 2>/dev/null | "
                "sed -n 's/^[[:space:]\\*]*device.id = \"\\(.*\\)\"[[:space:]]*$/\\1/p' | sed -n '1p'); "
                "if [ \"$sink_device_id\" = " + quoted_device_id + " ]; then "
                "wpctl set-default \"$sink_id\" >/dev/null 2>&1 && exit 0; fi; "
                "done; attempt=$((attempt + 1)); sleep 0.25; done; exit 11 )";
        } else if (key.rfind("profile|", 0) == 0) {
            const std::string target = key.substr(8);
            const auto split = target.find('|');
            if (split == std::string::npos) return;
            const std::string card = target.substr(0, split);
            const std::string profile = target.substr(split + 1);
            if (card.empty() || profile.empty()) return;
            command = "pactl set-card-profile " + shell_quote(card) + " " +
                shell_quote(profile) + " >/dev/null 2>&1";
        } else if (key.rfind("wpctl:", 0) == 0) {
            auto it = std::find_if(sinks_.begin(), sinks_.end(),
                [&](const Sink& sink) { return sink.key == key; });
            if (it == sinks_.end() || it->id.empty()) return;
            command = "wpctl set-default " + it->id + " >/dev/null 2>&1";
        } else {
            const std::string quoted_name = shell_quote(key);
            command = "pactl set-default-sink " + quoted_name +
                " >/dev/null 2>&1 && pactl list short sink-inputs 2>/dev/null | "
                "awk '{print $1}' | while IFS= read -r input; do pactl move-sink-input \"$input\" " +
                quoted_name + " >/dev/null 2>&1; done";
        }
        if (key.rfind("pwprofile|", 0) == 0) {
            const std::string marker = "__XLIVE_AUDIO_RC=";
            const std::string checked_command = command +
                " 2>&1; rc=$?; printf '\\n__XLIVE_AUDIO_RC=%d__\\n' \"$rc\"";
            wm().async.run(checked_command, [this, persisted, marker](const std::string& output) {
                const size_t pos = output.rfind(marker);
                if (pos == std::string::npos ||
                    std::atoi(output.c_str() + pos + marker.size()) != 0) {
                    refresh_async();
                    return;
                }
                persist_selection(persisted);
                refresh_async();
            });
            return;
        }
        if (wm().spawn) wm().spawn(command.c_str());
        persist_selection(persisted);
    }

    void persist_selection(const std::string& key) {
        const std::string path = config_path();
        const size_t slash = path.find_last_of('/');
        const std::string dir = slash == std::string::npos ? "." : path.substr(0, slash);
        const std::string make_dir = "mkdir -p " + shell_quote(dir) + " >/dev/null 2>&1";
        if (std::system(make_dir.c_str()) != 0) return;
        std::ofstream saved(path, std::ios::trunc);
        if (!saved) return;
        saved << key << '\n';
        saved.close();
        if (!saved) return;
        chmod(path.c_str(), 0600);
        default_sink_ = key;
        if (cv) cv->invalidate_all();
        if (on_state_changed) on_state_changed();
    }
    void detect_backend() {
        if (backend != Backend::NoBackend) return;
        if (system("command -v wpctl >/dev/null 2>&1") == 0 &&
            !sysutil::exec_sync("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null").empty()) backend = Backend::Wpctl;
        else if (system("command -v pactl >/dev/null 2>&1") == 0) backend = Backend::Pactl;
        else if (system("command -v amixer >/dev/null 2>&1") == 0) backend = Backend::Amixer;
    }
    void set_volume(int nv) {
        vol = std::clamp(nv, 0, 100);
        char cmd[128];
        if (backend == Backend::Wpctl) snprintf(cmd, sizeof cmd, "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%% >/dev/null 2>&1 &", vol);
        else if (backend == Backend::Pactl) snprintf(cmd, sizeof cmd, "pactl set-sink-volume @DEFAULT_SINK@ %d%% >/dev/null 2>&1 &", vol);
        else if (backend == Backend::Amixer) snprintf(cmd, sizeof cmd, "amixer set Master %d%% >/dev/null 2>&1 &", vol);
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
        ui::set_source(cr, theme::frame_bg); cairo_paint(cr);
        c.text(14, 24, "Volume", 12.5, theme::text_active, true);
        char pct[16]; snprintf(pct, sizeof pct, "%d%%", vol);
        cairo_text_extents_t te; cairo_text_extents(cr, pct, &te);
        c.set_color(muted ? theme::btn_close : theme::accent);
        c.show_text(pw - 14 - te.width, 24, pct);
        r_mute = {14, 42, 34, 32}; r_slider = {58, 44, pw - 74, 28};
        c.fill_rounded_rect(r_mute.x, r_mute.y, r_mute.w, r_mute.h, 6,
                            muted ? theme::btn_close : (hover_mute ? theme::btn_neutral : theme::title_active));
        double sx = r_mute.x + 9, sy = r_mute.y + 16;
        c.set_color(theme::text_active);
        cairo_new_path(cr);
        cairo_move_to(cr, sx, sy - 3); cairo_line_to(cr, sx + 4, sy - 3);
        cairo_line_to(cr, sx + 9, sy - 7); cairo_line_to(cr, sx + 9, sy + 7);
        cairo_line_to(cr, sx + 4, sy + 3); cairo_line_to(cr, sx, sy + 3);
        cairo_close_path(cr); cairo_fill(cr);
        if (muted) {
            c.line(sx + 12, sy - 4, sx + 17, sy + 4, 1.5, theme::text_active);
            c.line(sx + 17, sy - 4, sx + 12, sy + 4, 1.5, theme::text_active);
        } else c.stroke_arc(sx + 10, sy, 4, -0.7, 0.7, 1.4, theme::text_active);
        int ty = r_slider.y + r_slider.h / 2;
        c.fill_rounded_rect(r_slider.x, ty - 3, r_slider.w, 6, 3, ui::Color::hex(0x282B34));
        double fw_px = r_slider.w * (vol / 100.0);
        if (fw_px > 1) c.fill_rounded_rect(r_slider.x, ty - 3, fw_px, 6, 3, muted ? theme::text_inactive : theme::accent);
        c.fill_circle(r_slider.x + fw_px, ty, 7, theme::text_active);

        const auto& tokens = theme::active_tokens();
        c.text(14, 102, "Output device", 11.5, theme::text_active, true);
        r_sink_list = {10, 110, pw - 20, std::max(0, ph - 116)};
        if (sinks_.empty()) {
            c.text(16, 130,
                   scanning_ ? "Detecting audio outputs..." : "No selectable audio outputs detected",
                   9.5, tokens.text_muted);
        } else {
            int shown = std::min(5, (int)sinks_.size());
            for (int i = 0; i < shown; ++i) {
                const auto& sink = sinks_[(size_t)(i + sink_scroll_)];
                int y = r_sink_list.y + i * 27;
                bool active = sink.key == default_sink_;
                if (active) c.fill_rounded_rect(12, y + 1, pw - 24, 25, 5, theme::title_active);
                cairo_save(cr); cairo_rectangle(cr, 18, y, pw - 48, 26); cairo_clip(cr);
                c.text(19, y + 18, sink.name, 9.5, active ? theme::text_active : tokens.text_secondary, active);
                cairo_restore(cr);
                if (active) c.fill_circle(pw - 22, y + 13, 3, theme::accent);
            }
        }
    }
};
