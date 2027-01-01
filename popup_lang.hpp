// popup_lang.hpp - Keyboard layout indicator, primary-click cycler, and secondary-click searchable popup.
#pragma once
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "settings_ui.hpp"
#include "sys_utils.hpp"
#include "wm_types.hpp"

class LangPopup : public PopupBase {
public:
    struct VariantItem {
        std::string name;   // e.g. "winkeys", "pes"
        std::string desc;   // e.g. "Persian (Windows)"
    };

    struct LayoutItem {
        std::string code;   // e.g. "ir"
        std::string desc;   // e.g. "Persian"
        std::vector<VariantItem> variants;
    };

    struct CycleEntry {
        std::string code;
        std::string variant; // empty = default variant
    };

private:
    Window w_ = 0;
    std::unique_ptr<ui::Canvas> cv;
    bool open_ = false;
    int pw = 360, ph = 420;
    static constexpr int TOP_BAR_H = 48;
    static constexpr int ROW_H = 32;
    static constexpr int VAR_ROW_H = 28;
    static constexpr int REMOVE_BTN_W = 22;
    static constexpr int VAR_NAME_X = 40;
    static constexpr int VAR_DESC_X = 156;
    // Hover indicator for a header/row spans x=8..pw-12 (see draw). Right inset inside it:
    static constexpr int INDICATOR_RIGHT = 12; // pw - (8 + (pw-20)) = 12
    static constexpr int BADGE_GAP = 5;        // equal gap to top, bottom and right edge

    std::vector<LayoutItem> all_layouts;
    std::vector<int> filtered;          // indices into all_layouts
    std::vector<bool> expanded;         // per-layout expand state (indexed by layout index)
    std::vector<bool> touched;          // layout explicitly toggled (by user or search)
    int scroll_y = 0;
    int hover_row = -1;                 // flattened row index (see build_rows)
    bool hover_remove = false;          // pointer is over the remove button of hover_row
    fw::InputBox search;

    struct Row {
        int layout_idx;   // index into all_layouts
        int variant_idx;  // -1 = layout header, -2 = default/no-variant child, >=0 = variant child
    };
    std::vector<Row> rows;

    std::vector<CycleEntry> cycle_list = {{"us", ""}};
    size_t cycle_idx = 0;

    mutable std::vector<std::string> legacy_cache;

public:
    std::function<void()> on_layout_changed;

    LangPopup() {
        sync_from_system();
        search.set_placeholder("Search keyboard layouts...");
        search.on_change = [this](const std::string&) {
            scroll_y = 0;
            rebuild_filter();
            if (cv) cv->invalidate_all();
        };
        search.on_submit = [this](const std::string&) {
            if (!filtered.empty()) {
                toggle_entry(all_layouts[(size_t)filtered[0]].code, "");
            }
        };
        search.on_redraw = [this]() { if (cv) cv->invalidate_all(); };
    }

    Window win() const override { return w_; }
    bool is_open() const override { return open_; }

    std::string current_code() const {
        return cycle_list.empty() ? "us" : cycle_list[cycle_idx % cycle_list.size()].code;
    }

    std::string current_variant() const {
        return cycle_list.empty() ? "" : cycle_list[cycle_idx % cycle_list.size()].variant;
    }

    std::string current_label() const {
        std::string s = current_code();
        for (char& c : s) c = (char)std::toupper((unsigned char)c);
        if (s.size() > 3) s = s.substr(0, 3);
        return s;
    }

    const std::vector<std::string>& saved_layouts() const {
        legacy_cache.clear();
        for (const auto& e : cycle_list) legacy_cache.push_back(e.code);
        return legacy_cache;
    }

    std::vector<std::string> saved_cycle() const {
        std::vector<std::string> out;
        for (const auto& e : cycle_list)
            out.push_back(e.variant.empty() ? e.code : (e.code + ":" + e.variant));
        return out;
    }

    void set_saved_layouts(const std::vector<std::string>& ls) {
        if (ls.empty()) return;
        cycle_list.clear();
        for (const auto& s : ls) {
            size_t colon = s.find(':');
            if (colon == std::string::npos) {
                cycle_list.push_back({s, ""});
            } else {
                cycle_list.push_back({s.substr(0, colon), s.substr(colon + 1)});
            }
        }
        cycle_idx = 0;
        apply_layout(cycle_list[0].code, cycle_list[0].variant);
    }

