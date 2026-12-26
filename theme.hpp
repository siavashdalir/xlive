// theme.hpp - Runtime semantic appearance engine for Xlight.
// Include through ui.hpp (or include directly); no toolkit/service dependency.
#pragma once
#include "ui.hpp"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace theme {
using ui::Color;

enum class ColorMode { Dark, Light, Automatic, HighContrast };
enum class Palette { Neutral, Cool, Warm };

inline const char* mode_name(ColorMode m) {
    switch (m) {
    case ColorMode::Light: return "light";
    case ColorMode::Automatic: return "automatic";
    case ColorMode::HighContrast: return "high_contrast";
    default: return "dark";
    }
}
inline const char* palette_name(Palette p) {
    switch (p) {
    case Palette::Cool: return "cool";
    case Palette::Warm: return "warm";
    default: return "neutral";
    }
}

struct Tokens {
    // Surfaces
    Color window_bg, surface_base, surface_elevated, surface_sunken, surface_card;
    Color surface_taskbar, surface_popup, surface_modal, surface_menu, surface_tooltip;
    Color input_bg, overlay_backdrop;
    // Text and icons
    Color text_primary, text_secondary, text_muted, text_disabled, text_inverse, text_link, on_accent;
    // Brand and interaction
    Color accent, accent_hover, accent_pressed, accent_subtle;
    Color surface_hover, surface_pressed, surface_selected, focus_ring;
    // Borders and dividers
    Color border_subtle, border, border_strong, border_focus, divider;
    // Semantic states and their soft fills
    Color success, success_bg, warning, warning_bg, error, error_bg, info, info_bg;
    // Geometry / density
    double radius_small = 4.0, radius_medium = 7.0, radius_large = 12.0;
    double spacing = 8.0, density = 1.0, text_scale = 1.0;
    bool reduced_motion = false, translucency = false;
};

struct Preferences {
    ColorMode mode = ColorMode::Dark;
    Palette palette = Palette::Neutral;
    bool custom_accent_enabled = false;
    Color custom_accent = Color::hex(0x5B8DEF);
    bool reduced_motion = false;
    bool translucency = false;
    double text_scale = 1.0;
    // Reserved for the Stage 3/5 time-of-day scheduler; Automatic is a valid mode now.
    bool automatic_dark = true;
    int automatic_day_start = 7;
    int automatic_night_start = 19;
    std::string wallpaper_path;
    std::string wallpaper_fit = "fill";
    std::map<std::string, Color> token_overrides;
};

inline Color mix(const Color& a, const Color& b, double t) {
    return ui::mix(a, b, std::clamp(t, 0.0, 1.0));
}
inline double luminance(const Color& c) {
    auto channel = [](double v) {
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b);
}
inline Color contrast_text(const Color& bg) {
    // Choose whichever of black or white gives the higher WCAG contrast ratio.
    // This keeps normal-sized text readable even for mid-tone custom accents.
    const double l = luminance(bg);
    const double black_ratio = (l + 0.05) / 0.05;
    const double white_ratio = 1.05 / (l + 0.05);
    return black_ratio >= white_ratio ? Color::hex(0x101216) : Color::hex(0xFFFFFF);
}
inline bool valid_color(const Color& c) {
    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) &&
           std::isfinite(c.a) && c.r >= 0 && c.r <= 1 && c.g >= 0 && c.g <= 1 &&
           c.b >= 0 && c.b <= 1 && c.a >= 0 && c.a <= 1;
}
inline bool parse_hex_color(const std::string& s, Color& out) {
    if (s.size() != 7 || s[0] != '#') return false;
    char* end = nullptr;
    unsigned long n = std::strtoul(s.c_str() + 1, &end, 16);
    if (!end || *end || n > 0xFFFFFFUL) return false;
    out = Color::hex((uint32_t)n);
    return true;
}
inline std::string color_hex(const Color& c) {
    char b[8];
    std::snprintf(b, sizeof(b), "#%02X%02X%02X",
                  (unsigned)std::clamp(c.r * 255.0 + .5, 0.0, 255.0),
                  (unsigned)std::clamp(c.g * 255.0 + .5, 0.0, 255.0),
                  (unsigned)std::clamp(c.b * 255.0 + .5, 0.0, 255.0));
    return b;
}

