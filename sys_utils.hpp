// sys_utils.hpp - Lightweight system utilities: X11 icons, .desktop scanner, and JSON config.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "widgets.hpp"

namespace sysutil {

inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

inline std::string lower_str(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

inline std::string config_dir() {
    const char* xdg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    std::string dir = xdg ? std::string(xdg) : std::string(home ? home : "") + "/.config";
    dir += "/xlight";
    mkdir(dir.c_str(), 0755);
    return dir;
}

inline std::string exec_sync(const std::string& cmd) {
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return "";
    std::string out;
    char buf[1024];
    while (fgets(buf, sizeof buf, fp)) out += buf;
    pclose(fp);
    return out;
}

inline std::string shell_quote(const std::string& s) {
    std::string r = "'";
    for (char c : s) r += (c == '\'') ? "'\\''" : std::string(1, c);
    r += "'";
    return r;
}

// High-quality icon scaler: exact area-averaging for downscaling, CAIRO_FILTER_BEST for upscaling.
// Takes ownership of `src` if it returns `src` directly, or destroys `src` when returning a new surface.
inline cairo_surface_t* scale_surface_hq(cairo_surface_t* src, int dw, int dh) {
    if (!src || cairo_surface_status(src) != CAIRO_STATUS_SUCCESS || dw <= 0 || dh <= 0) {
        if (src) cairo_surface_destroy(src);
        return nullptr;
    }
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    if (sw <= 0 || sh <= 0) { cairo_surface_destroy(src); return nullptr; }

    cairo_surface_t* argb = src;
    if (cairo_image_surface_get_format(src) != CAIRO_FORMAT_ARGB32) {
        argb = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
        cairo_t* cr = cairo_create(argb);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(cr, src, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_destroy(src);
    }

    if (sw == dw && sh == dh) return argb;

    cairo_surface_t* dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dw, dh);
    if (dw < sw && dh < sh) {
        cairo_surface_flush(argb);
        const unsigned char* sdata = cairo_image_surface_get_data(argb);
        int sstride = cairo_image_surface_get_stride(argb);
        unsigned char* ddata = cairo_image_surface_get_data(dst);
        int dstride = cairo_image_surface_get_stride(dst);

        double sx_ratio = (double)sw / dw;
        double sy_ratio = (double)sh / dh;

        for (int dy = 0; dy < dh; dy++) {
            double fy0 = dy * sy_ratio;
            double fy1 = (dy + 1) * sy_ratio;
            int sy0 = std::max(0, (int)std::floor(fy0));
            int sy1 = std::min(sh - 1, (int)std::ceil(fy1) - 1);
            uint32_t* drow = (uint32_t*)(ddata + dy * dstride);

            for (int dx = 0; dx < dw; dx++) {
                double fx0 = dx * sx_ratio;
                double fx1 = (dx + 1) * sx_ratio;
                int sx0 = std::max(0, (int)std::floor(fx0));
                int sx1 = std::min(sw - 1, (int)std::ceil(fx1) - 1);

                double sa = 0, sr = 0, sg = 0, sb = 0, wsum = 0;
                for (int sy = sy0; sy <= sy1; sy++) {
                    double wy = std::min(fy1, (double)(sy + 1)) - std::max(fy0, (double)sy);
                    if (wy <= 0) continue;
                    const uint32_t* srow = (const uint32_t*)(sdata + sy * sstride);
                    for (int sx = sx0; sx <= sx1; sx++) {
                        double wx = std::min(fx1, (double)(sx + 1)) - std::max(fx0, (double)sx);
                        if (wx <= 0) continue;
                        double w = wx * wy;
                        uint32_t px = srow[sx];
                        sa += ((px >> 24) & 255) * w;
                        sr += ((px >> 16) & 255) * w;
                        sg += ((px >> 8)  & 255) * w;
                        sb += (px         & 255) * w;
                        wsum += w;
                    }
                }
                if (wsum > 0) {
                    uint32_t a = (uint32_t)std::clamp((int)std::lround(sa / wsum), 0, 255);
                    uint32_t r = (uint32_t)std::clamp((int)std::lround(sr / wsum), 0, (int)a);
                    uint32_t g = (uint32_t)std::clamp((int)std::lround(sg / wsum), 0, (int)a);
                    uint32_t b = (uint32_t)std::clamp((int)std::lround(sb / wsum), 0, (int)a);
                    drow[dx] = (a << 24) | (r << 16) | (g << 8) | b;
                } else {
                    drow[dx] = 0;
                }
            }
        }
        cairo_surface_mark_dirty(dst);
    } else {
        cairo_t* cr = cairo_create(dst);
        cairo_scale(cr, (double)dw / sw, (double)dh / sh);
        cairo_set_source_surface(cr, argb, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_destroy(cr);
    }
    cairo_surface_destroy(argb);
    return dst;
}

// ------------------------------------------------------------------ X11 window icon (_NET_WM_ICON)
inline cairo_surface_t* get_window_icon(Display* dpy, Window w, int target_sz = 20) {
    Atom net_icon = XInternAtom(dpy, "_NET_WM_ICON", False);
    Atom type; int fmt; unsigned long n = 0, after = 0; unsigned char* data = nullptr;
    if (XGetWindowProperty(dpy, w, net_icon, 0, 262144, False, XA_CARDINAL,
                           &type, &fmt, &n, &after, &data) != Success || !data || n < 3) {
        if (data) XFree(data);
        return nullptr;
    }

    const unsigned long* p = (const unsigned long*)data;
    const unsigned long* best_px = nullptr;
    int best_w = 0, best_h = 0, best_diff = 999999;
    bool best_ge = false;

    unsigned long i = 0;
    while (i + 2 <= n) {
        int iw = (int)p[i], ih = (int)p[i + 1];
        if (iw <= 0 || ih <= 0 || iw > 512 || ih > 512) break;
        unsigned long len = (unsigned long)iw * (unsigned long)ih;
        if (i + 2 + len > n) break;
        int min_dim = std::min(iw, ih);
        bool is_ge = (min_dim >= target_sz);
        int diff = is_ge ? (min_dim - target_sz) : (target_sz - min_dim);
        if (!best_px || (is_ge && !best_ge) || (is_ge == best_ge && diff < best_diff)) {
            best_diff = diff; best_w = iw; best_h = ih; best_px = p + i + 2; best_ge = is_ge;
        }
        i += 2 + len;
    }

    cairo_surface_t* out = nullptr;
    if (best_px && best_w > 0 && best_h > 0) {
        cairo_surface_t* src = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, best_w, best_h);
        unsigned char* dst = cairo_image_surface_get_data(src);
        int stride = cairo_image_surface_get_stride(src);
        for (int y = 0; y < best_h; y++) {
            uint32_t* row = (uint32_t*)(dst + y * stride);
            for (int x = 0; x < best_w; x++) {
                uint32_t px = (uint32_t)best_px[y * best_w + x];
                uint32_t a = (px >> 24) & 255;
                uint32_t r = (((px >> 16) & 255) * a + 127) / 255;
                uint32_t g = (((px >> 8) & 255) * a + 127) / 255;
                uint32_t b = ((px & 255) * a + 127) / 255;
                row[x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        cairo_surface_mark_dirty(src);
        out = scale_surface_hq(src, target_sz, target_sz);
    }
    XFree(data);
    return out;
}

inline std::string get_wm_class(Display* dpy, Window w) {
    XClassHint ch{nullptr, nullptr};
    std::string res;
    if (XGetClassHint(dpy, w, &ch)) {
        if (ch.res_class) res = ch.res_class;
        else if (ch.res_name) res = ch.res_name;
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    }
    return res;
}

// Draw an app icon (or sleek initial badge fallback if surface is null)
inline void draw_app_icon(cairo_t* cr, cairo_surface_t* icon, const std::string& label,
                          double x, double y, double sz, const ui::Color& badge_col = ui::Color::hex(0x3B3F4A)) {
    if (icon) {
        int iw = cairo_image_surface_get_width(icon);
        int ih = cairo_image_surface_get_height(icon);
        if (iw > 0 && ih > 0) {
            double ix = std::round(x);
            double iy = std::round(y);
            int target = (int)std::lround(sz);
            cairo_save(cr);
            cairo_translate(cr, ix, iy);
            if (iw != target || ih != target) {
                cairo_scale(cr, sz / iw, sz / ih);
                cairo_set_source_surface(cr, icon, 0, 0);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            } else {
                cairo_set_source_surface(cr, icon, 0, 0);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
            }
            cairo_paint(cr);
            cairo_restore(cr);
            return;
        }
    }
    // rounded badge with first letter
    fw::Cairo c(cr);
    c.fill_rounded_rect(x, y, sz, sz, 4.0, badge_col);

    // Preserve a complete first UTF-8 code point for the fallback icon badge.
    std::string initial = "?";
    if (!label.empty()) {
        const unsigned char lead = (unsigned char)label[0];
        const size_t count = (lead & 0x80) == 0 ? 1
                           : (lead & 0xE0) == 0xC0 ? 2
                           : (lead & 0xF0) == 0xE0 ? 3
                           : (lead & 0xF8) == 0xF0 ? 4 : 1;
        if (count <= label.size()) {
            bool valid = true;
            for (size_t i = 1; i < count; ++i)
                if (((unsigned char)label[i] & 0xC0) != 0x80) valid = false;
            if (valid) initial.assign(label.data(), count);
        }
        if (initial.size() == 1 && (unsigned char)initial[0] < 0x80)
            initial[0] = (char)std::toupper((unsigned char)initial[0]);
    }
    c.text_centered_raw({static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)),
                         static_cast<int>(std::lround(sz)), static_cast<int>(std::lround(sz))},
                        initial, sz * 0.56, theme::text_active, true);
}

// Rounded rectangle path helper (path-safe via fw::Cairo)
inline void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    fw::Cairo(cr).rounded_rect(x, y, w, h, r);
}

// ------------------------------------------------------------------ .desktop app scanner
struct AppEntry {
    std::string name;
    std::string exec;
    std::string wm_class;
    std::string icon_name;
    bool is_user = false;
    cairo_surface_t* icon = nullptr;
    std::string desktop_id;
    bool prefers_non_default_gpu = false;
};

inline std::string clean_exec(std::string ex) {
    std::string out;
    for (size_t i = 0; i < ex.size(); i++) {
        if (ex[i] == '%' && i + 1 < ex.size()) { i++; continue; }
        out += ex[i];
    }
    return trim(out);
}

inline cairo_surface_t* load_icon_by_name(const std::string& name, int sz = 20) {
    if (name.empty()) return nullptr;
    auto try_file = [&](const std::string& p) -> cairo_surface_t* {
        if (access(p.c_str(), R_OK) != 0) return nullptr;
        if (p.size() > 4 && p.substr(p.size() - 4) == ".svg") return ui::load_svg_icon(p, sz);
        if (p.size() > 4 && p.substr(p.size() - 4) == ".png") {
            cairo_surface_t* s = cairo_image_surface_create_from_png(p.c_str());
            if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return nullptr; }
            return scale_surface_hq(s, sz, sz);
        }
        return nullptr;
    };

    if (name[0] == '/') return try_file(name);
    const char* home = getenv("HOME");
    std::vector<std::string> bases;
    if (home) bases.push_back(std::string(home) + "/.local/share/icons/hicolor");
    bases.push_back("/usr/share/icons/hicolor");
    bases.push_back("/usr/share/icons/Adwaita");
    bases.push_back("/usr/share/icons/breeze");
    const char* sizes[] = {"22x22", "24x24", "scalable", "32x32", "48x48", "64x64", "128x128", "256x256", "16x16"};
    const char* exts[]  = {".png", ".svg"};
    for (const auto& b : bases) {
        for (const char* s : sizes) {
            for (const char* ext : exts) {
                std::string p = b + "/" + s + "/apps/" + name + ext;
                if (auto* surf = try_file(p)) return surf;
            }
        }
    }
    for (const char* ext : exts) {
        if (auto* surf = try_file("/usr/share/pixmaps/" + name + ext)) return surf;
    }
    return nullptr;
}

inline void scan_desktop_dir(const std::string& dir, bool is_user, std::vector<AppEntry>& out) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string fn = ent->d_name;
        if (fn.size() < 9 || fn.substr(fn.size() - 8) != ".desktop") continue;
        std::ifstream f(dir + "/" + fn);
        if (!f) continue;