    void sync_from_system() {
        std::string q = sysutil::exec_sync("setxkbmap -query 2>/dev/null");
        std::istringstream iss(q);
        std::string line;
        std::string layout_line, variant_line;
        while (std::getline(iss, line)) {
            if (line.rfind("layout:", 0) == 0)
                layout_line = sysutil::trim(line.substr(7));
            else if (line.rfind("variant:", 0) == 0)
                variant_line = sysutil::trim(line.substr(8));
        }
        if (!layout_line.empty()) {
            cycle_list.clear();
            std::vector<std::string> codes, vars;
            {
                std::stringstream ss(layout_line);
                std::string item;
                while (std::getline(ss, item, ',')) {
                    item = sysutil::trim(item);
                    if (!item.empty()) codes.push_back(item);
                }
            }
            {
                std::stringstream ss(variant_line);
                std::string item;
                while (std::getline(ss, item, ',')) {
                    item = sysutil::trim(item);
                    vars.push_back(item);
                }
            }
            for (size_t i = 0; i < codes.size(); i++) {
                std::string v = (i < vars.size()) ? vars[i] : "";
                cycle_list.push_back({codes[i], v});
            }
            if (cycle_list.empty()) cycle_list.push_back({"us", ""});
            cycle_idx = 0;
        }
    }

    void cycle_next() {
        if (cycle_list.size() <= 1) return;
        cycle_idx = (cycle_idx + 1) % cycle_list.size();
        apply_layout(cycle_list[cycle_idx].code, cycle_list[cycle_idx].variant);
    }

    void toggle_popup(int anchor_cx, int anchor_y, TaskbarSide side) {
        if (open_) { wm().close_popup(this); return; }
        ensure_layouts_loaded();
        search.clear(false);
        search.set_placeholder("Search keyboard layouts...");
        search.set_rect({10, 8, pw - 20, 32});
        search.set_focused(true);
        scroll_y = 0;
        hover_row = -1;
        hover_remove = false;
        // Explicitly collapse every layout. rebuild_filter() will not expand
        // anything unless the user types a non-empty search matching a variant.
        expanded.assign(all_layouts.size(), false);
        touched.assign(all_layouts.size(), false);
        rebuild_filter();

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
        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            if (search.handle_xevent(wm().dpy, w_, ev)) return true;
        }
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (search.handle_xevent(wm().dpy, w_, ev)) return true;
            if (ks == XK_Escape) {
                if (!search.text().empty()) search.clear(true);
                else wm().close_popup(this);
                return true;
            }
            return true;
        }
        if (ev.type == ButtonPress || ev.type == ButtonRelease || ev.type == MotionNotify) {
            if (search.handle_xevent(wm().dpy, w_, ev)) return true;
            if (ev.type == ButtonPress && ev.xbutton.button == Button1 &&
                !search.rect().contains(ev.xbutton.x, ev.xbutton.y)) search.set_focused(false);
        }
        if (ev.type == MotionNotify && ev.xmotion.window == w_) {
            int nh = hit_row(ev.xmotion.x, ev.xmotion.y);
            bool nrem = false;
            if (nh >= 0 && row_has_remove(nh)) nrem = hit_remove(ev.xmotion.x, ev.xmotion.y, nh);
            if (nh != hover_row || nrem != hover_remove) {
                hover_row = nh; hover_remove = nrem;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == LeaveNotify && ev.xcrossing.window == w_) {
            if (hover_row != -1 || hover_remove) {
                hover_row = -1; hover_remove = false;
                if (cv) cv->invalidate_all();
            }
            return true;
        }
        if (ev.type == ButtonPress && ev.xbutton.window == w_) {
            int x = ev.xbutton.x, y = ev.xbutton.y;
            if (x < 0 || y < 0 || x >= pw || y >= ph) { wm().close_popup(this); return true; }
            if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                int list_h = ph - TOP_BAR_H;
                int total_h = total_content_height();
                int max_s = std::max(0, total_h - list_h);
                scroll_y = std::clamp(scroll_y + (ev.xbutton.button == Button4 ? -32 : 32), 0, max_s);
                hover_row = hit_row(x, y);
                hover_remove = (hover_row >= 0 && row_has_remove(hover_row)) ? hit_remove(x, y, hover_row) : false;
                if (cv) cv->invalidate_all();
                return true;
            }
            if (ev.xbutton.button == Button1) {
                int idx = hit_row(x, y);
                if (idx >= 0 && idx < (int)rows.size()) {
                    // Remove button takes priority over row activation.
                    if (row_has_remove(idx) && hit_remove(x, y, idx)) {
                        remove_entry_at_row(idx);
                        if (cv) cv->invalidate_all();
                        return true; // keep popup open
                    }
                    bool was_header = (rows[(size_t)idx].variant_idx == -1);
                    activate_row(idx);
                    // Toggling a layout header changes the visible row set immediately;
                    // invalidate so expanded/collapsed children appear without waiting
                    // for the next Motion/Expose event.
                    if (was_header && cv) cv->invalidate_all();
                }
            }
            return true;
        }
        return false;
    }