inline Tokens make_tokens(ColorMode mode, Palette palette, const Color& accent_in) {
    Tokens t;
    const bool light = mode == ColorMode::Light;
    const bool hc = mode == ColorMode::HighContrast;
    Color accent = accent_in;
    if (mode == ColorMode::Dark || mode == ColorMode::Automatic) {
        const uint32_t tint = palette == Palette::Cool ? 0x29313F :
                              palette == Palette::Warm ? 0x352D2A : 0x23252C;
        t.window_bg = Color::hex(0x13141A);
        t.surface_base = Color::hex(0x191B22);
        t.surface_elevated = Color::hex(tint);
        t.surface_sunken = Color::hex(0x101116);
        t.surface_card = Color::hex(0x20232B);
        t.surface_taskbar = Color::hex(0x17191F);
        t.surface_popup = Color::hex(0x1B1D24);
        t.surface_modal = Color::hex(0x22252D);
        t.surface_menu = Color::hex(0x20232B);
        t.surface_tooltip = Color::hex(0x30343E);
        t.input_bg = Color::hex(0x101116);
        t.overlay_backdrop = Color{0.0, 0.0, 0.0, 0.58};
        t.text_primary = Color::hex(0xEDEFF4);
        t.text_secondary = Color::hex(0xC0C4CE);
        t.text_muted = Color::hex(0x858B98);
        t.text_disabled = Color::hex(0x555B67);
        t.text_inverse = Color::hex(0x101216);
        t.text_link = accent;
        t.surface_hover = Color::hex(0x2A2E38);
        t.surface_pressed = Color::hex(0x343946);
        t.surface_selected = Color::hex(0x28344A);
        t.border_subtle = Color::hex(0x242731);
        t.border = Color::hex(0x343844);
        t.border_strong = Color::hex(0x596171);
        t.divider = Color::hex(0x2B2E38);
        t.success = Color::hex(0x51C58B); t.success_bg = Color::hex(0x18382B);
        t.warning = Color::hex(0xE8B65C); t.warning_bg = Color::hex(0x3B2F1D);
        t.error = Color::hex(0xF07178); t.error_bg = Color::hex(0x3C2025);
        t.info = Color::hex(0x78A9F8); t.info_bg = Color::hex(0x1C2E49);
    } else if (light) {
        const uint32_t tint = palette == Palette::Cool ? 0xE8EFF7 :
                              palette == Palette::Warm ? 0xF4EEE7 : 0xF0F2F6;
        t.window_bg = Color::hex(0xF7F8FA);
        t.surface_base = Color::hex(0xFFFFFF);
        t.surface_elevated = Color::hex(tint);
        t.surface_sunken = Color::hex(0xE9ECF1);
        t.surface_card = Color::hex(0xFFFFFF);
        t.surface_taskbar = Color::hex(0xF0F2F6);
        t.surface_popup = Color::hex(0xFFFFFF);
        t.surface_modal = Color::hex(0xFFFFFF);
        t.surface_menu = Color::hex(0xFFFFFF);
        t.surface_tooltip = Color::hex(0x242936);
        t.input_bg = Color::hex(0xFFFFFF);
        t.overlay_backdrop = Color{0.08, 0.10, 0.15, 0.34};
        t.text_primary = Color::hex(0x202431);
        t.text_secondary = Color::hex(0x454C5B);
        t.text_muted = Color::hex(0x6C7482);
        t.text_disabled = Color::hex(0xA0A6B0);
        t.text_inverse = Color::hex(0xFFFFFF);
        t.text_link = accent;
        t.surface_hover = Color::hex(0xE8ECF3);
        t.surface_pressed = Color::hex(0xDDE3ED);
        t.surface_selected = Color::hex(0xE1EAF8);
        t.border_subtle = Color::hex(0xE7EAF0);
        t.border = Color::hex(0xCDD3DE);
        t.border_strong = Color::hex(0x929BAA);
        t.divider = Color::hex(0xE1E5EC);
        t.success = Color::hex(0x147A4B); t.success_bg = Color::hex(0xE3F4EB);
        t.warning = Color::hex(0x8C5A00); t.warning_bg = Color::hex(0xFFF2D7);
        t.error = Color::hex(0xB4232C); t.error_bg = Color::hex(0xFCE8E8);
        t.info = Color::hex(0x245BB5); t.info_bg = Color::hex(0xE8F0FE);
    } else { // High contrast
        t.window_bg = Color::hex(0x000000);
        t.surface_base = Color::hex(0x000000);
        t.surface_elevated = Color::hex(0x101010);
        t.surface_sunken = Color::hex(0x000000);
        t.surface_card = Color::hex(0x101010);
        t.surface_taskbar = Color::hex(0x000000);
        t.surface_popup = Color::hex(0x000000);
        t.surface_modal = Color::hex(0x000000);
        t.surface_menu = Color::hex(0x000000);
        t.surface_tooltip = Color::hex(0xFFFF00);
        t.input_bg = Color::hex(0x000000);
        t.overlay_backdrop = Color{0.0, 0.0, 0.0, 0.82};
        t.text_primary = Color::hex(0xFFFFFF);
        t.text_secondary = Color::hex(0xFFFFFF);
        t.text_muted = Color::hex(0xE0E0E0);
        t.text_disabled = Color::hex(0xBDBDBD);
        t.text_inverse = Color::hex(0x000000);
        t.text_link = Color::hex(0x00FFFF);
        t.surface_hover = Color::hex(0x292929);
        t.surface_pressed = Color::hex(0x444444);
        t.surface_selected = Color::hex(0x202020);
        t.border_subtle = Color::hex(0xFFFFFF);
        t.border = Color::hex(0xFFFFFF);
        t.border_strong = Color::hex(0xFFFF00);
        t.divider = Color::hex(0xFFFFFF);
        t.success = Color::hex(0x00FF80); t.success_bg = Color::hex(0x002010);
        t.warning = Color::hex(0xFFFF00); t.warning_bg = Color::hex(0x302800);
        t.error = Color::hex(0xFF6666); t.error_bg = Color::hex(0x300000);
        t.info = Color::hex(0x00FFFF); t.info_bg = Color::hex(0x002020);
        t.radius_small = 2; t.radius_medium = 3; t.radius_large = 4;
    }
    t.accent = accent;
    t.on_accent = contrast_text(accent);
    t.accent_hover = theme::mix(accent, light ? Color::hex(0x000000) : Color::hex(0xFFFFFF), light ? 0.10 : 0.14);
    t.accent_pressed = theme::mix(accent, light ? Color::hex(0x000000) : Color::hex(0x000000), 0.18);
    t.accent_subtle = theme::mix(accent, t.surface_base, light ? 0.88 : 0.82);
    t.focus_ring = hc ? Color::hex(0xFFFF00) : accent;
    t.border_focus = hc ? Color::hex(0xFFFF00) : accent;
    t.radius_small = hc ? 2.0 : 4.0;
    t.radius_medium = hc ? 3.0 : 7.0;
    t.radius_large = hc ? 4.0 : 12.0;
    t.spacing = 8.0;
    t.density = 1.0;
    t.text_scale = 1.0;
    t.reduced_motion = false;
    t.translucency = false;
    return t;
}