        bool in_entry = false, hidden = false, prefers_dgpu = false;
        std::string type, name, exec, wm_class, icon;
        std::string line;
        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#') continue;
            if (line[0] == '[') { in_entry = (line == "[Desktop Entry]"); continue; }
            if (!in_entry) continue;
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trim(line.substr(0, eq));
            std::string v = trim(line.substr(eq + 1));
            if (k == "Type") type = v;
            else if (k == "Name" && name.empty()) name = v;
            else if (k == "Exec" && exec.empty()) exec = clean_exec(v);
            else if (k == "Icon" && icon.empty()) icon = v;
            else if (k == "StartupWMClass") wm_class = v;
            else if ((k == "NoDisplay" || k == "Hidden") && lower_str(v) == "true") hidden = true;
            else if ((k == "PrefersNonDefaultGPU" || k == "X-KDE-RunOnDiscreteGpu") &&
                     lower_str(v) == "true") prefers_dgpu = true;
        }
        if (!hidden && type == "Application" && !name.empty() && !exec.empty()) {
            out.push_back({name, exec, wm_class, icon, is_user, nullptr, fn, prefers_dgpu});
        }
    }
    closedir(d);
}

inline std::vector<AppEntry> load_installed_apps() {
    std::vector<AppEntry> user_apps, sys_apps;
    const char* home = getenv("HOME");
    const char* xdg_data = getenv("XDG_DATA_HOME");
    std::string udir = xdg_data ? std::string(xdg_data) : std::string(home ? home : "") + "/.local/share";
    scan_desktop_dir(udir + "/applications", true, user_apps);
    scan_desktop_dir("/usr/local/share/applications", false, sys_apps);
    scan_desktop_dir("/usr/share/applications", false, sys_apps);

    auto by_name = [](const AppEntry& a, const AppEntry& b) {
        return lower_str(a.name) < lower_str(b.name);
    };
    std::sort(user_apps.begin(), user_apps.end(), by_name);
    std::sort(sys_apps.begin(), sys_apps.end(), by_name);

    // deduplicate by name within each group
    std::vector<AppEntry> res;
    auto push_unique = [&](std::vector<AppEntry>& src) {
        std::string prev;
        for (auto& a : src) {
            std::string key = lower_str(a.name) + "|" + a.exec;
            if (key == prev) continue;
            prev = key;
            res.push_back(std::move(a));
        }
    };
    push_unique(user_apps);
    push_unique(sys_apps);
    return res;
}

