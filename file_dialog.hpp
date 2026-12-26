// file_dialog.hpp - Explorer-inspired native X11 chooser for Settings and XDG FileChooser.
// The owner routes its X events and scan_fd() readiness through the existing poll() loop.
#pragma once

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/Xutil.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <functional>
#include <fstream>
#include <fnmatch.h>
#include <limits.h>
#include <map>
#include <set>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include "theme.hpp"
#include "framework.hpp"
#include "language.hpp"

namespace xlight::files {

enum class DialogMode { OpenFile, OpenFiles, SaveFile, SelectFolder };
enum class ViewMode { List, Grid };
enum class SortMode { Name, Size, Modified };
struct FileFilter {
    std::string label;
    std::vector<std::string> extensions; // Include the leading dot, e.g. .png or .tar.gz.
    std::vector<std::string> mime_types; // Common MIME types are matched using the extension map below.
    std::vector<std::string> globs;      // POSIX shell-style patterns supplied by portal clients.
};
struct FileDialogOptions {
    DialogMode mode = DialogMode::OpenFile;
    std::string title;
    std::string initial_directory;
    std::string suggested_name;
    std::vector<FileFilter> filters;
    size_t active_filter = 0;
    bool show_hidden = false;
    bool allow_create_folder = true;
    bool remember_recent_locations = false; // Disabled by default; no recent paths are written unless opted in.
    std::string accept_label;
};
struct DialogResult {
    bool accepted = false;
    std::vector<std::string> paths; // Canonical local filesystem paths.
    std::vector<std::string> uris;  // RFC 8089 file:// URIs, UTF-8 bytes percent-encoded.
};

class NativeFileDialog {
public:
    using Completion = std::function<void(const DialogResult&)>;

    explicit NativeFileDialog(Display* dpy, Window transient_for = None)
        : dpy_(dpy), transient_for_(transient_for) {
        path_input_.set_placeholder("Enter a folder path");
        search_input_.set_placeholder("Search this folder");
        name_input_.set_placeholder("File name");
        path_input_.on_submit = [this](const std::string& p) { navigate(p); };
        search_input_.on_change = [this](const std::string&) { rebuild_visible(); redraw(); };
        name_input_.on_submit = [this](const std::string&) { accept(); };
        path_input_.on_redraw = search_input_.on_redraw = name_input_.on_redraw = [this] { redraw(); };
    }
    ~NativeFileDialog() { close(); }
    NativeFileDialog(const NativeFileDialog&) = delete;
    NativeFileDialog& operator=(const NativeFileDialog&) = delete;

    void set_completion(Completion cb) { completion_ = std::move(cb); }
    bool is_open() const { return win_ != None; }
    Window window() const { return win_; }
    int scan_fd() const { return scan_fd_; }
    ViewMode view_mode() const { return view_mode_; }
    SortMode sort_mode() const { return sort_mode_; }
    int active_filter_index() const {
        return options_.filters.empty() || options_.active_filter >= options_.filters.size()
            ? -1 : (int)options_.active_filter;
    }
    const std::string& current_directory() const { return current_dir_; }
    const std::vector<std::string>& recent_files() const { return recent_files_; }

    bool add_bookmark(const std::string& label, const std::string& path) {
        std::string canonical = path;
        if (label.empty() || label.find_first_of("\t\r\n") != std::string::npos ||
            path.find_first_of("\t\r\n") != std::string::npos || !canonical_directory(canonical)) return false;
        auto it = std::find_if(bookmarks_.begin(), bookmarks_.end(), [&](const Place& p) { return p.path == canonical; });
        if (it == bookmarks_.end()) bookmarks_.push_back({label, canonical});
        else it->label = label;
        save_bookmarks(); rebuild_places(); redraw();
        return true;
    }