// Legacy mutable colors are defined once in ui.hpp and refreshed below.
inline Tokens& active_tokens() {
    static Tokens t = make_tokens(ColorMode::Dark, Palette::Neutral, Color::hex(0x5B8DEF));
    return t;
}
inline Preferences& preferences() { static Preferences p; return p; }
inline std::vector<std::function<void()>>& listeners() {
    static std::vector<std::function<void()>> v;
    return v;
}
inline bool& initialized_flag() { static bool v = false; return v; }

inline void notify_changed() {
    // Invoke a snapshot: listeners may register/unregister themselves while
    // handling a theme update without invalidating this iteration.
    const auto callbacks = listeners();
    for (const auto& cb : callbacks) if (cb) cb();
    if (ui::ctx().dpy) {
        for (auto* canvas : ui::ctx().canvases) {
            if (!canvas) continue;
            XSetWindowBackground(ui::ctx().dpy, canvas->win, frame_bg.pixel());
            XSetWindowBorder(ui::ctx().dpy, canvas->win, border_inactive.pixel());
            canvas->invalidate_all();
        }
        XFlush(ui::ctx().dpy);
    }
}
inline size_t add_listener(std::function<void()> cb) {
    listeners().push_back(std::move(cb));
    return listeners().size() - 1;
}
inline void remove_listener(size_t id) {
    if (id < listeners().size()) listeners()[id] = {};
}

