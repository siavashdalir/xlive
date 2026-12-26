// explorer_types.hpp - Data models, per-directory view persistence, sorting, and FS helpers for Xlight File Explorer.
#pragma once
#include <dirent.h>
#include <fnmatch.h>
#include <pwd.h>
#include <grp.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "sys_utils.hpp"

namespace xfiles {

enum class ViewMode { List = 0, Grid = 1, Thumbnails = 2, Compact = 3 };
enum class SortBy   { Name = 0, Size = 1, Modified = 2, Type = 3 };

enum class PickerMode {
    Disabled = 0,
    OpenFile,
    OpenMultiple,
    SelectFolder,
    SaveFile,
    SaveFiles
};

struct PickerFilterRule {
    int type = 0; // 0 = glob, 1 = mime
    std::string pattern;
};

struct PickerFilter {
    std::string label;
    std::vector<PickerFilterRule> rules;
};

struct PickerRequest {
    PickerMode mode = PickerMode::Disabled;
    std::string title;
    std::string accept_label;
    std::string initial_folder;
    std::string initial_filename;
    std::vector<std::string> save_files;
    unsigned long transient_for = 0;
    std::vector<PickerFilter> filters;
    int current_filter_idx = -1;
};

struct DirViewPrefs {
    ViewMode view          = ViewMode::List;
    int      icon_size     = 64;     // 32, 48, 64, 96 for Grid / Thumbnails
    SortBy   sort_by       = SortBy::Name;
    bool     sort_asc      = true;
    bool     folders_first = true;
    bool     show_hidden   = false;
};

struct SurfaceDeleter {
    void operator()(cairo_surface_t* s) const {
        if (s) cairo_surface_destroy(s);
    }
};
using SharedSurface = std::shared_ptr<cairo_surface_t>;

inline SharedSurface wrap_surface(cairo_surface_t* s) {
    return s ? SharedSurface(s, SurfaceDeleter{}) : SharedSurface{};
}

struct FileEntry {
    std::string name;
    std::string full_path;
    std::string ext;          // lowercase without leading dot
    std::string link_target;
    std::string archive_rel;  // relative path inside archive when browsing archive://

    bool is_dir     = false;
    bool is_symlink = false;
    bool is_hidden  = false;
    bool is_exec    = false;
    bool is_archive = false;

    uint64_t size  = 0;
    time_t   mtime = 0;
    mode_t   mode  = 0;
    uid_t    uid   = 0;
    gid_t    gid   = 0;

    bool selected        = false;
    bool thumb_requested = false;
    SharedSurface thumb;
};

struct SidebarItem {
    enum class Kind { Place, Pin, Drive, Trash };
    Kind        kind = Kind::Place;
    std::string label;
    std::string path;
    std::string sub_info;
    uint64_t    total_bytes = 0;
    uint64_t    free_bytes  = 0;
};

// ------------------------------------------------------------------ path & format helpers
inline std::string home_dir() {
    const char* h = getenv("HOME");
    if (h && *h) return std::string(h);
    if (struct passwd* pw = getpwuid(getuid())) {
        if (pw->pw_dir) return std::string(pw->pw_dir);
    }
    return "/";
}

inline std::string trash_files_dir() {
    const char* xdg = getenv("XDG_DATA_HOME");
    std::string base = (xdg && *xdg) ? std::string(xdg) : (home_dir() + "/.local/share");
    return base + "/Trash/files";
}

inline std::string trash_info_dir() {
    const char* xdg = getenv("XDG_DATA_HOME");
    std::string base = (xdg && *xdg) ? std::string(xdg) : (home_dir() + "/.local/share");
    return base + "/Trash/info";
}

inline std::string normalize_path(std::string p) {
    if (p.empty()) return "/";
    if (p[0] == '~' && (p.size() == 1 || p[1] == '/')) {
        p = home_dir() + p.substr(1);
    }
    std::vector<std::string> parts;
    std::stringstream ss(p);
    std::string seg;
    while (std::getline(ss, seg, '/')) {
        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else {
            parts.push_back(seg);
        }
    }
    if (parts.empty()) return "/";
    std::string out;
    for (const auto& s : parts) out += "/" + s;
    return out;
}

inline std::string parent_path(const std::string& p) {
    std::string np = normalize_path(p);
    if (np == "/") return "/";
    size_t pos = np.find_last_of('/');
    if (pos == 0 || pos == std::string::npos) return "/";
    return np.substr(0, pos);
}

inline std::string basename_of(const std::string& p) {
    if (p.empty()) return "";
    size_t end = p.size();
    while (end > 1 && p[end - 1] == '/') end--;
    if (end == 1 && p[0] == '/') return "/";
    size_t pos = p.find_last_of('/', end - 1);
    if (pos == std::string::npos) return p.substr(0, end);
    return p.substr(pos + 1, end - pos - 1);
}

inline std::string join_path(const std::string& dir, const std::string& name) {
    if (dir == "/") return "/" + name;
    if (!dir.empty() && dir.back() == '/') return dir + name;
    return dir + "/" + name;
}

inline std::string encode_file_uri(const std::string& path) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out = "file://";
    for (unsigned char c : path) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~' || c == '/') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

inline std::string ext_lower(const std::string& name) {
    if (name.empty()) return "";
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= name.size()) return "";
    return sysutil::lower_str(name.substr(dot + 1));
}