// ------------------------------------------------------------------ minimal JSON helpers
inline std::string json_escape(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else o += c;
    }
    return o + "\"";
}

struct JsonVal {
    enum Type { Null, Str, Num, Arr, Obj } type = Null;
    std::string str;
    double num = 0.0;
    std::vector<JsonVal> arr;
    std::map<std::string, JsonVal> obj;

    int as_int(int def = 0) const {
        if (type == Num) return (int)std::lround(num);
        if (type == Str && !str.empty()) return std::atoi(str.c_str());
        return def;
    }
};

struct JsonParser {
    const std::string& s;
    size_t i = 0;
    void ws() { while (i < s.size() && (unsigned char)s[i] <= ' ') i++; }
    bool parse_str(std::string& out) {
        ws();
        if (i >= s.size() || s[i] != '"') return false;
        i++; out.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\' && i < s.size()) {
                char e = s[i++];
                if (e == 'n') out += '\n';
                else if (e == 'r') out += '\r';
                else if (e == 't') out += '\t';
                else out += e;
            } else out += c;
        }
        return false;
    }
    JsonVal parse() {
        ws();
        JsonVal v;
        if (i >= s.size()) return v;
        if (s[i] == '"') { v.type = JsonVal::Str; parse_str(v.str); return v; }
        if (s[i] == '[') {
            v.type = JsonVal::Arr; i++; ws();
            while (i < s.size() && s[i] != ']') {
                v.arr.push_back(parse());
                ws();
                if (i < s.size() && s[i] == ',') i++;
                ws();
            }
            if (i < s.size() && s[i] == ']') i++;
            return v;
        }
        if (s[i] == '{') {
            v.type = JsonVal::Obj; i++; ws();
            while (i < s.size() && s[i] != '}') {
                std::string k;
                if (!parse_str(k)) break;
                ws();
                if (i < s.size() && s[i] == ':') i++;
                v.obj[k] = parse();
                ws();
                if (i < s.size() && s[i] == ',') i++;
                ws();
            }
            if (i < s.size() && s[i] == '}') i++;
            return v;
        }
        size_t start = i;
        while (i < s.size() && s[i] != ',' && s[i] != ']' && s[i] != '}' && (unsigned char)s[i] > ' ') i++;
        if (i > start) {
            std::string tok = s.substr(start, i - start);
            if (tok[0] == '-' || std::isdigit((unsigned char)tok[0])) {
                char* endp = nullptr;
                double val = std::strtod(tok.c_str(), &endp);
                if (endp != tok.c_str()) {
                    v.type = JsonVal::Num;
                    v.num = val;
                    v.str = std::move(tok);
                }
            }
        }
        return v;
    }
};


} // namespace sysutil