    bool show(const FileDialogOptions& options) {
        if (!dpy_) return false;
        close(false);
        options_ = options;
        if (!options_.filters.empty() && options_.active_filter >= options_.filters.size()) options_.active_filter = 0;
        selected_.clear(); entries_.clear(); visible_.clear(); scroll_row_ = 0; cursor_ = 0; place_scroll_ = 0;
        overwrite_confirm_ = false; creating_folder_ = false; status_message_.clear();
        load_bookmarks(); load_recent_locations(); load_recent_files(); rebuild_places();
        const char* home = std::getenv("HOME");
        current_dir_ = options.initial_directory.empty() ? (home ? home : "/") : options.initial_directory;
        if (!canonical_directory(current_dir_)) current_dir_ = home ? home : "/";
        if (options_.mode == DialogMode::SaveFile) {
            name_input_.set_text(options.suggested_name);
            name_input_.select_all();
        } else {
            name_input_.set_text("");
        }
        saved_name_before_folder_ = options_.mode == DialogMode::SaveFile ? options.suggested_name : std::string{};
        path_input_.set_text(current_dir_);
        search_input_.set_text("");
        view_mode_ = ViewMode::List; sort_mode_ = SortMode::Name;
        // Save dialogs open with the proposed filename focused and selected,
        // matching the expected Save As workflow.
        input_focus_ = options_.mode == DialogMode::SaveFile
            ? DialogInputFocus::Name : DialogInputFocus::List;
        path_input_.set_focused(false);
        search_input_.set_focused(false);
        name_input_.set_focused(options_.mode == DialogMode::SaveFile);
        const int sw = DisplayWidth(dpy_, DefaultScreen(dpy_));
        const int sh = DisplayHeight(dpy_, DefaultScreen(dpy_));
        width_ = std::min(920, std::max(640, sw - 80));
        height_ = std::min(650, std::max(440, sh - 80));
        x_ = std::max(0, (sw - width_) / 2);
        y_ = std::max(0, (sh - height_) / 2);
        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.background_pixel = theme::active_tokens().surface_modal.pixel();
        a.event_mask = ExposureMask | StructureNotifyMask | ButtonPressMask | ButtonReleaseMask |
                       PointerMotionMask | KeyPressMask | KeyReleaseMask | FocusChangeMask;
        win_ = XCreateWindow(dpy_, DefaultRootWindow(dpy_), x_, y_, (unsigned)width_, (unsigned)height_,
                             1, CopyFromParent, InputOutput, CopyFromParent,
                             CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
        if (!win_) return false;
        XSetWindowBorder(dpy_, win_, theme::active_tokens().border.pixel());
        XSetWindowBorderWidth(dpy_, win_, 1);
        XStoreName(dpy_, win_, options_.title.empty() ? "Xlight File Dialog" : options_.title.c_str());
        if (transient_for_) XSetTransientForHint(dpy_, win_, transient_for_);
        Atom type = XInternAtom(dpy_, "_NET_WM_WINDOW_TYPE", False);
        Atom dialog = XInternAtom(dpy_, "_NET_WM_WINDOW_TYPE_DIALOG", False);
        XChangeProperty(dpy_, win_, type, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(&dialog), 1);
        surface_ = cairo_xlib_surface_create(dpy_, win_, DefaultVisual(dpy_, DefaultScreen(dpy_)), width_, height_);
        XMapRaised(dpy_, win_);
        XSetInputFocus(dpy_, win_, RevertToParent, CurrentTime);
        XGrabKeyboard(dpy_, win_, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        XGrabPointer(dpy_, win_, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        scan_directory();
        redraw();
        return true;
    }

    void close(bool notify = false) {
        cancel_scan();
        if (surface_) { cairo_surface_destroy(surface_); surface_ = nullptr; }
        if (win_) {
            XUngrabKeyboard(dpy_, CurrentTime); XUngrabPointer(dpy_, CurrentTime);
            XDestroyWindow(dpy_, win_); win_ = None;
        }
        if (notify && completion_) completion_(DialogResult{});
    }

    // Add this fd to the event loop's pollfd list with POLLIN|POLLHUP.
    // Call dispatch_scan() when it becomes ready. No directory traversal runs in the UI thread.
    void dispatch_scan() {
        if (scan_fd_ < 0) return;
        unsigned char buf[16384];
        for (;;) {
            ssize_t n = read(scan_fd_, buf, sizeof(buf));
            if (n > 0) rx_.insert(rx_.end(), buf, buf + n);
            else if (n < 0 && errno == EINTR) continue;
            else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
            else { scan_eof_ = true; break; }
        }
        parse_scan_records();
        if (scan_eof_) {
            close_scan_fd();
            if (scan_pid_ > 0) { int st = 0; while (waitpid(scan_pid_, &st, 0) < 0 && errno == EINTR) {} scan_pid_ = -1; }
            scanning_ = false;
            if (entries_.empty() && status_message_.empty()) status_message_ = tr("This folder is empty.");
            rebuild_visible(); redraw();
        } else redraw();
    }

    bool handle_xevent(XEvent& ev) {
        if (!win_) return false;
        if (ev.xany.window != win_ && ev.type != SelectionRequest && ev.type != SelectionNotify && ev.type != SelectionClear)
            return false;
        if (ev.type == Expose) { redraw(); return true; }
        if (ev.type == ConfigureNotify) {
            width_ = ev.xconfigure.width; height_ = ev.xconfigure.height;
            if (surface_) cairo_surface_destroy(surface_);
            surface_ = cairo_xlib_surface_create(dpy_, win_, DefaultVisual(dpy_, DefaultScreen(dpy_)), width_, height_);
            layout_inputs(); redraw(); return true;
        }
        if (ev.type == SelectionRequest || ev.type == SelectionNotify || ev.type == SelectionClear) {
            if (path_input_.handle_xevent(dpy_, win_, ev) || search_input_.handle_xevent(dpy_, win_, ev) ||
                name_input_.handle_xevent(dpy_, win_, ev)) { redraw(); return true; }
        }
        if (ev.type == KeyPress) return handle_key(ev.xkey);
        if (ev.type == ButtonPress) return handle_button(ev.xbutton);
        if (ev.type == MotionNotify || ev.type == ButtonRelease) {
            if (path_input_.handle_xevent(dpy_, win_, ev) || search_input_.handle_xevent(dpy_, win_, ev) ||
                name_input_.handle_xevent(dpy_, win_, ev)) { redraw(); return true; }
            return true;
        }
        return false;
    }

    void redraw() {
        if (!win_ || !surface_) return;
        cairo_t* cr = cairo_create(surface_);
        fw::Cairo c(cr);
        const auto& t = theme::active_tokens();

        // Window shell: use the same layered surfaces, separators, and compact
        // toolbar rhythm as file_explorer.hpp rather than a generic modal sheet.
        c.fill_rect(0, 0, width_, height_, t.surface_modal);
        c.fill_rect(0, 0, width_, 54, t.surface_elevated);
        c.line(0, 53.5, width_, 53.5, 1.0, t.divider);
        c.fill_rounded_rect(16, 13, 30, 28, t.radius_small, t.accent);
        c.text_centered({16, 13, 30, 28}, "▰", 15 * t.text_scale, t.on_accent, true);

        const std::string title = options_.title.empty()
            ? (options_.mode == DialogMode::SaveFile ? tr("Save file") :
               options_.mode == DialogMode::SelectFolder ? tr("Select a folder") : tr("Open file"))
            : display_safe(options_.title);
        c.text(58, 27, title, 14.5 * t.text_scale, t.text_primary, true);
        const std::string subtitle = options_.mode == DialogMode::SaveFile
            ? tr("Choose a destination and enter a file name")
            : options_.mode == DialogMode::SelectFolder
                ? tr("Choose the folder to use") : tr("Choose one or more files");
        c.text(58, 43, subtitle, 9.0 * t.text_scale, t.text_muted);
        c.text(width_ - 108, 32, tr("Esc  Cancel"), 9.5 * t.text_scale, t.text_muted);

        layout_inputs();
        // Navigation controls (up, home, refresh) and editable location.
        draw_button(c, r_up_.x, r_up_.y, r_up_.w, r_up_.h, "↑", false);
        draw_button(c, r_home_.x, r_home_.y, r_home_.w, r_home_.h, "⌂", false);
        draw_button(c, r_refresh_.x, r_refresh_.y, r_refresh_.w, r_refresh_.h, "↻", false);

        path_input_.bg_color = t.input_bg; path_input_.border_color = t.border;
        path_input_.focus_border_color = t.border_focus; path_input_.text_color = t.text_primary;
        path_input_.placeholder_color = t.text_muted; path_input_.selection_color = t.accent;
        path_input_.caret_color = t.accent; path_input_.draw(cr);
        search_input_.bg_color = t.input_bg; search_input_.border_color = t.border;
        search_input_.focus_border_color = t.border_focus; search_input_.text_color = t.text_primary;
        search_input_.placeholder_color = t.text_muted; search_input_.selection_color = t.accent;
        search_input_.caret_color = t.accent; search_input_.draw(cr);

        // Places sidebar mirrors Explorer's subdued, grouped navigation pane.
        const int footer_top = height_ - 92;
        const ui::Rect side{0, 144, 168, footer_top - 144};
        c.fill_rect(side.x, side.y, side.w, side.h, t.surface_base);
        c.line(side.w - 0.5, side.y, side.w - 0.5, side.y + side.h, 1.0, t.divider);
        c.text(16, 164, tr("PLACES"), 8.5 * t.text_scale, t.text_muted, true);
        const int place_rows = std::max(1, (side.h - 36) / 32);
        place_scroll_ = std::min(place_scroll_, places_.size() > (size_t)place_rows ? places_.size() - (size_t)place_rows : 0);
        for (int i = 0; i < place_rows; ++i) {
            const size_t idx = place_scroll_ + (size_t)i;
            if (idx >= places_.size()) break;
            draw_place(c, places_[idx].label, (int)idx, 194 + i * 32);
        }

        // Main view header and filter selector.
        const int list_left = 176;
        const int list_top = 174;
        const int list_bottom = footer_top;
        c.fill_rect(list_left, 144, width_ - list_left, 30, t.surface_elevated);
        c.text(196, 164, tr("Name"), 9.2 * t.text_scale, t.text_muted, true);
        if (view_mode_ == ViewMode::List) {
            c.text(width_ - 324, 164, tr("Type"), 9.2 * t.text_scale, t.text_muted, true);
            c.text(width_ - 235, 164, tr("Size"), 9.2 * t.text_scale, t.text_muted, true);
            c.text(width_ - 145, 164, tr("Modified"), 9.2 * t.text_scale, t.text_muted, true);
        }
        if (!options_.filters.empty()) {
            const bool all_files = options_.active_filter >= options_.filters.size();
            const auto& filter = options_.filters[all_files ? 0 : options_.active_filter];
            const std::string label = all_files ? tr("All files") :
                (filter.label.empty() ? tr("Files") : display_safe(filter.label));
            c.fill_rounded_rect(r_filter_.x, r_filter_.y, r_filter_.w, r_filter_.h, t.radius_small, t.surface_hover);
            c.text(r_filter_.x + 10, r_filter_.y + 18, label, 8.8 * t.text_scale, t.text_secondary);
            c.text(r_filter_.x + r_filter_.w - 15, r_filter_.y + 18, "▾", 9.0 * t.text_scale, t.text_muted);
        }
        c.fill_rect(list_left, list_top, width_ - list_left, list_bottom - list_top, t.surface_base);

        if (view_mode_ == ViewMode::List) {
            const int row_h = 36;
            const int rows = std::max(1, (list_bottom - list_top) / row_h);
            for (int r = 0; r < rows; ++r) {
                const size_t idx = scroll_row_ + (size_t)r;
                if (idx >= visible_.size()) break;
                const Entry& e = entries_[visible_[idx]];
                const int yy = list_top + r * row_h;
                if (selected_.count(e.name))
                    c.fill_rounded_rect(182, yy + 2, width_ - 196, row_h - 4, t.radius_small, t.surface_selected);

                const char* glyph = e.directory ? (e.symlink ? "↗▰" : "▰") : (e.symlink ? "↗" : "◻");
                c.text(192, yy + 24, glyph, 13.5 * t.text_scale, e.directory ? t.accent : t.text_secondary, true);
                const int name_max = std::max(10, std::min(44, (width_ - 550) / 7));
                const std::string safe_name = shorten_label(display_safe(e.name), name_max);
                c.set_color(t.text_primary);
                c.show_text_raw(218, yy + 23, safe_name);
                if (!e.directory) {
                    c.text(width_ - 324, yy + 23, file_type(e.name), 8.8 * t.text_scale, t.text_muted);
                    c.text(width_ - 235, yy + 23, format_size(e.size), 8.8 * t.text_scale, t.text_muted);
                } else {
                    c.text(width_ - 324, yy + 23, tr("Folder"), 8.8 * t.text_scale, t.text_muted);
                }
                c.text(width_ - 145, yy + 23, format_modified(e.modified), 8.5 * t.text_scale, t.text_muted);
                c.line(184, yy + row_h - 0.5, width_ - 14, yy + row_h - 0.5, 1.0, t.divider);
            }
        } else {
            const int cell_w = 142, cell_h = 104;
            const int cols = std::max(1, (width_ - 190) / cell_w);
            const int rows = std::max(1, (list_bottom - list_top) / cell_h);
            for (int r = 0; r < rows; ++r) for (int col = 0; col < cols; ++col) {
                const size_t idx = scroll_row_ + (size_t)(r * cols + col);
                if (idx >= visible_.size()) continue;
                const Entry& e = entries_[visible_[idx]];
                const int x = 182 + col * cell_w, y = list_top + r * cell_h;
                if (selected_.count(e.name))
                    c.fill_rounded_rect(x + 3, y + 3, cell_w - 8, cell_h - 8, t.radius_medium, t.surface_selected);
                c.fill_rounded_rect(x + 42, y + 10, 48, 48, t.radius_medium, e.directory ? t.surface_selected : t.surface_elevated);
                c.text_centered({x + 42, y + 10, 48, 48}, e.directory ? "▰" : "◻",
                                25 * t.text_scale, e.directory ? t.accent : t.text_secondary, true);
                const std::string label = shorten_label(display_safe(e.name), 20);
                c.text_centered({x + 6, y + 60, cell_w - 18, 30}, label, 9.2 * t.text_scale, t.text_primary);
                c.text_centered({x + 6, y + 82, cell_w - 18, 14}, e.directory ? tr("Folder") : format_size(e.size),
                                8.0 * t.text_scale, t.text_muted);
            }
        }

        if (scanning_) {
            c.text(194, list_bottom - 14, tr("Loading folder…"), 9.8 * t.text_scale, t.text_muted);
        } else if (visible_.empty()) {
            const std::string empty = status_message_.empty() ? tr("No matching files in this folder.") : status_message_;
            c.text(194, list_top + 30, empty, 10.2 * t.text_scale, status_message_.empty() ? t.text_muted : t.error);
        }

        // Bottom command strip: filename (when saving), current selection/status,
        // Explorer-style view controls, and a consistent action area.
        c.fill_rect(0, footer_top, width_, height_ - footer_top, t.surface_elevated);
        c.line(0, footer_top + 0.5, width_, footer_top + 0.5, 1.0, t.divider);
        if (options_.mode == DialogMode::SaveFile || creating_folder_) {
            c.text(18, footer_top + 24, creating_folder_ ? tr("New folder") : tr("File name"),
                   9.5 * t.text_scale, t.text_secondary, true);
            name_input_.bg_color = t.input_bg; name_input_.border_color = t.border;
            name_input_.focus_border_color = t.border_focus; name_input_.text_color = t.text_primary;
            name_input_.placeholder_color = t.text_muted; name_input_.selection_color = t.accent;
            name_input_.caret_color = t.accent; name_input_.draw(cr);
        } else {
            std::string status = std::to_string(visible_.size()) + " " + tr("items");
            if (!selected_.empty()) status += "  ·  " + std::to_string(selected_.size()) + " " + tr("selected");
            if (!status_message_.empty() && !scanning_) status = status_message_;
            c.text(18, footer_top + 24, status, 9.5 * t.text_scale, t.text_secondary);
        }

        const int action_y = height_ - 43;
        if (options_.allow_create_folder)
            draw_button(c, 14, action_y, 116, 30, creating_folder_ ? tr("Create folder") : tr("New folder"), false);
        draw_button(c, 140, action_y, 76, 30, options_.show_hidden ? tr("Hidden ✓") : tr("Hidden"), false);
        draw_button(c, 224, action_y, 78, 30, view_mode_ == ViewMode::List ? tr("List") : tr("Grid"), false);
        draw_button(c, 310, action_y, 82, 30, sort_mode_ == SortMode::Name ? tr("Name ↓") :
                    sort_mode_ == SortMode::Size ? tr("Size ↓") : tr("Date ↓"), false);
        draw_button(c, width_ - 246, action_y, 98, 30, tr("Cancel"), false);
        std::string accept_label = options_.accept_label;
        if (accept_label.empty()) accept_label = creating_folder_ ? tr("Create") :
            options_.mode == DialogMode::SaveFile ? tr("Save") :
            options_.mode == DialogMode::SelectFolder ? tr("Select folder") : tr("Open");
        draw_button(c, width_ - 138, action_y, 122, 30, accept_label, true);

        if (overwrite_confirm_) {
            c.fill_rect(0, 0, width_, height_, t.overlay_backdrop);
            const ui::Rect card{width_ / 2 - 190, height_ / 2 - 76, 380, 152};
            c.fill_rounded_rect(card.x, card.y, card.w, card.h, t.radius_large, t.surface_modal);
            c.text(card.x + 20, card.y + 34, tr("Replace existing file?"), 14, t.text_primary, true);
            c.text(card.x + 20, card.y + 62, tr("A file with this name already exists."), 10.5, t.text_secondary);
            draw_button(c, card.x + 40, card.y + 96, 130, 34, tr("Cancel"), false);
            draw_button(c, card.x + 210, card.y + 96, 130, 34, tr("Replace"), true);
        }
        cairo_surface_flush(surface_);
        cairo_destroy(cr);
        XFlush(dpy_);
    }

private:
    struct Entry { std::string name; bool directory = false; bool symlink = false; uint64_t size = 0; int64_t modified = 0; };
    struct Place { std::string label, path; };
    enum class DialogInputFocus { List, Path, Search, Name };
    struct __attribute__((packed)) WireHeader { uint32_t length; uint8_t kind; uint64_t size; int64_t modified; };
    Display* dpy_ = nullptr;
    Window transient_for_ = None, win_ = None;
    cairo_surface_t* surface_ = nullptr;
    int x_ = 0, y_ = 0, width_ = 800, height_ = 560;
    FileDialogOptions options_;
    Completion completion_;
    std::string current_dir_, status_message_;
    std::vector<Entry> entries_;
    std::vector<size_t> visible_;
    std::vector<Place> bookmarks_, places_;
    std::vector<std::string> recent_locations_;
    std::vector<std::string> recent_files_;
    std::set<std::string> selected_;
    size_t scroll_row_ = 0;
    size_t place_scroll_ = 0;
    ViewMode view_mode_ = ViewMode::List;
    SortMode sort_mode_ = SortMode::Name;
    bool scanning_ = false, scan_eof_ = false, overwrite_confirm_ = false, creating_folder_ = false;
    std::string saved_name_before_folder_;
    int scan_fd_ = -1;
    pid_t scan_pid_ = -1;
    std::vector<unsigned char> rx_;
    DialogInputFocus input_focus_ = DialogInputFocus::Search;
    fw::InputBox path_input_, search_input_, name_input_;
    ui::Rect r_up_{}, r_home_{}, r_refresh_{}, r_filter_{};

    static std::string tr(const std::string& source) { return lang::translate(source); }
    static std::string lower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    }
    static std::string display_safe(const std::string& s) {
        std::string out; out.reserve(s.size());
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = (unsigned char)s[i];
            if (c < 0x80) {
                out.push_back((c == '\n' || c == '\r' || c == '\t' || c < 0x20 || c == 0x7f) ? ' ' : (char)c);
                ++i; continue;
            }
            size_t count = c >= 0xF0 && c <= 0xF4 ? 4 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xC2 && c <= 0xDF ? 2 : 0;
            bool valid = count && i + count <= s.size();
            if (valid) {
                for (size_t j = 1; j < count; ++j) if (((unsigned char)s[i + j] & 0xC0) != 0x80) valid = false;
                if (count == 3 && c == 0xE0 && (unsigned char)s[i + 1] < 0xA0) valid = false;
                if (count == 3 && c == 0xED && (unsigned char)s[i + 1] >= 0xA0) valid = false;
                if (count == 4 && c == 0xF0 && (unsigned char)s[i + 1] < 0x90) valid = false;
                if (count == 4 && c == 0xF4 && (unsigned char)s[i + 1] >= 0x90) valid = false;
            }
            if (!valid) { out += "\xEF\xBF\xBD"; ++i; }
            else { out.append(s, i, count); i += count; }
        }
        return out;
    }
    static std::string format_size(uint64_t n) {
        const char* units[] = {"B", "KB", "MB", "GB", "TB"};
        double value = (double)n; int u = 0;
        while (value >= 1024.0 && u < 4) { value /= 1024.0; ++u; }
        char b[48]; std::snprintf(b, sizeof(b), u ? "%.1f %s" : "%.0f %s", value, units[u]); return b;
    }
    static bool write_all(int fd, const void* p, size_t n) {
        const unsigned char* b = static_cast<const unsigned char*>(p);
        while (n) { ssize_t w = write(fd, b, n); if (w < 0 && errno == EINTR) continue; if (w <= 0) return false; b += w; n -= (size_t)w; }
        return true;
    }
    static void child_scan(int fd, const std::string& path) {
        DIR* dir = opendir(path.c_str());
        if (!dir) {
            const char* msg = "This folder cannot be opened. Check its permissions.";
            WireHeader h{(uint32_t)std::strlen(msg), 255, 0, 0};
            write_all(fd, &h, sizeof(h)); write_all(fd, msg, h.length);
            WireHeader end{0, 0, 0, 0}; write_all(fd, &end, sizeof(end)); ::close(fd); _exit(2);
        }
        int dfd = dirfd(dir);
        while (dirent* ent = readdir(dir)) {
            const char* name = ent->d_name;
            if (!name || !std::strcmp(name, ".") || !std::strcmp(name, "..")) continue;
            struct stat st{};
            if (fstatat(dfd, name, &st, 0) != 0) continue;
            struct stat lst{};
            const bool is_link = fstatat(dfd, name, &lst, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(lst.st_mode);
            const bool is_dir = S_ISDIR(st.st_mode);
            const uint8_t kind = (uint8_t)((is_dir ? 1 : 0) | (is_link ? 2 : 0));
            WireHeader h{(uint32_t)std::strlen(name), kind,
                         (uint64_t)std::max<off_t>(0, st.st_size), (int64_t)st.st_mtime};
            if (!write_all(fd, &h, sizeof(h)) || !write_all(fd, name, h.length)) break;
        }
        WireHeader end{0, 0, 0, 0}; write_all(fd, &end, sizeof(end));
        closedir(dir); ::close(fd); _exit(0);
    }
    void scan_directory() {
        cancel_scan(); entries_.clear(); visible_.clear(); selected_.clear(); rx_.clear();
        status_message_.clear(); scan_eof_ = false; scanning_ = true;
        int fds[2];
        if (pipe(fds) != 0) { scanning_ = false; status_message_ = tr("Could not start folder scan."); return; }
        pid_t pid = fork();
        if (pid == 0) { ::close(fds[0]); child_scan(fds[1], current_dir_); }
        ::close(fds[1]);
        if (pid < 0) { ::close(fds[0]); scanning_ = false; status_message_ = tr("Could not start folder scan."); return; }
        scan_pid_ = pid; scan_fd_ = fds[0];
        int flags = fcntl(scan_fd_, F_GETFL, 0);
        if (flags >= 0) fcntl(scan_fd_, F_SETFL, flags | O_NONBLOCK);
    }
    void cancel_scan() {
        if (scan_fd_ >= 0) close_scan_fd();
        if (scan_pid_ > 0) {
            kill(scan_pid_, SIGTERM);
            int st = 0; pid_t waited = 0;
            for (int i = 0; i < 10 && waited == 0; ++i) { waited = waitpid(scan_pid_, &st, WNOHANG); if (waited == 0) usleep(10000); }
            if (waited == 0) { kill(scan_pid_, SIGKILL); while (waitpid(scan_pid_, &st, 0) < 0 && errno == EINTR) {} }
            scan_pid_ = -1;
        }
        scanning_ = false; scan_eof_ = false; rx_.clear();
    }
    void close_scan_fd() { if (scan_fd_ >= 0) ::close(scan_fd_); scan_fd_ = -1; }
    void parse_scan_records() {
        size_t pos = 0;
        while (rx_.size() - pos >= sizeof(WireHeader)) {
            WireHeader h{}; std::memcpy(&h, rx_.data() + pos, sizeof(h));
            if (h.length > 4096) { status_message_ = tr("The folder returned an invalid file name."); scan_eof_ = true; break; }
            if (rx_.size() - pos < sizeof(h) + h.length) break;
            pos += sizeof(h);
            if (h.length == 0) { scan_eof_ = true; break; }
            if (h.kind == 255) { status_message_ = tr("This folder cannot be opened. Check its permissions."); pos += h.length; continue; }
            Entry e; e.name.assign(reinterpret_cast<const char*>(rx_.data() + pos), h.length);
            e.directory = (h.kind & 1) != 0; e.symlink = (h.kind & 2) != 0;
            e.size = h.size; e.modified = h.modified;
            entries_.push_back(std::move(e));
            pos += h.length;
        }
        if (pos) rx_.erase(rx_.begin(), rx_.begin() + (long)pos);
        if (scan_eof_) sort_entries();
    }
    bool canonical_directory(std::string& p) const {
        char resolved[PATH_MAX];
        if (!realpath(p.c_str(), resolved)) return false;
        struct stat st{}; if (stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode) || access(resolved, R_OK | X_OK) != 0) return false;
        p = resolved; return true;
    }
    bool matches_filter(const Entry& e) const {
        if (e.directory) return true;
        if (options_.filters.empty() || options_.active_filter >= options_.filters.size()) return true;
        const auto& filter = options_.filters[options_.active_filter];
        if (filter.extensions.empty() && filter.mime_types.empty() && filter.globs.empty()) return true;
        const std::string name = lower(e.name);
        for (const auto& glob : filter.globs) {
            const std::string pattern = lower(glob);
            if (!pattern.empty() && fnmatch(pattern.c_str(), name.c_str(), 0) == 0) return true;
        }
        for (const auto& ext : filter.extensions) {
            const std::string x = lower(ext);
            if (!x.empty() && name.size() >= x.size() && name.compare(name.size() - x.size(), x.size(), x) == 0) return true;
        }
        const std::string ext = [&] { auto p = name.find_last_of('.'); return p == std::string::npos ? std::string{} : name.substr(p); }();
        static const std::map<std::string, std::string> mimes = {
            {".png","image/png"},{".jpg","image/jpeg"},{".jpeg","image/jpeg"},{".gif","image/gif"},
            {".svg","image/svg+xml"},{".webp","image/webp"},{".pdf","application/pdf"},
            {".txt","text/plain"},{".md","text/markdown"},{".html","text/html"},{".htm","text/html"},
            {".json","application/json"},{".zip","application/zip"},{".tar","application/x-tar"},
            {".gz","application/gzip"},{".mp3","audio/mpeg"},{".wav","audio/wav"},
            {".mp4","video/mp4"},{".mkv","video/x-matroska"}
        };
        auto mi = mimes.find(ext);
        if (mi != mimes.end()) {
            for (const auto& wanted : filter.mime_types) {
                if (wanted == mi->second) return true;
                const size_t slash = wanted.find('/');
                if (slash != std::string::npos && wanted.size() == slash + 2 && wanted.back() == '*' &&
                    mi->second.compare(0, slash + 1, wanted, 0, slash + 1) == 0) return true;
            }
        }
        return false;
    }
    void rebuild_visible() {
        visible_.clear();
        const std::string query = lower(search_input_.text());
        for (size_t i = 0; i < entries_.size(); ++i) {
            const auto& e = entries_[i];
            if (!options_.show_hidden && !e.name.empty() && e.name[0] == '.') continue;
            if (options_.mode == DialogMode::SelectFolder && !e.directory) continue;
            if (!matches_filter(e)) continue;
            if (!query.empty() && lower(e.name).find(query) == std::string::npos) continue;
            visible_.push_back(i);
        }
        scroll_row_ = std::min(scroll_row_, visible_.empty() ? size_t(0) : visible_.size() - 1);
        if (visible_.empty()) cursor_ = 0;
        else if (cursor_ >= visible_.size()) cursor_ = visible_.size() - 1;
    }
    void navigate(const std::string& p) {
        std::string next = p.empty() ? current_dir_ : p;
        if (!canonical_directory(next)) { status_message_ = tr("This location cannot be opened. Check the path and permissions."); redraw(); return; }
        current_dir_ = next; path_input_.set_text(current_dir_); search_input_.set_text("");
        scroll_row_ = 0; cursor_ = 0; record_recent_location(current_dir_);
        scan_directory(); redraw();
    }
    void layout_inputs() {
        r_up_ = {180, 64, 30, 34};
        r_home_ = {216, 64, 30, 34};
        r_refresh_ = {252, 64, 30, 34};
        path_input_.set_rect({290, 66, width_ - 310, 32});
        search_input_.set_rect({184, 108, width_ - (options_.filters.empty() ? 206 : 404), 28});
        r_filter_ = options_.filters.empty() ? ui::Rect{} : ui::Rect{width_ - 198, 108, 184, 28};
        name_input_.set_rect({104, height_ - 84, width_ - 380, 28});
    }
    static std::string shorten_label(const std::string& value, size_t max_chars) {
        if (value.size() <= max_chars) return value;
        if (max_chars <= 1) return "…";
        return value.substr(0, max_chars - 1) + "…";
    }
    static std::string file_type(const std::string& name) {
        const size_t dot = name.find_last_of('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= name.size()) return tr("File");
        std::string ext = name.substr(dot + 1);
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return (char)std::toupper(ch); });
        return ext;
    }
    static std::string format_modified(int64_t epoch) {
        if (epoch <= 0) return "—";
        const std::time_t value = (std::time_t)epoch;
        std::tm tmv{};
        if (!localtime_r(&value, &tmv)) return "—";
        char buf[32]{};
        if (!std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmv)) return "—";
        return buf;
    }
    void draw_place(fw::Cairo& c, const std::string& label, int index, int y) {
        const auto& t = theme::active_tokens();
        const ui::Rect r{8, y - 22, 150, 30};
        const bool selected = index >= 0 && (size_t)index < places_.size() && places_[(size_t)index].path == current_dir_;
        c.fill_rounded_rect(r.x, r.y, r.w, r.h, t.radius_small, selected ? t.surface_selected : t.surface_base);
        c.text(r.x + 12, y, label, 9.5 * t.text_scale, selected ? t.text_primary : t.text_secondary);
    }
    void draw_button(fw::Cairo& c, int x, int y, int w, int h, const std::string& label, bool primary) {
        const auto& t = theme::active_tokens();
        c.fill_rounded_rect(x, y, w, h, t.radius_medium, primary ? t.accent : t.surface_hover);
        c.text_centered({x, y, w, h}, label, 10.5 * t.text_scale, primary ? t.on_accent : t.text_primary, true);
    }
    bool handle_key(XKeyEvent& key_event) {
        KeySym key = NoSymbol; char text[64]{};
        int n = XLookupString(&key_event, text, sizeof(text), &key, nullptr);
        if (key == XK_Escape) {
            if (overwrite_confirm_) { overwrite_confirm_ = false; redraw(); }
            else if (creating_folder_) { creating_folder_ = false; name_input_.set_text(saved_name_before_folder_); input_focus_ = DialogInputFocus::List; name_input_.set_focused(false); redraw(); }
            else close(true);
            return true;
        }
        if ((key_event.state & ControlMask) && (key == XK_l || key == XK_L)) {
            input_focus_ = DialogInputFocus::Path; path_input_.set_focused(true); search_input_.set_focused(false); name_input_.set_focused(false); redraw(); return true;
        }
        if ((key_event.state & ControlMask) && (key == XK_f || key == XK_F)) {
            input_focus_ = DialogInputFocus::Search; search_input_.set_focused(true); path_input_.set_focused(false); name_input_.set_focused(false); redraw(); return true;
        }
        if (key == XK_BackSpace && input_focus_ != DialogInputFocus::Path && search_input_.text().empty()) {
            const size_t slash = current_dir_.find_last_of('/');
            if (slash != std::string::npos) navigate(slash == 0 ? "/" : current_dir_.substr(0, slash));
            return true;
        }
        if (input_focus_ != DialogInputFocus::List) {
            fw::InputBox* active = input_focus_ == DialogInputFocus::Path ? &path_input_ :
                                   input_focus_ == DialogInputFocus::Name ? &name_input_ : &search_input_;
            XEvent wrapped{}; wrapped.xkey = key_event;
            if (active->handle_xevent(dpy_, win_, wrapped)) { redraw(); return true; }
        }
        if (key == XK_Up && !visible_.empty()) {
            const size_t step = view_mode_ == ViewMode::Grid ? grid_columns() : 1;
            cursor_ = cursor_ > step ? cursor_ - step : 0; ensure_cursor_visible(); redraw(); return true;
        }
        if (key == XK_Down && !visible_.empty()) {
            const size_t step = view_mode_ == ViewMode::Grid ? grid_columns() : 1;
            cursor_ = std::min(cursor_ + step, visible_.size() - 1); ensure_cursor_visible(); redraw(); return true;
        }
        if (view_mode_ == ViewMode::Grid && (key == XK_Left || key == XK_Right) && !visible_.empty()) {
            if (key == XK_Left && cursor_ > 0) --cursor_;
            if (key == XK_Right) cursor_ = std::min(cursor_ + 1, visible_.size() - 1);
            ensure_cursor_visible(); redraw(); return true;
        }
        if (key == XK_Return || key == XK_KP_Enter) {
            if (creating_folder_) create_folder();
            else if (cursor_ < visible_.size() && input_focus_ == DialogInputFocus::List) activate_entry(visible_[cursor_]);
            else accept();
            return true;
        }
        if (key == XK_Tab) {
            input_focus_ = input_focus_ == DialogInputFocus::List ? DialogInputFocus::Path :
                           input_focus_ == DialogInputFocus::Path ? DialogInputFocus::Search :
                           input_focus_ == DialogInputFocus::Search && (options_.mode == DialogMode::SaveFile || creating_folder_) ? DialogInputFocus::Name : DialogInputFocus::List;
            path_input_.set_focused(input_focus_ == DialogInputFocus::Path);
            search_input_.set_focused(input_focus_ == DialogInputFocus::Search);
            name_input_.set_focused(input_focus_ == DialogInputFocus::Name);
            redraw(); return true;
        }
        (void)n;
        return true;
    }
    bool handle_button(XButtonEvent& b) {
        if (overwrite_confirm_) {
            const int cx = width_ / 2 - 190, cy = height_ / 2 - 76;
            if (b.x >= cx + 210 && b.x <= cx + 340 && b.y >= cy + 96 && b.y <= cy + 130) finish_accept();
            else if (b.x >= cx + 40 && b.x <= cx + 170 && b.y >= cy + 96 && b.y <= cy + 130) overwrite_confirm_ = false;
            redraw(); return true;
        }
        layout_inputs();
        if (b.button == Button1 && r_up_.contains(b.x, b.y)) {
            const size_t slash = current_dir_.find_last_of('/');
            navigate(slash == std::string::npos || slash == 0 ? "/" : current_dir_.substr(0, slash));
            return true;
        }
        if (b.button == Button1 && r_home_.contains(b.x, b.y)) {
            const char* home = std::getenv("HOME");
            navigate(home && *home ? home : "/");
            return true;
        }
        if (b.button == Button1 && r_refresh_.contains(b.x, b.y)) {
            scan_directory(); redraw(); return true;
        }
        if (b.button == Button1 && !r_filter_.empty() && r_filter_.contains(b.x, b.y) && !options_.filters.empty()) {
            options_.active_filter = (options_.active_filter + 1) % (options_.filters.size() + 1);
            rebuild_visible(); redraw(); return true;
        }
        XEvent wrapped{}; wrapped.xbutton = b;
        if (path_input_.rect().contains(b.x, b.y)) { input_focus_ = DialogInputFocus::Path; path_input_.set_focused(true); search_input_.set_focused(false); name_input_.set_focused(false); }
        else if (search_input_.rect().contains(b.x, b.y)) { input_focus_ = DialogInputFocus::Search; path_input_.set_focused(false); search_input_.set_focused(true); name_input_.set_focused(false); }
        else if ((options_.mode == DialogMode::SaveFile || creating_folder_) && name_input_.rect().contains(b.x, b.y)) { input_focus_ = DialogInputFocus::Name; path_input_.set_focused(false); search_input_.set_focused(false); name_input_.set_focused(true); }
        else { input_focus_ = DialogInputFocus::List; path_input_.set_focused(false); search_input_.set_focused(false); name_input_.set_focused(false); }
        if (path_input_.handle_xevent(dpy_, win_, wrapped) ||
            search_input_.handle_xevent(dpy_, win_, wrapped) ||
            name_input_.handle_xevent(dpy_, win_, wrapped)) { redraw(); return true; }
        if (b.button == Button4 || b.button == Button5) {
            if (b.x < 164) {
                if (b.button == Button4) place_scroll_ = place_scroll_ > 1 ? place_scroll_ - 1 : 0;
                else place_scroll_ = std::min(place_scroll_ + 1, places_.size() > 0 ? places_.size() - 1 : 0);
            } else if (view_mode_ == ViewMode::List) {
                if (b.button == Button4) scroll_row_ = scroll_row_ > 3 ? scroll_row_ - 3 : 0;
                else scroll_row_ = std::min(scroll_row_ + 3, visible_.size() > 0 ? visible_.size() - 1 : 0);
            } else {
                const size_t step = grid_columns() * 2;
                if (b.button == Button4) scroll_row_ = scroll_row_ > step ? scroll_row_ - step : 0;
                else scroll_row_ = std::min(scroll_row_ + step, visible_.size() > 0 ? visible_.size() - 1 : 0);
            }
            redraw(); return true;
        }
        if (b.y >= height_ - 48) {
            if (b.x >= width_ - 246 && b.x < width_ - 146) {
                if (creating_folder_) { creating_folder_ = false; name_input_.set_text(saved_name_before_folder_); input_focus_ = DialogInputFocus::List; name_input_.set_focused(false); redraw(); }
                else close(true);
                return true;
            }
            if (b.x >= width_ - 138) { if (creating_folder_) create_folder(); else accept(); return true; }
            if (b.x >= 14 && b.x < 132 && options_.allow_create_folder) {
                saved_name_before_folder_ = options_.mode == DialogMode::SaveFile ? name_input_.text() : std::string{};
                creating_folder_ = true; name_input_.set_text(""); input_focus_ = DialogInputFocus::Name;
                path_input_.set_focused(false); search_input_.set_focused(false); name_input_.set_focused(true); redraw(); return true;
            }
            if (b.x >= 140 && b.x < 216) { options_.show_hidden = !options_.show_hidden; rebuild_visible(); redraw(); return true; }
            if (b.x >= 224 && b.x < 302) { view_mode_ = view_mode_ == ViewMode::List ? ViewMode::Grid : ViewMode::List; scroll_row_ = 0; redraw(); return true; }
            if (b.x >= 310 && b.x < 392) { sort_mode_ = sort_mode_ == SortMode::Name ? SortMode::Size : sort_mode_ == SortMode::Size ? SortMode::Modified : SortMode::Name; sort_entries(); rebuild_visible(); redraw(); return true; }
        }
        if (b.y >= 174 && b.y < height_ - 92 && b.x < 168) {
            const int idx = (b.y - 174) / 32;
            const size_t place_index = place_scroll_ + (size_t)std::max(0, idx);
            if (place_index < places_.size()) navigate(places_[place_index].path);
            return true;
        }
        const int top = 174;
        if (view_mode_ == ViewMode::List && b.y >= 144 && b.y < 174 && b.x >= 176) {
            if (b.x >= width_ - 170) sort_mode_ = SortMode::Modified;
            else if (b.x >= width_ - 250) sort_mode_ = SortMode::Size;
            else sort_mode_ = SortMode::Name;
            sort_entries(); rebuild_visible(); redraw(); return true;
        }
        if (b.y >= top && b.y < height_ - 92 && b.x >= 176) {
            size_t row = 0;
            if (view_mode_ == ViewMode::List) row = scroll_row_ + (size_t)((b.y - top) / 36);
            else {
                const int cell_w = 142, cell_h = 104;
                const int cols = std::max(1, (width_ - 190) / cell_w);
                const int col = std::clamp((b.x - 174) / cell_w, 0, cols - 1);
                const int grid_row = std::max(0, (b.y - top) / cell_h);
                row = scroll_row_ + (size_t)(grid_row * cols + col);
            }
            if (row < visible_.size() && b.button == Button1) {
                const size_t idx = visible_[row];
                const Entry& e = entries_[idx];
                input_focus_ = DialogInputFocus::List;
                path_input_.set_focused(false); search_input_.set_focused(false); name_input_.set_focused(false);
                if (b.state & ControlMask) {
                    if (selected_.count(e.name)) selected_.erase(e.name); else selected_.insert(e.name);
                } else { selected_.clear(); selected_.insert(e.name); }
                cursor_ = row;
                if (b.time - last_click_ < 350 && last_click_ != 0) activate_entry(idx);
                last_click_ = b.time;
                redraw(); return true;
            }
        }
        return true;
    }
    void activate_entry(size_t idx) {
        if (idx >= entries_.size()) return;
        const Entry& e = entries_[idx];
        const std::string path = current_dir_ == "/" ? "/" + e.name : current_dir_ + "/" + e.name;
        if (e.directory) { navigate(path); return; }
        if (options_.mode == DialogMode::SelectFolder) return;
        selected_.clear(); selected_.insert(e.name);
        if (options_.mode == DialogMode::OpenFile || options_.mode == DialogMode::OpenFiles) accept();
        else if (options_.mode == DialogMode::SaveFile) name_input_.set_text(e.name);
    }
    void accept() {
        if (creating_folder_) { create_folder(); return; }
        if (options_.mode == DialogMode::SelectFolder) {
            std::string chosen = current_dir_;
            if (!selected_.empty()) {
                const std::string name = *selected_.begin();
                auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.name == name; });
                if (it != entries_.end() && it->directory) chosen = current_dir_ == "/" ? "/" + name : current_dir_ + "/" + name;
            }
            char resolved[PATH_MAX]; if (!realpath(chosen.c_str(), resolved)) { status_message_ = tr("The selected folder no longer exists."); redraw(); return; }
            DialogResult result; result.accepted = true; result.paths.push_back(resolved); result.uris.push_back(file_uri_from_path(resolved)); finish(result); return;
        }
        if (options_.mode == DialogMode::SaveFile) {
            std::string filename = name_input_.text();
            if (filename.empty() || filename == "." || filename == ".." || filename.find('/') != std::string::npos || filename.find('\0') != std::string::npos ||
                filename.find_first_of("\r\n") != std::string::npos) {
                status_message_ = tr("Enter a valid file name."); redraw(); return;
            }
            const std::string target = current_dir_ == "/" ? "/" + filename : current_dir_ + "/" + filename;
            struct stat st{};
            if (lstat(target.c_str(), &st) == 0) {
                if (S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) {
                    status_message_ = tr("Directories and symbolic links cannot be replaced by Save As."); redraw(); return;
                }
                overwrite_confirm_ = true; redraw(); return;
            }
            if (errno != ENOENT) { status_message_ = tr("The target cannot be accessed. Check folder permissions."); redraw(); return; }
            if (access(current_dir_.c_str(), W_OK | X_OK) != 0) { status_message_ = tr("You do not have permission to save in this folder."); redraw(); return; }
            std::string canonical = canonical_save_target(target);
            if (canonical.empty()) { status_message_ = tr("The target path could not be resolved safely."); redraw(); return; }
            DialogResult result; result.accepted = true; result.paths.push_back(canonical); result.uris.push_back(file_uri_from_path(canonical)); finish(result); return;
        }
        std::vector<std::string> names(selected_.begin(), selected_.end());
        if (names.empty() && cursor_ < visible_.size()) names.push_back(entries_[visible_[cursor_]].name);
        if (names.empty()) { status_message_ = tr("Select a file first."); redraw(); return; }
        DialogResult result; result.accepted = true;
        for (const auto& name : names) {
            const std::string path = current_dir_ == "/" ? "/" + name : current_dir_ + "/" + name;
            char resolved[PATH_MAX];
            if (!realpath(path.c_str(), resolved)) { status_message_ = tr("A selected file is no longer available."); redraw(); return; }
            struct stat st{};
            if (stat(resolved, &st) != 0 || S_ISDIR(st.st_mode)) {
                status_message_ = tr("Select a file, not a folder."); redraw(); return;
            }
            if (access(resolved, R_OK) != 0) { status_message_ = tr("A selected file cannot be read with the current permissions."); redraw(); return; }
            result.paths.push_back(resolved);
            result.uris.push_back(file_uri_from_path(resolved));
            if (options_.mode == DialogMode::OpenFile) break;
        }
        finish(result);
    }
    static std::string canonical_save_target(const std::string& target) {
        const size_t slash = target.find_last_of('/');
        const std::string parent = slash == std::string::npos ? "." : (slash == 0 ? "/" : target.substr(0, slash));
        const std::string base = slash == std::string::npos ? target : target.substr(slash + 1);
        if (base.empty() || base == "." || base == "..") return {};
        char resolved[PATH_MAX]; if (!realpath(parent.c_str(), resolved)) return {};
        return std::string(resolved) == "/" ? "/" + base : std::string(resolved) + "/" + base;
    }
    void finish_accept() { overwrite_confirm_ = false; accept_without_overwrite_check(); }
    void accept_without_overwrite_check() {
        if (options_.mode != DialogMode::SaveFile) { accept(); return; }
        std::string filename = name_input_.text();
        if (filename.empty() || filename == "." || filename == ".." || filename.find('/') != std::string::npos || filename.find('\0') != std::string::npos ||
                filename.find_first_of("\r\n") != std::string::npos) { status_message_ = tr("Enter a valid file name."); redraw(); return; }
        const std::string target = current_dir_ == "/" ? "/" + filename : current_dir_ + "/" + filename;
        const std::string canonical = canonical_save_target(target);
        if (canonical.empty() || access(current_dir_.c_str(), W_OK | X_OK) != 0) { status_message_ = tr("The file cannot be saved here."); redraw(); return; }
        struct stat st{};
        if (lstat(target.c_str(), &st) == 0 && (S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode))) {
            status_message_ = tr("Directories and symbolic links cannot be replaced by Save As."); redraw(); return;
        }
        DialogResult result; result.accepted = true; result.paths.push_back(canonical); result.uris.push_back(file_uri_from_path(canonical)); finish(result);
    }
    void finish(const DialogResult& result) {
        Completion cb = completion_;
        for (const auto& path : result.paths) {
            if (!options_.remember_recent_locations) continue;
            struct stat st{};
            if (stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) record_recent_location(path);
            else record_recent_file(path);
        }
        close(false);
        if (cb) cb(result);
    }

    void sort_entries() {
        std::stable_sort(entries_.begin(), entries_.end(), [&](const Entry& a, const Entry& b) {
            if (a.directory != b.directory) return a.directory > b.directory;
            if (sort_mode_ == SortMode::Size && a.size != b.size) return a.size > b.size;
            if (sort_mode_ == SortMode::Modified && a.modified != b.modified) return a.modified > b.modified;
            return lower(a.name) < lower(b.name);
        });
    }
    size_t grid_columns() const { return (size_t)std::max(1, (width_ - 190) / 142); }
    void ensure_cursor_visible() {
        if (view_mode_ == ViewMode::List) {
            const size_t rows = (size_t)std::max(1, (height_ - 270) / 36);
            if (cursor_ < scroll_row_) scroll_row_ = cursor_;
            else if (cursor_ >= scroll_row_ + rows) scroll_row_ = cursor_ - rows + 1;
        } else {
            const size_t cols = grid_columns();
            const size_t rows = (size_t)std::max(1, (height_ - 270) / 104);
            const size_t first_row = scroll_row_ / cols;
            const size_t cursor_row = cursor_ / cols;
            size_t visible_first = first_row;
            if (cursor_row < visible_first) visible_first = cursor_row;
            else if (cursor_row >= visible_first + rows) visible_first = cursor_row - rows + 1;
            scroll_row_ = visible_first * cols;
        }
    }
    static std::string file_uri_from_path(const std::string& path) {
        static const char hex[] = "0123456789ABCDEF";
        std::string uri = "file://";
        for (unsigned char ch : path) {
            const bool safe = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                              (ch >= '0' && ch <= '9') || ch == '/' || ch == '-' || ch == '_' ||
                              ch == '.' || ch == '~';
            if (safe) uri.push_back((char)ch);
            else { uri.push_back('%'); uri.push_back(hex[ch >> 4]); uri.push_back(hex[ch & 15]); }
        }
        return uri;
    }
    std::string config_file(const std::string& name) const {
        const char* xdg = std::getenv("XDG_CONFIG_HOME");
        const char* home = std::getenv("HOME");
        const std::string base = xdg && *xdg ? xdg : (home && *home ? std::string(home) + "/.config" : ".");
        return base + "/xlight/" + name;
    }
    void ensure_config_directory() const {
        const std::string file = config_file("x");
        const size_t slash = file.find_last_of('/');
        if (slash == std::string::npos) return;
        const std::string dir = file.substr(0, slash);
        std::string part;
        for (size_t i = 0; i < dir.size(); ++i) {
            part.push_back(dir[i]);
            if (dir[i] == '/' || i + 1 == dir.size()) if (part.size() > 1) mkdir(part.c_str(), 0755);
        }
    }
    void load_bookmarks() {
        bookmarks_.clear();
        std::ifstream in(config_file("file-dialog-bookmarks.txt"));
        std::string line;
        while (std::getline(in, line)) {
            const size_t tab = line.find('\t');
            if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) continue;
            std::string path = line.substr(tab + 1);
            if (!canonical_directory(path)) continue;
            bookmarks_.push_back({line.substr(0, tab), path});
        }
    }
    void save_bookmarks() const {
        ensure_config_directory();
        const std::string path = config_file("file-dialog-bookmarks.txt"), tmp = path + ".tmp";
        const mode_t old = umask(0077);
        std::ofstream out(tmp, std::ios::trunc);
        umask(old);
        if (!out) return;
        for (const auto& p : bookmarks_) out << p.label << '\t' << p.path << '\n';
        out.close(); if (out) rename(tmp.c_str(), path.c_str()); else unlink(tmp.c_str());
    }
    void load_recent_locations() {
        recent_locations_.clear();
        if (!options_.remember_recent_locations) return;
        std::ifstream in(config_file("file-dialog-recent.txt"));
        std::string path;
        while (std::getline(in, path)) {
            if (path.find_first_of("\r\n") != std::string::npos) continue;
            if (canonical_directory(path) && std::find(recent_locations_.begin(), recent_locations_.end(), path) == recent_locations_.end())
                recent_locations_.push_back(path);
            if (recent_locations_.size() >= 8) break;
        }
    }
    void record_recent_location(const std::string& path) {
        if (!options_.remember_recent_locations || path.empty() || path.find_first_of("\r\n") != std::string::npos) return;
        std::string canonical = path;
        char resolved[PATH_MAX];
        if (realpath(path.c_str(), resolved)) canonical = resolved;
        recent_locations_.erase(std::remove(recent_locations_.begin(), recent_locations_.end(), canonical), recent_locations_.end());
        recent_locations_.insert(recent_locations_.begin(), canonical);
        if (recent_locations_.size() > 8) recent_locations_.resize(8);
        ensure_config_directory();
        const std::string file = config_file("file-dialog-recent.txt"), tmp = file + ".tmp";
        const mode_t old = umask(0077);
        std::ofstream out(tmp, std::ios::trunc);
        umask(old);
        if (!out) return;
        for (const auto& p : recent_locations_) out << p << '\n';
        out.close(); if (out) rename(tmp.c_str(), file.c_str()); else unlink(tmp.c_str());
    }
    void load_recent_files() {
        recent_files_.clear();
        if (!options_.remember_recent_locations) return;
        std::ifstream in(config_file("file-dialog-recent-files.txt"));
        std::string path;
        while (std::getline(in, path)) {
            if (path.find_first_of("\r\n") != std::string::npos) continue;
            char resolved[PATH_MAX]; struct stat st{};
            if (!realpath(path.c_str(), resolved) || stat(resolved, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            recent_files_.push_back(resolved);
            if (recent_files_.size() >= 12) break;
        }
    }
    void record_recent_file(const std::string& path) {
        if (!options_.remember_recent_locations || path.find_first_of("\r\n") != std::string::npos) return;
        char resolved[PATH_MAX]; struct stat st{};
        if (!realpath(path.c_str(), resolved) || stat(resolved, &st) != 0 || !S_ISREG(st.st_mode)) return;
        const std::string canonical = resolved;
        recent_files_.erase(std::remove(recent_files_.begin(), recent_files_.end(), canonical), recent_files_.end());
        recent_files_.insert(recent_files_.begin(), canonical);
        if (recent_files_.size() > 12) recent_files_.resize(12);
        ensure_config_directory();
        const std::string file = config_file("file-dialog-recent-files.txt"), tmp = file + ".tmp";
        const mode_t old = umask(0077);
        std::ofstream out(tmp, std::ios::trunc);
        umask(old);
        if (!out) return;
        for (const auto& p : recent_files_) out << p << '\n';
        out.close(); if (out) rename(tmp.c_str(), file.c_str()); else unlink(tmp.c_str());
    }
    void rebuild_places() {
        places_.clear();
        if (options_.remember_recent_locations) {
            for (const auto& path : recent_locations_) {
                std::string label = path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1);
                if (label.empty()) label = "/";
                places_.push_back({tr("Recent") + ": " + label, path});
            }
        }
        const char* home_env = std::getenv("HOME");
        const std::string home = home_env ? home_env : "/";
        const std::vector<std::pair<std::string, std::string>> defaults = {
            {"Home", home}, {"Desktop", home + "/Desktop"}, {"Documents", home + "/Documents"},
            {"Downloads", home + "/Downloads"}, {"Pictures", home + "/Pictures"},
            {"Music", home + "/Music"}, {"Videos", home + "/Videos"}
        };
        for (const auto& p : defaults) {
            std::string canonical = p.second;
            if (canonical_directory(canonical)) places_.push_back({tr(p.first), canonical});
        }
        for (const auto& p : bookmarks_) places_.push_back({p.label, p.path});
        const char* user_env = std::getenv("USER");
        const std::string user = user_env ? user_env : std::to_string((unsigned long)getuid());
        const std::vector<std::string> roots = {"/media/" + user, "/run/media/" + user, "/mnt"};
        for (const auto& root : roots) {
            DIR* d = opendir(root.c_str()); if (!d) continue;
            while (dirent* e = readdir(d)) {
                if (e->d_name[0] == '.') continue;
                std::string path = root + "/" + e->d_name;
                std::string canonical = path;
                if (canonical_directory(canonical)) places_.push_back({e->d_name, canonical});
            }
            closedir(d);
        }
    }
    void create_folder() {
        const std::string name = name_input_.text();
        if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos ||
            name.find('\0') != std::string::npos || name.find_first_of("\r\n") != std::string::npos) {
            status_message_ = tr("Enter a valid folder name."); redraw(); return;
        }
        const std::string target = current_dir_ == "/" ? "/" + name : current_dir_ + "/" + name;
        if (mkdir(target.c_str(), 0755) != 0) {
            status_message_ = errno == EEXIST ? tr("A file or folder with that name already exists.") :
                              errno == EACCES || errno == EPERM ? tr("You do not have permission to create a folder here.") :
                              tr("The folder could not be created.");
            redraw(); return;
        }
        creating_folder_ = false; name_input_.set_text(saved_name_before_folder_); name_input_.set_focused(false); input_focus_ = DialogInputFocus::List;
        scan_directory(); redraw();
    }

    uint64_t last_click_ = 0;
    size_t cursor_ = std::numeric_limits<size_t>::max();
};

} // namespace xlight::files