inline std::string archive_stem(const std::string& name) {
    std::string low = sysutil::lower_str(name);
    for (const char* suf : {".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz"}) {
        size_t sl = std::strlen(suf);
        if (low.size() > sl && low.compare(low.size() - sl, sl, suf) == 0) {
            return name.substr(0, name.size() - sl);
        }
    }
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) return name.substr(0, dot);
    return name + "_extracted";
}

inline bool is_archive_name(const std::string& name) {
    std::string low = sysutil::lower_str(name);
    for (const char* suf : {".7z", ".zip", ".rar", ".tar", ".gz", ".tgz", ".bz2", ".tbz2",
                            ".xz", ".txz", ".zst", ".tzst", ".iso", ".cab", ".arj", ".lzh"}) {
        size_t sl = std::strlen(suf);
        if (low.size() > sl && low.compare(low.size() - sl, sl, suf) == 0) return true;
    }
    return false;
}

inline bool is_image_ext(const std::string& ext) {
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" ||
           ext == "bmp" || ext == "gif" || ext == "svg" || ext == "ico" || ext == "tiff";
}

inline bool is_video_ext(const std::string& ext) {
    return ext == "mp4" || ext == "mkv" || ext == "webm" || ext == "avi" ||
           ext == "mov" || ext == "flv" || ext == "m4v" || ext == "wmv";
}

inline bool is_text_ext(const std::string& ext) {
    return ext == "txt" || ext == "md" || ext == "json" || ext == "cpp" || ext == "hpp" ||
           ext == "c" || ext == "h" || ext == "py" || ext == "sh" || ext == "conf" ||
           ext == "ini" || ext == "yaml" || ext == "yml" || ext == "xml" || ext == "html" ||
           ext == "css" || ext == "js" || ext == "ts" || ext == "log" || ext == "rs" || ext == "go";
}

inline bool picker_match_mime(const FileEntry& fe, const std::string& mime_raw) {
    std::string mime = sysutil::lower_str(mime_raw);
    if (mime == "*/*" || mime == "application/octet-stream") return true;
    if (mime == "image/*") return is_image_ext(fe.ext);
    if (mime == "video/*") return is_video_ext(fe.ext);
    if (mime == "text/*")  return is_text_ext(fe.ext);
    if (mime == "audio/*") {
        return fe.ext == "mp3" || fe.ext == "wav" || fe.ext == "flac" ||
               fe.ext == "ogg" || fe.ext == "opus" || fe.ext == "m4a" || fe.ext == "aac";
    }
    if (mime == "image/jpeg") return fe.ext == "jpg" || fe.ext == "jpeg";
    if (mime == "image/svg+xml") return fe.ext == "svg";
    if (mime == "text/plain") return is_text_ext(fe.ext);
    if (mime == "text/markdown") return fe.ext == "md";
    if (mime == "application/x-7z-compressed") return fe.ext == "7z";
    if (mime == "application/x-tar") return fe.ext == "tar";
    if (mime == "application/gzip" || mime == "application/x-gzip") return fe.ext == "gz" || fe.ext == "tgz";
    if (mime == "application/x-bzip2") return fe.ext == "bz2" || fe.ext == "tbz2";
    if (mime == "application/x-xz") return fe.ext == "xz" || fe.ext == "txz";
    size_t sl = mime.find('/');
    if (sl != std::string::npos) {
        std::string sub = mime.substr(sl + 1);
        if (sub.rfind("x-", 0) == 0) sub = sub.substr(2);
        return !fe.ext.empty() && fe.ext == sub;
    }
    return false;
}