inline void apply_tokens() {
    Preferences& p = preferences();
    Color base_accent = p.custom_accent_enabled ? p.custom_accent : Color::hex(0x5B8DEF);
    if (p.palette == Palette::Warm && !p.custom_accent_enabled) base_accent = Color::hex(0xD28A58);
    if (p.palette == Palette::Cool && !p.custom_accent_enabled) base_accent = Color::hex(0x4A9BCB);
    if (p.mode == ColorMode::HighContrast && !p.custom_accent_enabled)
        base_accent = Color::hex(0x00FFFF);
    ColorMode effective = p.mode;
    if (effective == ColorMode::Automatic)
        effective = p.automatic_dark ? ColorMode::Dark : ColorMode::Light;
    Tokens t = make_tokens(effective, p.palette, base_accent);
    for (const auto& entry : p.token_overrides) {
        const std::string& k = entry.first;
        const Color& c = entry.second;
#define XLIGHT_TOKEN(name, field) if (k == name) t.field = c
        XLIGHT_TOKEN("window_bg", window_bg);
        XLIGHT_TOKEN("surface_base", surface_base);
        XLIGHT_TOKEN("surface_elevated", surface_elevated);
        XLIGHT_TOKEN("surface_sunken", surface_sunken);
        XLIGHT_TOKEN("surface_card", surface_card);
        XLIGHT_TOKEN("surface_taskbar", surface_taskbar);
        XLIGHT_TOKEN("surface_popup", surface_popup);
        XLIGHT_TOKEN("surface_modal", surface_modal);
        XLIGHT_TOKEN("surface_menu", surface_menu);
        XLIGHT_TOKEN("surface_tooltip", surface_tooltip);
        XLIGHT_TOKEN("input_bg", input_bg);
        XLIGHT_TOKEN("text_primary", text_primary);
        XLIGHT_TOKEN("text_secondary", text_secondary);
        XLIGHT_TOKEN("text_muted", text_muted);
        XLIGHT_TOKEN("text_disabled", text_disabled);
        XLIGHT_TOKEN("text_inverse", text_inverse);
        XLIGHT_TOKEN("text_link", text_link);
        XLIGHT_TOKEN("accent", accent);
        XLIGHT_TOKEN("accent_hover", accent_hover);
        XLIGHT_TOKEN("accent_pressed", accent_pressed);
        XLIGHT_TOKEN("accent_subtle", accent_subtle);
        XLIGHT_TOKEN("surface_hover", surface_hover);
        XLIGHT_TOKEN("surface_pressed", surface_pressed);
        XLIGHT_TOKEN("surface_selected", surface_selected);
        XLIGHT_TOKEN("focus_ring", focus_ring);
        XLIGHT_TOKEN("border_subtle", border_subtle);
        XLIGHT_TOKEN("border", border);
        XLIGHT_TOKEN("border_strong", border_strong);
        XLIGHT_TOKEN("border_focus", border_focus);
        XLIGHT_TOKEN("divider", divider);
        XLIGHT_TOKEN("success", success);
        XLIGHT_TOKEN("success_bg", success_bg);
        XLIGHT_TOKEN("warning", warning);
        XLIGHT_TOKEN("warning_bg", warning_bg);
        XLIGHT_TOKEN("error", error);
        XLIGHT_TOKEN("error_bg", error_bg);
        XLIGHT_TOKEN("info", info);
        XLIGHT_TOKEN("info_bg", info_bg);
#undef XLIGHT_TOKEN
    }
    // `on_accent` is derived rather than user-overridden so a custom accent
    // token cannot accidentally leave foreground text at an unreadable color.
    t.on_accent = contrast_text(t.accent);
    t.reduced_motion = p.reduced_motion;
    t.translucency = p.translucency;
    t.text_scale = std::clamp(p.text_scale, 0.75, 1.75);
    active_tokens() = t;
    // Legacy compatibility mapping.
    frame_bg = t.window_bg;
    title_active = t.surface_elevated;
    title_inactive = t.surface_taskbar;
    text_active = t.text_primary;
    text_inactive = t.text_muted;
    border_active = t.border_focus;
    border_inactive = t.border;
    btn_neutral = t.surface_hover;
    btn_close = t.error;
    btn_min = t.surface_hover;
    btn_max = t.surface_hover;
    accent = t.accent;
    anim::set_reduced_motion(p.reduced_motion);
    notify_changed();
}