private:
    // ---- cycle list helpers
    bool is_in_cycle(const std::string& code, const std::string& variant) const {
        for (const auto& e : cycle_list)
            if (e.code == code && e.variant == variant) return true;
        return false;
    }

    bool layout_has_selected_variant(const std::string& code) const {
        for (const auto& e : cycle_list)
            if (e.code == code && !e.variant.empty()) return true;
        return false;
    }

    bool is_active_entry(const std::string& code, const std::string& variant) const {
        if (cycle_list.empty()) return false;
        const auto& e = cycle_list[cycle_idx % cycle_list.size()];
        return e.code == code && e.variant == variant;
    }

    // ---- row <-> (code, variant) mapping
    void row_entry(const Row& r, std::string& code, std::string& variant) const {
        const auto& L = all_layouts[(size_t)r.layout_idx];
        code = L.code;
        if (r.variant_idx == -2) variant = "";
        else if (r.variant_idx >= 0) variant = L.variants[(size_t)r.variant_idx].name;
        else variant = ""; // header: not an entry
    }

    bool row_is_entry(const Row& r) const {
        return r.variant_idx != -1; // -2 or >=0 are selectable/removable entries
    }

    // A row can show/handle a remove button when:
    //  - it is a concrete entry (default child or variant child) that is in the cycle list, OR
    //  - it is a header for a variant-less layout whose default variant is in the cycle list.
    bool row_has_remove(int row_idx) const {
        if (row_idx < 0 || row_idx >= (int)rows.size()) return false;
        const Row& r = rows[(size_t)row_idx];
        if (row_is_entry(r)) {
            std::string code, variant;
            row_entry(r, code, variant);
            return is_in_cycle(code, variant);
        }
        // Header row
        const auto& L = all_layouts[(size_t)r.layout_idx];
        if (!L.variants.empty()) return false; // header with variants shows a count badge, not a remove button
        return is_in_cycle(L.code, "");
    }

    bool row_is_in_cycle(int row_idx) const {
        if (row_idx < 0 || row_idx >= (int)rows.size()) return false;
        const Row& r = rows[(size_t)row_idx];
        if (!row_is_entry(r)) return false;
        std::string code, variant;
        row_entry(r, code, variant);
        return is_in_cycle(code, variant);
    }

    void activate_row(int row_idx) {
        const Row& r = rows[(size_t)row_idx];
        const auto& L = all_layouts[(size_t)r.layout_idx];

        if (r.variant_idx == -1) {
            // Header: expand/collapse only when the layout has variants.
            if (!L.variants.empty()) {
                expanded[(size_t)r.layout_idx] = !expanded[(size_t)r.layout_idx];
                touched[(size_t)r.layout_idx] = true;
                rebuild_filter();
            } else {
                // No variants: header itself is the default-variant entry.
                toggle_entry(L.code, "");
            }
            return;
        }

        std::string code, variant;
        row_entry(r, code, variant);
        toggle_entry(code, variant);
    }

    void toggle_entry(const std::string& code, const std::string& variant) {
        auto it = std::find_if(cycle_list.begin(), cycle_list.end(), [&](const CycleEntry& e) {
            return e.code == code && e.variant == variant;
        });
        if (it != cycle_list.end()) {
            // Already added -> make it active (do not remove on click).
            cycle_idx = (size_t)(it - cycle_list.begin());
            apply_layout(code, variant);
            wm().close_popup(this);
            return;
        }
        cycle_list.push_back({code, variant});
        cycle_idx = cycle_list.size() - 1;
        apply_layout(code, variant);
        wm().close_popup(this);
    }

    void remove_entry_at_row(int row_idx) {
        const Row& r = rows[(size_t)row_idx];
        std::string code, variant;
        if (r.variant_idx == -1) {
            // Header remove: only valid for variant-less layouts.
            const auto& L = all_layouts[(size_t)r.layout_idx];
            code = L.code; variant = "";
        } else {
            row_entry(r, code, variant);
        }
        auto it = std::find_if(cycle_list.begin(), cycle_list.end(), [&](const CycleEntry& e) {
            return e.code == code && e.variant == variant;
        });
        if (it == cycle_list.end()) return;
        if (cycle_list.size() == 1) return; // never empty the list

        size_t pos = (size_t)(it - cycle_list.begin());
        bool was_active = (pos == cycle_idx % cycle_list.size());
        cycle_list.erase(cycle_list.begin() + (long)pos);
        if (was_active) {
            if (cycle_idx >= cycle_list.size()) cycle_idx = 0;
        } else if (pos < cycle_idx) {
            cycle_idx--;
        }
        // Re-apply the active layout and persist the new list.
        if (!cycle_list.empty())
            apply_layout(cycle_list[cycle_idx % cycle_list.size()].code,
                         cycle_list[cycle_idx % cycle_list.size()].variant);
        // Keep popup open; rebuild so the removed row loses its remove button/highlight.
        rebuild_filter();
    }

    // ---- geometry helpers
    // Right edge of the hover indicator: indicator is drawn at x=8, w=pw-20 -> right = pw-12.
    int indicator_right() const { return pw - INDICATOR_RIGHT; }

    // Badge/remove rect: inside the hover indicator, with BADGE_GAP on top, bottom, right.
    ui::Rect slot_rect_for_row(int row_idx) const {
        int y = TOP_BAR_H + 4 - scroll_y;
        for (int i = 0; i < row_idx && i < (int)rows.size(); i++)
            y += (rows[(size_t)i].variant_idx == -1) ? ROW_H : VAR_ROW_H;
        int rh = (rows[(size_t)row_idx].variant_idx == -1) ? ROW_H : VAR_ROW_H;
        // Indicator occupies y+1 .. y+rh-1 (height rh-2). Slot height = rh-2 - 2*gap.
        int sh = (rh - 2) - 2 * BADGE_GAP;
        int right = indicator_right() - BADGE_GAP;
        return {right, y + 1 + BADGE_GAP, sh, sh}; // square; width resolved by caller for badges
    }

    bool hit_remove(int x, int y, int row_idx) const {
        (void)y;
        ui::Rect sr = slot_rect_for_row(row_idx);
        int w = REMOVE_BTN_W;
        int sx = sr.x - w;
        return x >= sx && x < sx + w;
    }

    // Remove-button rect (uses fixed REMOVE_BTN_W, right-aligned inside the indicator).
    ui::Rect remove_rect_for_row(int row_idx) const {
        ui::Rect sr = slot_rect_for_row(row_idx);
        int rh = sr.h;
        int w = REMOVE_BTN_W;
        int h = std::min(rh, REMOVE_BTN_W);
        return {sr.x - w, sr.y + (sr.h - h) / 2, w, h};
    }

    // ---- layout / filter / row building
    void apply_layout(const std::string& code, const std::string& variant = "") {
        std::string cmd = "setxkbmap -layout " + sysutil::shell_quote(code);
        if (!variant.empty())
            cmd += " -variant " + sysutil::shell_quote(variant);
        cmd += " >/dev/null 2>&1 &";
        if (wm().spawn) wm().spawn(cmd.c_str());
        if (on_layout_changed) on_layout_changed();
    }

    void ensure_layouts_loaded() {
        if (!all_layouts.empty()) return;
        const char* paths[] = {"/usr/share/X11/xkb/rules/evdev.lst", "/usr/share/X11/xkb/rules/base.lst"};
        for (const char* p : paths) {
            std::ifstream f(p);
            if (!f) continue;
            bool in_layout = false;
            bool in_variant = false;
            std::string line;
            while (std::getline(f, line)) {
                std::string t = sysutil::trim(line);
                if (t.empty()) continue;
                if (t[0] == '!') {
                    in_layout = (t == "! layout");
                    in_variant = (t == "! variant");
                    continue;
                }
                if (in_layout) {
                    std::istringstream iss(t);
                    std::string code;
                    iss >> code;
                    std::string rest;
                    std::getline(iss, rest);
                    rest = sysutil::trim(rest);
                    if (!code.empty()) all_layouts.push_back({code, rest.empty() ? code : rest, {}});
                } else if (in_variant) {
                    std::istringstream iss(t);
                    std::string vname;
                    iss >> vname;
                    std::string rest;
                    std::getline(iss, rest);
                    rest = sysutil::trim(rest);
                    size_t colon = rest.find(':');
                    if (colon == std::string::npos) continue;
                    std::string lcode = sysutil::trim(rest.substr(0, colon));
                    std::string vdesc = sysutil::trim(rest.substr(colon + 1));
                    if (lcode.empty() || vname.empty()) continue;
                    for (auto& L : all_layouts) {
                        if (L.code == lcode) {
                            L.variants.push_back({vname, vdesc.empty() ? vname : vdesc});
                            break;
                        }
                    }
                }
            }
            if (!all_layouts.empty()) break;
        }
        if (all_layouts.empty()) {
            all_layouts = {
                {"us", "English (US)", {}},
                {"gb", "English (UK)", {}},
                {"de", "German", {}},
                {"fr", "French", {}},
                {"es", "Spanish", {}},
                {"it", "Italian", {}},
                {"ru", "Russian", {}},
                {"ara", "Arabic", {}},
                {"ir", "Persian", {{"pes", "Persian (ISIRI 9147)"}, {"winkeys", "Persian (Windows)"}}},
            };
        }
        expanded.assign(all_layouts.size(), false);
        touched.assign(all_layouts.size(), false);
    }

    void rebuild_filter() {
        filtered.clear();
        std::string q = sysutil::lower_str(sysutil::trim(search.text()));
        for (int i = 0; i < (int)all_layouts.size(); i++) {
            const auto& l = all_layouts[(size_t)i];
            bool match = q.empty() ||
                         sysutil::lower_str(l.code).find(q) != std::string::npos ||
                         sysutil::lower_str(l.desc).find(q) != std::string::npos;
            if (!match) {
                for (const auto& v : l.variants) {
                    if (sysutil::lower_str(v.name).find(q) != std::string::npos ||
                        sysutil::lower_str(v.desc).find(q) != std::string::npos) {
                        match = true;
                        break;
                    }
                }
            }
            if (match) filtered.push_back(i);
        }
        if (!q.empty()) {
            for (int li : filtered) {
                const auto& l = all_layouts[(size_t)li];
                bool layout_matches = sysutil::lower_str(l.code).find(q) != std::string::npos ||
                                      sysutil::lower_str(l.desc).find(q) != std::string::npos;
                if (!layout_matches) {
                    expanded[(size_t)li] = true;
                    touched[(size_t)li] = true;
                }
            }
        }
        build_rows();
        if (hover_row >= (int)rows.size()) { hover_row = -1; hover_remove = false; }
    }

    void build_rows() {
        rows.clear();
        for (int li : filtered) {
            const auto& L = all_layouts[(size_t)li];
            rows.push_back({li, -1});
            if (expanded[(size_t)li] && touched[(size_t)li] && !L.variants.empty()) {
                rows.push_back({li, -2});
                for (int vi = 0; vi < (int)L.variants.size(); vi++)
                    rows.push_back({li, vi});
            }
        }
    }

    int total_content_height() const {
        int h = 8;
        for (const auto& r : rows)
            h += (r.variant_idx == -1) ? ROW_H : VAR_ROW_H;
        return h;
    }

    int hit_row(int x, int y) const {
        if (x < 6 || x > pw - 12 || y < TOP_BAR_H || y >= ph) return -1;
        int cy = y - TOP_BAR_H + scroll_y;
        int acc = 4;
        for (int i = 0; i < (int)rows.size(); i++) {
            int rh = (rows[(size_t)i].variant_idx == -1) ? ROW_H : VAR_ROW_H;
            if (cy >= acc && cy < acc + rh) return i;
            acc += rh;
        }
        return -1;
    }

    void draw_clipped_text(cairo_t* cr, double x, double baseline, const std::string& text,
                           double max_w, double font_size, bool bold, const ui::Color& col) {
        cairo_save(cr);
        cairo_rectangle(cr, x, baseline - font_size, max_w, font_size * 1.6);
        cairo_clip(cr);

        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                               bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, font_size);
        cairo_text_extents_t te;
        cairo_text_extents(cr, text.c_str(), &te);
        std::string shown = text;
        if (te.x_advance > max_w) {
            while (!shown.empty()) {
                do { shown.pop_back(); } while (!shown.empty() && (shown.back() & 0xC0) == 0x80);
                std::string cand = shown + "\xE2\x80\xA6";
                cairo_text_extents(cr, cand.c_str(), &te);
                if (te.x_advance <= max_w) { shown = cand; break; }
            }
        }
        fw::Cairo(cr).set_color(col);
        fw::Cairo(cr).show_text(x, baseline, shown);
        cairo_restore(cr);
    }

    void draw(cairo_t* cr) {
        fw::Cairo c(cr);
        ui::set_source(cr, theme::frame_bg);
        cairo_paint(cr);

        c.fill_rect(0, 0, pw, TOP_BAR_H, theme::title_inactive);
        c.fill_rect(0, TOP_BAR_H - 1, pw, 1, theme::border_inactive);

        search.set_rect({10, 8, pw - 20, 32});
        search.draw(cr);

        cairo_save(cr);
        cairo_rectangle(cr, 0, TOP_BAR_H, pw, ph - TOP_BAR_H);
        cairo_clip(cr);

        int y = TOP_BAR_H + 4 - scroll_y;
        for (int i = 0; i < (int)rows.size(); i++) {
            const Row& r = rows[(size_t)i];
            const auto& L = all_layouts[(size_t)r.layout_idx];
            int rh = (r.variant_idx == -1) ? ROW_H : VAR_ROW_H;
            if (y + rh < TOP_BAR_H || y > ph) { y += rh; continue; }

            if (r.variant_idx == -1) {
                bool has_var = !L.variants.empty();
                bool active  = is_active_entry(L.code, "");
                bool in_sel  = is_in_cycle(L.code, "") || layout_has_selected_variant(L.code);
                if (i == hover_row || active || in_sel) {
                    c.fill_rounded_rect(8, y + 1, pw - 20, rh - 2, 5,
                                        active ? ui::Color::hex(0x263248)
                                               : (in_sel ? ui::Color::hex(0x1F2330) : theme::title_active));
                }
                if (active)
                    c.fill_rounded_rect(6, y + 4, 3, rh - 8, 1.5, theme::accent);

                const char* chev = has_var ? (expanded[(size_t)r.layout_idx] ? "\u25BE" : "\u25B8") : " ";
                c.text(16, y + 21, chev, 12.0, theme::text_inactive, true);
                c.text(32, y + 21, L.code, 11.5,
                       (active || in_sel) ? theme::accent : theme::text_inactive, true);
                c.text(80, y + 21, L.desc, 12.0, theme::text_active, false);

                if (has_var) {
                    // Variant count badge: right-aligned inside the hover indicator
                    // with equal top/bottom/right spacing = BADGE_GAP.
                    std::string badge = std::to_string(L.variants.size());
                    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
                    cairo_set_font_size(cr, 10.0);
                    cairo_font_extents_t fe;
                    cairo_font_extents(cr, &fe);
                    cairo_text_extents_t te;
                    cairo_text_extents(cr, badge.c_str(), &te);

                    int bh = (rh - 2) - 2 * BADGE_GAP;
                    int bw = std::max(bh, (int)(te.x_advance + 10.0));
                    int bx = (indicator_right() - BADGE_GAP) - bw;
                    int by = (y + 1) + BADGE_GAP;

                    c.fill_rounded_rect(bx, by, bw, bh, 4, ui::Color::hex(0x2B3345));

                    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
                    cairo_set_font_size(cr, 10.0);
                    c.set_color(theme::text_inactive);
                    double tx = bx + (bw - te.x_advance) / 2.0 - te.x_bearing;
                    double ty = by + (bh + fe.ascent - fe.descent) / 2.0;
                    c.show_text(tx, ty, badge);
                } else if (row_has_remove(i)) {
                    // Variant-less selected layout: remove button instead of badge.
                    ui::Rect rr = remove_rect_for_row(i);
                    bool hov = (i == hover_row && hover_remove);
                    c.fill_rounded_rect(rr.x, rr.y, rr.w, rr.h, 4,
                                        hov ? theme::btn_close : ui::Color::hex(0x2A2D36));
                    double cx = rr.x + rr.w / 2.0, cy = rr.y + rr.h / 2.0;
                    c.line(cx - 5, cy - 5, cx + 5, cy + 5, 1.6, theme::text_active);
                    c.line(cx + 5, cy - 5, cx - 5, cy + 5, 1.6, theme::text_active);
                }
            } else {
                const bool is_default = (r.variant_idx == -2);
                const std::string vname = is_default ? std::string() : L.variants[(size_t)r.variant_idx].name;
                const std::string vdesc = is_default ? "Default (no variant)"
                                                     : L.variants[(size_t)r.variant_idx].desc;
                bool active = is_active_entry(L.code, vname);
                bool in_sel = is_in_cycle(L.code, vname);
                if (i == hover_row || active || in_sel) {
                    c.fill_rounded_rect(28, y + 1, pw - 40, rh - 2, 4,
                                        active ? ui::Color::hex(0x263248)
                                               : (in_sel ? ui::Color::hex(0x1F2330) : theme::title_active));
                }
                if (active)
                    c.fill_rounded_rect(26, y + 4, 3, rh - 8, 1.5, theme::accent);

                double name_max_w = VAR_DESC_X - VAR_NAME_X - 8;
                draw_clipped_text(cr, VAR_NAME_X, y + 19,
                                  is_default ? "\u2014" : vname,
                                  name_max_w, 11.0, true,
                                  (active || in_sel) ? theme::accent : theme::text_inactive);

                double desc_max_w = pw - 12 - REMOVE_BTN_W - 6 - VAR_DESC_X;
                if (desc_max_w > 20)
                    draw_clipped_text(cr, VAR_DESC_X, y + 19, vdesc,
                                      desc_max_w, 11.5, false, theme::text_active);

                if (in_sel) {
                    ui::Rect rr = remove_rect_for_row(i);
                    bool hov = (i == hover_row && hover_remove);
                    c.fill_rounded_rect(rr.x, rr.y, rr.w, rr.h, 4,
                                        hov ? theme::btn_close : ui::Color::hex(0x2A2D36));
                    double cx = rr.x + rr.w / 2.0, cy = rr.y + rr.h / 2.0;
                    c.line(cx - 5, cy - 5, cx + 5, cy + 5, 1.6, theme::text_active);
                    c.line(cx + 5, cy - 5, cx - 5, cy + 5, 1.6, theme::text_active);
                }
            }
            y += rh;
        }

        int list_h = ph - TOP_BAR_H;
        int total_h = total_content_height();
        if (total_h > list_h) {
            double thumb_h = std::max(22.0, list_h * ((double)list_h / total_h));
            double thumb_y = TOP_BAR_H + (list_h - thumb_h) * ((double)scroll_y / (total_h - list_h));
            c.fill_rounded_rect(pw - 6, thumb_y + 2, 4, thumb_h - 4, 2, theme::btn_neutral);
        }
        cairo_restore(cr);
    }
};