inline bool picker_entry_matches_filter(const FileEntry& fe, const PickerFilter& flt) {
    if (fe.is_dir || flt.rules.empty()) return true;
    for (const auto& r : flt.rules) {
        if (r.type == 0) {
            if (r.pattern == "*" || r.pattern == "*.*") return true;
            if (fnmatch(r.pattern.c_str(), fe.name.c_str(), FNM_CASEFOLD) == 0) return true;
        } else if (r.type == 1) {
            if (picker_match_mime(fe, r.pattern)) return true;
        }
    }
    return false;
}

inline std::string human_size(uint64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double val = (double)bytes;
    int u = 0;
    while (val >= 1024.0 && u < 4) { val /= 1024.0; u++; }
    char buf[48];
    if (u == 0) std::snprintf(buf, sizeof buf, "%llu B", (unsigned long long)bytes);
    else if (val >= 100.0) std::snprintf(buf, sizeof buf, "%.0f %s", val, units[u]);
    else std::snprintf(buf, sizeof buf, "%.1f %s", val, units[u]);
    return buf;
}

inline std::string format_time(time_t t) {
    if (t == 0) return "-";
    tm lt{};
    localtime_r(&t, &lt);
    char buf[48];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &lt);
    return buf;
}

inline std::string format_perms(mode_t m) {
    std::string s(10, '-');
    if (S_ISDIR(m)) s[0] = 'd';
    else if (S_ISLNK(m)) s[0] = 'l';
    s[1] = (m & S_IRUSR) ? 'r' : '-'; s[2] = (m & S_IWUSR) ? 'w' : '-'; s[3] = (m & S_IXUSR) ? 'x' : '-';
    s[4] = (m & S_IRGRP) ? 'r' : '-'; s[5] = (m & S_IWGRP) ? 'w' : '-'; s[6] = (m & S_IXGRP) ? 'x' : '-';
    s[7] = (m & S_IROTH) ? 'r' : '-'; s[8] = (m & S_IWOTH) ? 'w' : '-'; s[9] = (m & S_IXOTH) ? 'x' : '-';
    return s;
}

inline bool fs_space(const std::string& path, uint64_t& total_out, uint64_t& free_out) {
    struct statvfs st{};
    if (statvfs(path.c_str(), &st) != 0) return false;
    total_out = (uint64_t)st.f_blocks * (uint64_t)st.f_frsize;
    free_out  = (uint64_t)st.f_bavail * (uint64_t)st.f_frsize;
    return true;
}

inline bool command_exists(const char* cmd) {
    const char* path_env = getenv("PATH");
    if (!path_env) return false;
    std::stringstream ss(path_env);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) dir = ".";
        std::string cand = dir + "/" + cmd;
        if (access(cand.c_str(), X_OK) == 0) return true;
    }
    return false;
}

inline std::string find_7z_bin() {
    for (const char* b : {"7z", "7zz", "7za"}) {
        if (command_exists(b)) return b;
    }
    return "";
}

inline std::string find_terminal_bin() {
    for (const char* b : {"x-terminal-emulator", "alacritty", "kitty", "wezterm",
                          "xfce4-terminal", "gnome-terminal", "konsole", "st", "xterm"}) {
        if (command_exists(b)) return b;
    }
    return "xterm";
}