class JsonReader {
    std::string s; // own the source; callers commonly pass stream.str() temporaries
    size_t p = 0;
    void ws() { while (p < s.size() && (unsigned char)s[p] <= 32) ++p; }
    bool string(std::string& out) {
        ws();
        if (p >= s.size() || s[p++] != '"') return false;
        out.clear();
        while (p < s.size()) {
            char c = s[p++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= s.size()) return false;
                char e = s[p++];
                if (e == '"' || e == '\\' || e == '/') out += e;
                else if (e == 'n') out += '\n';
                else if (e == 'r') out += '\r';
                else if (e == 't') out += '\t';
                else return false;
            } else out += c;
        }
        return false;
    }
    bool skip_value() {
        ws();
        if (p >= s.size()) return false;
        if (s[p] == '"') { std::string tmp; return string(tmp); }
        if (s[p] == '{' || s[p] == '[') {
            char open = s[p++], close = open == '{' ? '}' : ']';
            ws();
            if (p < s.size() && s[p] == close) { ++p; return true; }
            while (p < s.size()) {
                if (open == '{') {
                    std::string key;
                    if (!string(key)) return false;
                    ws(); if (p >= s.size() || s[p++] != ':') return false;
                }
                if (!skip_value()) return false;
                ws();
                if (p < s.size() && s[p] == close) { ++p; return true; }
                if (p >= s.size() || s[p++] != ',') return false;
            }
            return false;
        }
        size_t start = p;
        while (p < s.size() && s[p] != ',' && s[p] != '}' && s[p] != ']' &&
               (unsigned char)s[p] > 32) ++p;
        return p > start;
    }
    bool scalar_string(std::string& out) {
        ws();
        if (p < s.size() && s[p] == '"') return string(out);
        size_t start = p;
        while (p < s.size() && s[p] != ',' && s[p] != '}' && (unsigned char)s[p] > 32) ++p;
        if (p == start) return false;
        out = s.substr(start, p - start);
        return true;
    }
public:
    explicit JsonReader(const std::string& src) : s(src) {}
    bool parse(Preferences& pref) {
        ws();
        if (p >= s.size() || s[p++] != '{') return false;
        bool schema_seen = false;
        ws();
        if (p < s.size() && s[p] == '}') return false;
        while (p < s.size()) {
            std::string key;
            if (!string(key)) return false;
            ws(); if (p >= s.size() || s[p++] != ':') return false;
            ws();
            if (key == "schema_version") {
                std::string v; if (!scalar_string(v)) return false;
                char* e = nullptr; long n = std::strtol(v.c_str(), &e, 10);
                if (!e || *e || n != 1) return false;
                schema_seen = true;
            } else if (key == "wallpaper_path" || key == "wallpaper_fit") {
                std::string v; if (!scalar_string(v) || v.size() > 4096) return false;
                if (key == "wallpaper_path") pref.wallpaper_path = v;
                else {
                    if (v!="fill" && v!="fit" && v!="stretch" && v!="center" && v!="tile" && v!="span") return false;
                    pref.wallpaper_fit = v;
                }
            } else if (key == "mode" || key == "palette" || key == "accent" ||
                       key == "reduced_motion" || key == "translucency" ||
                       key == "text_scale" || key == "automatic_dark" ||
                       key == "automatic_day_start" || key == "automatic_night_start") {
                std::string v; if (!scalar_string(v)) return false;
                if (key == "mode") {
                    if (v == "dark") pref.mode = ColorMode::Dark;
                    else if (v == "light") pref.mode = ColorMode::Light;
                    else if (v == "automatic") pref.mode = ColorMode::Automatic;
                    else if (v == "high_contrast") pref.mode = ColorMode::HighContrast;
                    else return false;
                } else if (key == "palette") {
                    if (v == "neutral") pref.palette = Palette::Neutral;
                    else if (v == "cool") pref.palette = Palette::Cool;
                    else if (v == "warm") pref.palette = Palette::Warm;
                    else return false;
                } else if (key == "accent") {
                    if (v == "null") pref.custom_accent_enabled = false;
                    else {
                        if (!parse_hex_color(v, pref.custom_accent)) return false;
                        pref.custom_accent_enabled = true;
                    }
                } else if (key == "reduced_motion" || key == "translucency" || key == "automatic_dark") {
                    if (v != "true" && v != "false") return false;
                    bool b = v == "true";
                    if (key == "reduced_motion") pref.reduced_motion = b;
                    else if (key == "translucency") pref.translucency = b;
                    else pref.automatic_dark = b;
                } else if (key == "text_scale") {
                    char* e = nullptr; double n = std::strtod(v.c_str(), &e);
                    if (!e || *e || !std::isfinite(n) || n < 0.75 || n > 1.75) return false;
                    pref.text_scale = n;
                } else {
                    char* e = nullptr; long n = std::strtol(v.c_str(), &e, 10);
                    if (!e || *e || n < 0 || n > 23) return false;
                    if (key == "automatic_day_start") pref.automatic_day_start = (int)n;
                    else pref.automatic_night_start = (int)n;
                }
            } else if (key == "tokens") {
                ws(); if (p >= s.size() || s[p++] != '{') return false;
                ws();
                if (p < s.size() && s[p] == '}') ++p;
                else {
                    while (p < s.size()) {
                        std::string name, value;
                        if (!string(name)) return false;
                        ws(); if (p >= s.size() || s[p++] != ':') return false;
                        if (!scalar_string(value)) return false;
                        Color c;
                        if (!parse_hex_color(value, c)) return false;
                        pref.token_overrides[name] = c;
                        ws();
                        if (p < s.size() && s[p] == '}') { ++p; break; }
                        if (p >= s.size() || s[p++] != ',') return false;
                    }
                }
            } else if (!skip_value()) return false; // tolerate unknown future keys
            ws();
            if (p < s.size() && s[p] == '}') { ++p; break; }
            if (p >= s.size() || s[p++] != ',') return false;
        }
        ws();
        return schema_seen && p == s.size();
    }
};