inline std::string entry_type_label(const FileEntry& e) {
    if (e.is_dir) return "Folder";
    if (e.is_archive) return "Archive";
    if (e.is_symlink) return "Symlink";
    if (is_image_ext(e.ext)) return "Image";
    if (is_video_ext(e.ext)) return "Video";
    if (e.ext == "pdf") return "PDF";
    if (is_text_ext(e.ext)) return "Text";
    if (e.is_exec) return "Program";
    if (!e.ext.empty()) {
        std::string u = e.ext;
        for (char& c : u) c = (char)std::toupper((unsigned char)c);
        return u + " File";
    }
    return "File";
}

// ------------------------------------------------------------------ directory reader & sorter
inline void sort_entries(std::vector<FileEntry>& list, SortBy by, bool asc, bool folders_first) {
    std::sort(list.begin(), list.end(), [&](const FileEntry& a, const FileEntry& b) {
        if (folders_first && a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
        int cmp = 0;
        switch (by) {
        case SortBy::Name:
            cmp = sysutil::lower_str(a.name).compare(sysutil::lower_str(b.name));
            if (cmp == 0) cmp = a.name.compare(b.name);
            break;
        case SortBy::Size:
            if (a.size < b.size) cmp = -1;
            else if (a.size > b.size) cmp = 1;
            else cmp = sysutil::lower_str(a.name).compare(sysutil::lower_str(b.name));
            break;
        case SortBy::Modified:
            if (a.mtime < b.mtime) cmp = -1;
            else if (a.mtime > b.mtime) cmp = 1;
            else cmp = sysutil::lower_str(a.name).compare(sysutil::lower_str(b.name));
            break;
        case SortBy::Type:
            cmp = entry_type_label(a).compare(entry_type_label(b));
            if (cmp == 0) cmp = sysutil::lower_str(a.name).compare(sysutil::lower_str(b.name));
            break;
        }
        return asc ? (cmp < 0) : (cmp > 0);
    });
}

inline bool read_directory(const std::string& path, const DirViewPrefs& prefs,
                           std::vector<FileEntry>& out, std::string& err_out) {
    out.clear();
    err_out.clear();
    DIR* d = opendir(path.c_str());
    if (!d) {
        err_out = std::strerror(errno);
        return false;
    }
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        const char* nm = ent->d_name;
        if (std::strcmp(nm, ".") == 0 || std::strcmp(nm, "..") == 0) continue;
        bool hidden = (nm[0] == '.');
        if (hidden && !prefs.show_hidden) continue;

        FileEntry fe;
        fe.name = nm;
        fe.full_path = join_path(path, fe.name);
        fe.is_hidden = hidden;

        struct stat lst{};
        if (lstat(fe.full_path.c_str(), &lst) == 0) {
            fe.is_symlink = S_ISLNK(lst.st_mode);
            struct stat st = lst;
            if (fe.is_symlink) {
                char lbuf[1024];
                ssize_t n = readlink(fe.full_path.c_str(), lbuf, sizeof(lbuf) - 1);
                if (n > 0) { lbuf[n] = '\0'; fe.link_target = lbuf; }
                stat(fe.full_path.c_str(), &st);
            }
            fe.is_dir     = S_ISDIR(st.st_mode);
            fe.size       = fe.is_dir ? 0 : (uint64_t)st.st_size;
            fe.mtime      = st.st_mtime;
            fe.mode       = st.st_mode;
            fe.uid        = st.st_uid;
            fe.gid        = st.st_gid;
            fe.is_exec    = !fe.is_dir && ((st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);
        }
        if (!fe.is_dir) {
            fe.ext = ext_lower(fe.name);
            fe.is_archive = is_archive_name(fe.name);
        }
        out.push_back(std::move(fe));
    }
    closedir(d);
    sort_entries(out, prefs.sort_by, prefs.sort_asc, prefs.folders_first);
    return true;
}

// ------------------------------------------------------------------ per-directory view config
struct ExplorerConfig {
    DirViewPrefs defaults{};
    bool show_sidebar = true;
    std::map<std::string, DirViewPrefs> dir_views;
    std::vector<std::string> pins;

    static std::string config_path() { return sysutil::config_dir() + "/explorer_views.json"; }

    static ViewMode parse_view(const std::string& s) {
        if (s == "grid") return ViewMode::Grid;
        if (s == "thumbnails") return ViewMode::Thumbnails;
        if (s == "compact") return ViewMode::Compact;
        return ViewMode::List;
    }
    static std::string view_str(ViewMode v) {
        switch (v) {
        case ViewMode::Grid: return "grid";
        case ViewMode::Thumbnails: return "thumbnails";
        case ViewMode::Compact: return "compact";
        default: return "list";
        }
    }
    static SortBy parse_sort(const std::string& s) {
        if (s == "size") return SortBy::Size;
        if (s == "modified") return SortBy::Modified;
        if (s == "type") return SortBy::Type;
        return SortBy::Name;
    }
    static std::string sort_str(SortBy s) {
        switch (s) {
        case SortBy::Size: return "size";
        case SortBy::Modified: return "modified";
        case SortBy::Type: return "type";
        default: return "name";
        }
    }

    static DirViewPrefs parse_prefs_obj(const std::map<std::string, sysutil::JsonVal>& o, const DirViewPrefs& base) {
        DirViewPrefs p = base;
        if (o.count("view")) p.view = parse_view(o.at("view").str);
        if (o.count("icon_size")) {
            int sz = std::atoi(o.at("icon_size").str.c_str());
            if (sz >= 24 && sz <= 128) p.icon_size = sz;
        }
        if (o.count("sort_by")) p.sort_by = parse_sort(o.at("sort_by").str);
        if (o.count("sort_asc")) p.sort_asc = (o.at("sort_asc").str != "0" && o.at("sort_asc").str != "false");
        if (o.count("folders_first")) p.folders_first = (o.at("folders_first").str != "0" && o.at("folders_first").str != "false");
        if (o.count("show_hidden")) p.show_hidden = (o.at("show_hidden").str == "1" || o.at("show_hidden").str == "true");
        return p;
    }

    void load() {
        dir_views.clear();
        pins.clear();
        defaults = DirViewPrefs{};
        show_sidebar = true;

        std::ifstream f(config_path());
        if (!f) return;
        std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        sysutil::JsonParser parser{raw};
        auto root = parser.parse();
        if (root.type != sysutil::JsonVal::Obj) return;

        if (root.obj.count("show_sidebar"))
            show_sidebar = (root.obj["show_sidebar"].str != "0" && root.obj["show_sidebar"].str != "false");
        if (root.obj.count("defaults") && root.obj["defaults"].type == sysutil::JsonVal::Obj)
            defaults = parse_prefs_obj(root.obj["defaults"].obj, defaults);

        if (root.obj.count("pins") && root.obj["pins"].type == sysutil::JsonVal::Arr) {
            for (const auto& v : root.obj["pins"].arr) {
                if (v.type == sysutil::JsonVal::Str && !v.str.empty()) pins.push_back(v.str);
            }
        }
        if (root.obj.count("views") && root.obj["views"].type == sysutil::JsonVal::Obj) {
            for (const auto& kv : root.obj["views"].obj) {
                if (kv.second.type == sysutil::JsonVal::Obj) {
                    dir_views[kv.first] = parse_prefs_obj(kv.second.obj, defaults);
                }
            }
        }
    }

    void save() const {
        std::ofstream f(config_path());
        if (!f) return;
        auto write_prefs = [&](const DirViewPrefs& p) {
            f << "{\"view\": " << sysutil::json_escape(view_str(p.view))
              << ", \"icon_size\": " << sysutil::json_escape(std::to_string(p.icon_size))
              << ", \"sort_by\": " << sysutil::json_escape(sort_str(p.sort_by))
              << ", \"sort_asc\": " << sysutil::json_escape(p.sort_asc ? "1" : "0")
              << ", \"folders_first\": " << sysutil::json_escape(p.folders_first ? "1" : "0")
              << ", \"show_hidden\": " << sysutil::json_escape(p.show_hidden ? "1" : "0") << "}";
        };
        f << "{\n  \"show_sidebar\": " << sysutil::json_escape(show_sidebar ? "1" : "0") << ",\n"
          << "  \"defaults\": ";
        write_prefs(defaults);
        f << ",\n  \"pins\": [";
        for (size_t i = 0; i < pins.size(); i++) {
            if (i > 0) f << ", ";
            f << sysutil::json_escape(pins[i]);
        }
        f << "],\n  \"views\": {\n";
        bool first = true;
        for (const auto& kv : dir_views) {
            if (!first) f << ",\n";
            first = false;
            f << "    " << sysutil::json_escape(kv.first) << ": ";
            write_prefs(kv.second);
        }
        f << "\n  }\n}\n";
    }

    DirViewPrefs prefs_for(const std::string& path) const {
        std::string np = normalize_path(path);
        auto it = dir_views.find(np);
        return (it != dir_views.end()) ? it->second : defaults;
    }

    void set_prefs(const std::string& path, const DirViewPrefs& p) {
        std::string np = normalize_path(path);
        dir_views[np] = p;
        // Keep bounded to last 500 directories if it ever grows large
        if (dir_views.size() > 500) dir_views.erase(dir_views.begin());
        save();
    }

    bool is_pinned(const std::string& path) const {
        std::string np = normalize_path(path);
        return std::find(pins.begin(), pins.end(), np) != pins.end();
    }

    void toggle_pin(const std::string& path) {
        std::string np = normalize_path(path);
        auto it = std::find(pins.begin(), pins.end(), np);
        if (it != pins.end()) pins.erase(it);
        else pins.push_back(np);
        save();
    }
};

inline ExplorerConfig& explorer_config() {
    static ExplorerConfig cfg;
    static bool loaded = false;
    if (!loaded) { cfg.load(); loaded = true; }
    return cfg;
}

inline std::vector<SidebarItem> collect_sidebar_items() {
    std::vector<SidebarItem> items;
    std::string h = home_dir();
    auto add_place = [&](const char* label, const std::string& p) {
        struct stat st{};
        if (stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            items.push_back({SidebarItem::Kind::Place, label, p, "", 0, 0});
        }
    };
    items.push_back({SidebarItem::Kind::Place, "Home", h, "", 0, 0});
    add_place("Desktop",   h + "/Desktop");
    add_place("Documents", h + "/Documents");
    add_place("Downloads", h + "/Downloads");
    add_place("Pictures",  h + "/Pictures");
    add_place("Music",     h + "/Music");
    add_place("Videos",    h + "/Videos");
    items.push_back({SidebarItem::Kind::Trash, "Trash", trash_files_dir(), "", 0, 0});

    for (const auto& p : explorer_config().pins) {
        struct stat st{};
        if (stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            items.push_back({SidebarItem::Kind::Pin, basename_of(p), p, "", 0, 0});
        }
    }

    // Mounted drives from /proc/mounts
    std::ifstream mf("/proc/mounts");
    std::string line;
    std::vector<std::string> seen_mp;
    auto push_mount = [&](const std::string& label, const std::string& mp, const std::string& fs) {
        if (std::find(seen_mp.begin(), seen_mp.end(), mp) != seen_mp.end()) return;
        seen_mp.push_back(mp);
        uint64_t tot = 0, fr = 0;
        fs_space(mp, tot, fr);
        items.push_back({SidebarItem::Kind::Drive, label, mp, fs, tot, fr});
    };
    push_mount("File System", "/", "");
    while (std::getline(mf, line)) {
        std::istringstream ss(line);
        std::string dev, mp, fstype;
        if (!(ss >> dev >> mp >> fstype)) continue;
        // Decode \040 spaces in /proc/mounts
        std::string dec;
        for (size_t i = 0; i < mp.size(); i++) {
            if (mp[i] == '\\' && i + 3 < mp.size() && mp[i + 1] == '0' && mp[i + 2] == '4' && mp[i + 3] == '0') {
                dec += ' '; i += 3;
            } else dec += mp[i];
        }
        mp = dec;
        if (dev.rfind("/dev/", 0) != 0) continue;
        if (fstype == "squashfs" || fstype == "tmpfs" || fstype == "devtmpfs") continue;
        if (mp == "/" || mp == "/boot" || mp == "/boot/efi" || mp.rfind("/snap", 0) == 0) continue;
        if (mp.rfind("/media", 0) == 0 || mp.rfind("/mnt", 0) == 0 || mp.rfind("/run/media", 0) == 0) {
            push_mount(basename_of(mp), mp, fstype);
        }
    }
    return items;
}

} // namespace xfiles