inline std::string config_dir() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    std::string root = (xdg && *xdg) ? xdg : ((home && *home) ? std::string(home) + "/.config" : ".");
    std::string dir = root + "/xlight";
    mkdir(root.c_str(), 0755);
    mkdir(dir.c_str(), 0755);
    return dir;
}
inline std::string config_path() { return config_dir() + "/appearance.json"; }

inline bool write_atomic(const std::string& path, const std::string& data) {
    auto write_file = [](const std::string& p, const std::string& content) {
        int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        size_t off = 0;
        while (off < content.size()) {
            ssize_t n = write(fd, content.data() + off, content.size() - off);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { close(fd); return false; }
            off += (size_t)n;
        }
        bool ok = fsync(fd) == 0;
        close(fd);
        return ok;
    };
    std::ifstream old(path, std::ios::binary);
    if (old) {
        std::ostringstream ss; ss << old.rdbuf();
        const std::string backup_tmp = path + ".bak.tmp";
        if (!write_file(backup_tmp, ss.str())) { unlink(backup_tmp.c_str()); return false; }
        if (rename(backup_tmp.c_str(), (path + ".bak").c_str()) != 0) {
            unlink(backup_tmp.c_str()); return false;
        }
    }
    const std::string tmp = path + ".tmp";
    if (!write_file(tmp, data)) { unlink(tmp.c_str()); return false; }
    if (rename(tmp.c_str(), path.c_str()) != 0) { unlink(tmp.c_str()); return false; }
    // Persist the directory entry as well as file contents so the rename survives
    // a sudden power loss on filesystems that require an explicit directory fsync.
    const size_t slash = path.find_last_of('/');
    const std::string dir = (slash == std::string::npos) ? "." :
                            (slash == 0 ? "/" : path.substr(0, slash));
    int dfd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) { bool ok = fsync(dfd) == 0; close(dfd); if (!ok) return false; }
    return true;
}
inline std::string json_string(const std::string& value) {
    std::string out="\"";
    for (unsigned char c : value) {
        if (c=='\\' || c=='\"') { out.push_back('\\'); out.push_back((char)c); }
        else if (c=='\n') out += "\\n";
        else if (c=='\r') out += "\\r";
        else if (c=='\t') out += "\\t";
        else if (c>=32) out.push_back((char)c);
    }
    out.push_back('\"'); return out;
}
inline std::string serialize() {
    const Preferences& p = preferences();
    std::ostringstream s;
    s << "{\n  \"schema_version\": 1,\n"
      << "  \"mode\": \"" << mode_name(p.mode) << "\",\n"
      << "  \"palette\": \"" << palette_name(p.palette) << "\",\n"
      << "  \"accent\": " << (p.custom_accent_enabled ? "\"" + color_hex(p.custom_accent) + "\"" : "null") << ",\n"
      << "  \"reduced_motion\": " << (p.reduced_motion ? "true" : "false") << ",\n"
      << "  \"translucency\": " << (p.translucency ? "true" : "false") << ",\n"
      << "  \"text_scale\": " << p.text_scale << ",\n"
      << "  \"automatic_dark\": " << (p.automatic_dark ? "true" : "false") << ",\n"
      << "  \"automatic_day_start\": " << p.automatic_day_start << ",\n"
      << "  \"automatic_night_start\": " << p.automatic_night_start << ",\n"
      << "  \"wallpaper_path\": " << json_string(p.wallpaper_path) << ",\n"
      << "  \"wallpaper_fit\": " << json_string(p.wallpaper_fit) << ",\n"
      << "  \"tokens\": {";
    bool first = true;
    for (const auto& kv : p.token_overrides) {
        if (!first) s << ",";
        first = false;
        s << "\n    \"" << kv.first << "\": \"" << color_hex(kv.second) << "\"";
    }
    if (!p.token_overrides.empty()) s << "\n  ";
    s << "}\n}\n";
    return s.str();
}
inline bool save() { return write_atomic(config_path(), serialize()); }

inline bool load_from_path(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss; ss << in.rdbuf();
    Preferences parsed;
    JsonReader reader(ss.str());
    if (!reader.parse(parsed)) return false;
    preferences() = std::move(parsed);
    apply_tokens();
    return true;
}
inline bool load() {
    const std::string path = config_path();
    if (load_from_path(path)) return true;
    if (load_from_path(path + ".bak")) {
        // Do not rotate the malformed primary over the valid backup.
        unlink(path.c_str());
        save();
        return true;
    }
    return false;
}
inline void initialize() {
    if (initialized_flag()) return;
    initialized_flag() = true;
    if (!load()) apply_tokens();
}
inline void set_mode(ColorMode mode, bool persist = true) {
    preferences().mode = mode;
    apply_tokens();
    if (persist) save();
}
inline void set_palette(Palette palette, bool persist = true) {
    preferences().palette = palette;
    apply_tokens();
    if (persist) save();
}
inline void set_accent(const Color& c, bool persist = true) {
    if (!valid_color(c)) return;
    preferences().custom_accent_enabled = true;
    preferences().custom_accent = c;
    apply_tokens();
    if (persist) save();
}
inline void clear_custom_accent(bool persist = true) {
    preferences().custom_accent_enabled = false;
    apply_tokens();
    if (persist) save();
}
inline void set_reduced_motion(bool enabled, bool persist = true) {
    preferences().reduced_motion = enabled;
    apply_tokens();
    if (persist) save();
}
inline void set_translucency(bool enabled, bool persist = true) {
    preferences().translucency = enabled;
    apply_tokens();
    if (persist) save();
}
inline bool set_text_scale(double scale, bool persist = true) {
    if (!std::isfinite(scale) || scale < 0.75 || scale > 1.75) return false;
    preferences().text_scale = scale;
    apply_tokens();
    if (persist) save();
    return true;
}
inline bool set_automatic_schedule(int day_start, int night_start, bool persist = true) {
    if (day_start < 0 || day_start > 23 || night_start < 0 || night_start > 23) return false;
    preferences().automatic_day_start = day_start;
    preferences().automatic_night_start = night_start;
    if (preferences().mode == ColorMode::Automatic) apply_tokens();
    if (persist) save();
    return true;
}
inline void set_automatic_dark(bool dark, bool persist = true) {
    preferences().automatic_dark = dark;
    if (preferences().mode == ColorMode::Automatic) apply_tokens();
    if (persist) save();
}
inline bool set_token_override(const std::string& key, const Color& color, bool persist = true) {
    static const std::vector<std::string> allowed = {
        "window_bg","surface_base","surface_elevated","surface_sunken","surface_card",
        "surface_taskbar","surface_popup","surface_modal","surface_menu","surface_tooltip",
        "input_bg","text_primary","text_secondary","text_muted","text_disabled","text_inverse",
        "text_link","accent","accent_hover","accent_pressed","accent_subtle","surface_hover",
        "surface_pressed","surface_selected","focus_ring","border_subtle","border","border_strong",
        "border_focus","divider","success","success_bg","warning","warning_bg","error","error_bg","info","info_bg"
    };
    if (!valid_color(color) || std::find(allowed.begin(), allowed.end(), key) == allowed.end()) return false;
    preferences().token_overrides[key] = color;
    apply_tokens();
    if (persist) save();
    return true;
}
inline void clear_token_overrides(bool persist = true) {
    preferences().token_overrides.clear();
    apply_tokens();
    if (persist) save();
}
} // namespace theme

namespace ui {
inline void Context::init(Display* d) {
    dpy = d;
    screen = DefaultScreen(d);
    depth = DefaultDepth(d, screen);
    vis = DefaultVisual(d, screen);
    theme::initialize();
}
} // namespace ui
