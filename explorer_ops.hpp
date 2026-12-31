// explorer_ops.hpp - Async file operations, X11 URI clipboard, 7-Zip archive agent, and thumbnail cache.
#pragma once
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "explorer_types.hpp"
#include "gpu_launcher.hpp"
#include "wm_types.hpp"

namespace xfiles {

// ------------------------------------------------------------------ URI helpers
inline std::string url_encode_path(const std::string& path) {
    static const char* hex = "0123456789ABCDEF";
    std::string out = "file://";
    for (unsigned char c : path) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

inline std::string url_decode_uri(const std::string& uri) {
    std::string s = uri;
    if (s.rfind("file://", 0) == 0) s = s.substr(7);
    if (s.rfind("localhost/", 0) == 0) s = s.substr(9);
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() &&
            std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2])) {
            auto hv = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                return c - 'A' + 10;
            };
            out.push_back((char)((hv(s[i + 1]) << 4) | hv(s[i + 2])));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// ------------------------------------------------------------------ X11 File Clipboard
class ExplorerClipboard {
public:
    std::vector<std::string> paths;
    bool is_cut = false;
    Window owner_win = 0;
    bool active_on_win = false;

    bool empty() const { return paths.empty(); }
    
    std::string paths_as_text() const {
        std::string out;
        for (size_t i = 0; i < paths.size(); i++) {
            if (i > 0) out += "\n";
            out += paths[i];
        }
        return out;
    }

    void set(Display* dpy, Window win, const std::vector<std::string>& p, bool cut) {
        paths = p;
        is_cut = cut;
        owner_win = win;
        active_on_win = true;
        if (dpy && win) {
            Atom clip = XInternAtom(dpy, "CLIPBOARD", False);
            XSetSelectionOwner(dpy, clip, win, CurrentTime);
            XFlush(dpy);
        }
    }

    void clear() {
        paths.clear();
        is_cut = false;
        active_on_win = false;
    }

    bool handle_selection_request(Display* dpy, XSelectionRequestEvent& req) const {
        if (!dpy || paths.empty()) return false;
        Atom targets_atom = XInternAtom(dpy, "TARGETS", False);
        Atom gnome_atom   = XInternAtom(dpy, "x-special/gnome-copied-files", False);
        Atom uri_atom     = XInternAtom(dpy, "text/uri-list", False);
        Atom utf8_atom    = XInternAtom(dpy, "UTF8_STRING", False);
        Atom text_atom    = XInternAtom(dpy, "TEXT", False);

        XSelectionEvent resp{};
        resp.type      = SelectionNotify;
        resp.display   = dpy;
        resp.requestor = req.requestor;
        resp.selection = req.selection;
        resp.target    = req.target;
        resp.time      = req.time;
        resp.property  = None;

        Atom prop = (req.property == None) ? req.target : req.property;
        if (req.target == targets_atom) {
            Atom list[6] = {targets_atom, gnome_atom, uri_atom, utf8_atom, XA_STRING, text_atom};
            XChangeProperty(dpy, req.requestor, prop, XA_ATOM, 32, PropModeReplace,
                            reinterpret_cast<unsigned char*>(list), 6);
            resp.property = prop;
        } else if (req.target == gnome_atom) {
            std::string payload = is_cut ? "cut" : "copy";
            for (const auto& p : paths) payload += "\n" + url_encode_path(p);
            XChangeProperty(dpy, req.requestor, prop, gnome_atom, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(payload.data()), (int)payload.size());
            resp.property = prop;
        } else if (req.target == uri_atom) {
            std::string payload;
            for (const auto& p : paths) payload += url_encode_path(p) + "\r\n";
            XChangeProperty(dpy, req.requestor, prop, uri_atom, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(payload.data()), (int)payload.size());
            resp.property = prop;
        } else if (req.target == utf8_atom || req.target == XA_STRING || req.target == text_atom) {
            std::string payload;
            for (size_t i = 0; i < paths.size(); i++) {
                if (i > 0) payload += "\n";
                payload += paths[i];
            }
            Atom out_type = (req.target == XA_STRING) ? XA_STRING : utf8_atom;
            XChangeProperty(dpy, req.requestor, prop, out_type, 8, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(payload.data()), (int)payload.size());
            resp.property = prop;
        }

        XSendEvent(dpy, req.requestor, False, 0, reinterpret_cast<XEvent*>(&resp));
        XFlush(dpy);
        return true;
    }

    static bool parse_clipboard_payload(const std::string& raw, bool is_gnome,
                                        std::vector<std::string>& out_paths, bool& out_cut,
                                        bool require_exists = false) {        out_paths.clear();
        out_cut = false;
        std::stringstream ss(raw);
        std::string line;
        bool first = true;
        while (std::getline(ss, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            if (line.empty()) continue;
            if (first && is_gnome) {
                first = false;
                if (line == "cut") { out_cut = true; continue; }
                if (line == "copy") { out_cut = false; continue; }
            }
            first = false;
            if (line[0] == '#') continue;
            std::string dec = (line.rfind("file://", 0) == 0) ? url_decode_uri(line) : line;
            if (!dec.empty() && dec[0] == '/') {
                if (require_exists) {
                    struct stat st{};
                    if (lstat(dec.c_str(), &st) != 0) continue;
                }
                out_paths.push_back(dec);
            }
        }
        return !out_paths.empty();
    }
};

inline ExplorerClipboard& explorer_clipboard() {
    static ExplorerClipboard cb;
    return cb;
}

// ------------------------------------------------------------------ Unique name & file ops
inline std::string make_unique_dest(const std::string& dir, const std::string& name, bool copy_suffix = true) {
    std::string cand = join_path(dir, name);
    struct stat st{};
    if (lstat(cand.c_str(), &st) != 0) return cand;

    std::string stem = name;
    std::string ext;
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        stem = name.substr(0, dot);
        ext  = name.substr(dot);
    }
    for (int n = 1; n < 9999; n++) {
        std::string suffix = copy_suffix
            ? (n == 1 ? " (copy)" : " (copy " + std::to_string(n) + ")")
            : (" (" + std::to_string(n) + ")");
        std::string alt = join_path(dir, stem + suffix + ext);
        if (lstat(alt.c_str(), &st) != 0) return alt;
    }
    return cand;
}

inline std::vector<sysutil::AppEntry> find_apps_for_entry(const FileEntry& fe) {
    static std::vector<sysutil::AppEntry> cached;
    static bool loaded = false;
    if (!loaded) {
        cached = sysutil::load_installed_apps();
        loaded = true;
    }

    std::vector<sysutil::AppEntry> prioritized;
    std::vector<sysutil::AppEntry> rest;
    for (const auto& a : cached) {
        std::string low = sysutil::lower_str(a.name + " " + a.exec);
        bool match = false;
        if (fe.is_dir) {
            match = (low.find("terminal") != std::string::npos ||
                     low.find("code") != std::string::npos ||
                     low.find("nautilus") != std::string::npos ||
                     low.find("thunar") != std::string::npos ||
                     low.find("dolphin") != std::string::npos);
        } else if (is_image_ext(fe.ext)) {
            match = (low.find("image") != std::string::npos || low.find("gimp") != std::string::npos ||
                     low.find("feh") != std::string::npos || low.find("view") != std::string::npos ||
                     low.find("eog") != std::string::npos || low.find("ristretto") != std::string::npos ||
                     low.find("loupe") != std::string::npos || low.find("krita") != std::string::npos);
        } else if (is_video_ext(fe.ext)) {
            match = (low.find("vlc") != std::string::npos || low.find("mpv") != std::string::npos ||
                     low.find("video") != std::string::npos || low.find("totem") != std::string::npos ||
                     low.find("celluloid") != std::string::npos);
        } else if (fe.ext == "pdf") {
            match = (low.find("pdf") != std::string::npos || low.find("evince") != std::string::npos ||
                     low.find("okular") != std::string::npos || low.find("zathura") != std::string::npos ||
                     low.find("firefox") != std::string::npos || low.find("chrom") != std::string::npos);
        } else {
            match = (low.find("code") != std::string::npos || low.find("vim") != std::string::npos ||
                     low.find("nano") != std::string::npos || low.find("gedit") != std::string::npos ||
                     low.find("kate") != std::string::npos || low.find("mousepad") != std::string::npos ||
                     low.find("geany") != std::string::npos || low.find("editor") != std::string::npos ||
                     low.find("subl") != std::string::npos);
        }
        if (match) prioritized.push_back(a);
        else rest.push_back(a);
    }
    for (const auto& r : rest) {
        if (prioritized.size() >= 14) break;
        prioritized.push_back(r);
    }
    if (prioritized.size() > 14) prioritized.resize(14);
    return prioritized;
}

inline void spawn_detached(const std::string& cmd) {
    if (wm().spawn) {
        wm().spawn(cmd.c_str());
        return;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        execl("/bin/sh", "sh", "-c", cmd.c_str(), nullptr);
        _exit(127);
    }
}
inline void open_with_command(const std::string& exec_cmd, const std::string& path) {
    if (exec_cmd.empty()) return;
    const std::string inner = exec_cmd + " " + sysutil::shell_quote(path);
    const std::string cmd =
        xlight::graphics::launcher::wrap_shell_command_with_gpu_launcher(inner) + " >/dev/null 2>&1 &";
    spawn_detached(cmd);
}

inline void open_default(const std::string& path) {
    const std::string wrapped =
        xlight::graphics::launcher::wrap_argv_with_gpu_launcher({"xdg-open", path});
    spawn_detached(wrapped + " >/dev/null 2>&1 &");
}

inline void open_terminal_in(const std::string& dir) {
    std::string term = find_terminal_bin();
    const std::string wrapped =
        xlight::graphics::launcher::wrap_argv_with_gpu_launcher({term});
    std::string cmd = "cd " + sysutil::shell_quote(dir) + " && " + wrapped + " >/dev/null 2>&1 &";
    spawn_detached(cmd);
}

// ------------------------------------------------------------------ Async File & 7-Zip Ops
inline std::string current_username() {
    if (struct passwd* pw = getpwuid(getuid())) {
        if (pw->pw_name && *pw->pw_name) return std::string(pw->pw_name);
    }
    const char* u = getenv("USER");
    return (u && *u) ? std::string(u) : "user";
}

inline bool user_in_sudo_group() {
    auto is_sudo_grp = [](gid_t gid) {
        if (struct group* gr = getgrgid(gid)) {
            if (gr->gr_name) {
                return std::strcmp(gr->gr_name, "sudo") == 0 ||
                       std::strcmp(gr->gr_name, "wheel") == 0 ||
                       std::strcmp(gr->gr_name, "admin") == 0;
            }
        }
        return false;
    };
    if (is_sudo_grp(getgid())) return true;
    int n = getgroups(0, nullptr);
    if (n > 0) {
        std::vector<gid_t> gids((size_t)n);
        if (getgroups(n, gids.data()) > 0) {
            for (gid_t g : gids) if (is_sudo_grp(g)) return true;
        }
    }
    return false;
}

inline bool is_perm_error(const std::string& out) {
    std::string low = sysutil::lower_str(out);
    return low.find("permission denied") != std::string::npos ||
           low.find("operation not permitted") != std::string::npos ||
           low.find("e_accessdenied") != std::string::npos ||
           low.find("access is denied") != std::string::npos ||
           low.find("cannot open output file") != std::string::npos;
}

struct ExplorerOps {
    int running_count = 0;
    std::string status_msg;
    bool sudo_checked = false;
    bool has_sudo = false;
    std::function<void()> on_state_changed;
    std::function<void(const std::string& action_desc, const std::string& cmd,
                       std::function<void(bool ok, const std::string& msg)> cb)> on_perm_denied;

    void begin_op(const std::string& msg) {
        running_count++;
        status_msg = msg;
        if (on_state_changed) on_state_changed();
    }

    void end_op(const std::string& done_msg) {
        running_count = std::max(0, running_count - 1);
        status_msg = done_msg;
        if (on_state_changed) on_state_changed();
    }

    void detect_sudo_access(std::function<void(bool)> cb = nullptr) {
        if (sudo_checked) {
            if (cb) cb(has_sudo);
            return;
        }
        bool sudo_bin = command_exists("sudo") || (access("/usr/bin/sudo", X_OK) == 0);
        if (getuid() == 0 || !sudo_bin) {
            sudo_checked = true;
            has_sudo = (getuid() == 0);
            if (cb) cb(has_sudo);
            return;
        }
        bool grp_hint = user_in_sudo_group();
        std::string cmd =
            "if LC_ALL=C sudo -n true >/dev/null 2>&1; then\n"
            "  echo SUDO_OK\n"
            "else\n"
            "  OUT=$(LC_ALL=C sudo -n -v 2>&1)\n"
            "  case \"$OUT\" in\n"
            "    *\"may not run sudo\"*|*\"not in the sudoers\"*|*\"not allowed\"*) echo NO_SUDO ;;\n"
            "    *\"password is required\"*|*\"a terminal is required\"*) echo SUDO_OK ;;\n"
            "    *)\n"
            "      OUT2=$(LC_ALL=C sudo -n -l 2>&1)\n"
            "      case \"$OUT2\" in\n"
            "        *\"may not run sudo\"*|*\"not in the sudoers\"*|*\"not allowed\"*) echo NO_SUDO ;;\n"
            "        *\"password is required\"*|*\"may run the following\"*|*\"a terminal is required\"*) echo SUDO_OK ;;\n"
            "        *) echo UNKNOWN ;;\n"
            "      esac ;;\n"
            "  esac\n"
            "fi\n";
        wm().async.run(cmd, [this, grp_hint, cb](const std::string& out) {
            std::string res = sysutil::trim(out);
            if (res == "SUDO_OK") has_sudo = true;
            else if (res == "NO_SUDO") has_sudo = false;
            else has_sudo = grp_hint;
            sudo_checked = true;
            if (cb) cb(has_sudo);
        });
    }

    static std::string build_list_dir_cmd(const std::string& dir_path, bool show_hidden) {
        std::ostringstream sh;
        sh << "XL_DIR=" << sysutil::shell_quote(dir_path) << "\n"
           << "XL_HID=" << (show_hidden ? "\"1\"" : "\"0\"") << "\n"
           << "if command -v python3 >/dev/null 2>&1; then\n"
           << "  python3 -c '\n"
           << "import os, stat, sys\n"
           << "d, show_hid = sys.argv[1], (sys.argv[2] == \"1\")\n"
           << "try:\n"
           << "    it = list(os.scandir(d))\n"
           << "except OSError as e:\n"
           << "    sys.stderr.write((e.strerror or str(e)) + \"\\n\")\n"
           << "    sys.exit(1)\n"
           << "for e in it:\n"
           << "    if not show_hid and e.name.startswith(\".\"):\n"
           << "        continue\n"
           << "    try:\n"
           << "        lst = e.stat(follow_symlinks=False)\n"
           << "        is_sym = 1 if stat.S_ISLNK(lst.st_mode) else 0\n"
           << "        st = e.stat(follow_symlinks=True) if is_sym else lst\n"
           << "        lt = os.readlink(e.path) if is_sym else \"\"\n"
           << "        is_dir = 1 if stat.S_ISDIR(st.st_mode) else 0\n"
           << "        sz = 0 if is_dir else st.st_size\n"
           << "        mt = int(st.st_mtime)\n"
           << "        md = st.st_mode\n"
           << "        uid = st.st_uid\n"
           << "        gid = st.st_gid\n"
           << "    except OSError:\n"
           << "        is_sym, is_dir, sz, mt, md, uid, gid, lt = 0, 0, 0, 0, 0, 0, 0, \"\"\n"
           << "    nm = e.name.replace(\"\\t\", \" \").replace(\"\\n\", \" \")\n"
           << "    lt = lt.replace(\"\\t\", \" \").replace(\"\\n\", \" \")\n"
           << "    print(f\"__ENT__\\t{nm}\\t{is_dir}\\t{is_sym}\\t{sz}\\t{mt}\\t{md}\\t{uid}\\t{gid}\\t{lt}\")\n"
           << "' \"$XL_DIR\" \"$XL_HID\" 2>&1\n"
           << "else\n"
           << "  for f in \"$XL_DIR\"/* \"$XL_DIR\"/.[!.]* \"$XL_DIR\"/..?*; do\n"
           << "    [ -e \"$f\" ] || [ -L \"$f\" ] || continue\n"
           << "    bn=$(basename -- \"$f\")\n"
           << "    [ \"$XL_HID\" = \"1\" ] || case \"$bn\" in .*) continue ;; esac\n"
           << "    is_dir=0; [ -d \"$f\" ] && is_dir=1\n"
           << "    is_sym=0; [ -L \"$f\" ] && is_sym=1\n"
           << "    printf '__ENT__\\t%s\\t%d\\t%d\\t0\\t0\\t0\\t0\\t0\\t\\n' \"$bn\" \"$is_dir\" \"$is_sym\"\n"
           << "  done\n"
           << "fi\n";
        return sh.str();
    }

    static bool parse_privileged_dir_listing(const std::string& dir_path, const DirViewPrefs& prefs,
                                             const std::string& raw, std::vector<FileEntry>& out,
                                             std::string& err_out) {
        out.clear();
        err_out.clear();
        std::istringstream ss(raw);
        std::string line;
        bool saw_entries = false;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("__ENT__\t", 0) != 0) {
                if (!line.empty() && err_out.empty()) err_out = line;
                continue;
            }
            saw_entries = true;
            std::vector<std::string> cols;
            std::stringstream ls(line);
            std::string seg;
            while (std::getline(ls, seg, '\t')) cols.push_back(seg);
            if (cols.size() < 9) continue;

            FileEntry fe;
            fe.name        = cols[1];
            fe.full_path   = join_path(dir_path, fe.name);
            fe.is_hidden   = (!fe.name.empty() && fe.name[0] == '.');
            fe.is_dir      = (cols[2] == "1");
            fe.is_symlink  = (cols[3] == "1");
            fe.size        = fe.is_dir ? 0 : (uint64_t)std::strtoull(cols[4].c_str(), nullptr, 10);
            fe.mtime       = (time_t)std::strtoll(cols[5].c_str(), nullptr, 10);
            fe.mode        = (mode_t)std::strtoul(cols[6].c_str(), nullptr, 10);
            fe.uid         = (uid_t)std::strtoul(cols[7].c_str(), nullptr, 10);
            fe.gid         = (gid_t)std::strtoul(cols[8].c_str(), nullptr, 10);
            fe.link_target = (cols.size() > 9) ? cols[9] : "";
            fe.is_exec     = !fe.is_dir && ((fe.mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);
            if (!fe.is_dir) {
                fe.ext = ext_lower(fe.name);
                fe.is_archive = is_archive_name(fe.name);
            }
            out.push_back(std::move(fe));
        }
        if (!saw_entries && !err_out.empty()) return false;
        err_out.clear();
        sort_entries(out, prefs.sort_by, prefs.sort_asc, prefs.folders_first);
        return true;
    }

    void run_privileged_raw(const std::string& account, const std::string& password,
                            bool use_sudo, const std::string& action_desc,
                            const std::string& inner_cmd,
                            std::function<void(bool auth_failed, const std::string& cleaned_out)> cb) {
        std::string acc = use_sudo ? current_username() : sysutil::trim(account);
        if (acc.empty()) acc = "root";
        std::string wrapped = "printf '__XL_AUTH_OK__\\n'\n" + inner_cmd;

        std::ostringstream sh;
        sh << "XL_ACC=" << sysutil::shell_quote(acc) << "\n"
           << "XL_PW=" << sysutil::shell_quote(password) << "\n"
           << "XL_WCMD=" << sysutil::shell_quote(wrapped) << "\n";
        if (use_sudo) {
            sh << "printf '%s\\n' \"$XL_PW\" | sudo -S -k -p '' /bin/sh -c \"$XL_WCMD\" 2>&1\n";
        } else {
            sh << "if ! command -v su >/dev/null 2>&1; then\n"
               << "  echo 'su not found'\n"
               << "elif command -v python3 >/dev/null 2>&1; then\n"
               << "  printf '%s\\n' \"$XL_PW\" | python3 -c '\n"
               << "import os, pty, select, sys\n"
               << "pw = sys.stdin.readline().rstrip(\"\\n\")\n"
               << "acc, cmd = sys.argv[1], sys.argv[2]\n"
               << "pid, fd = pty.fork()\n"
               << "if pid == 0:\n"
               << "    os.execvp(\"su\", [\"su\", acc, \"-c\", cmd])\n"
               << "sent = False\n"
               << "buf = bytearray()\n"
               << "out = bytearray()\n"
               << "while True:\n"
               << "    r, _, _ = select.select([fd], [], [], 15.0)\n"
               << "    if not r:\n"
               << "        break\n"
               << "    try:\n"
               << "        d = os.read(fd, 4096)\n"
               << "    except OSError:\n"
               << "        break\n"
               << "    if not d:\n"
               << "        break\n"
               << "    if not sent:\n"
               << "        buf.extend(d)\n"
               << "        low = buf.lower()\n"
               << "        if b\"password\" in low or b\": \" in low or low.rstrip().endswith(b\":\"):\n"
               << "            os.write(fd, (pw + \"\\n\").encode())\n"
               << "            sent = True\n"
               << "            buf.clear()\n"
               << "    else:\n"
               << "        out.extend(d)\n"
               << "os.waitpid(pid, 0)\n"
               << "sys.stdout.buffer.write(out)\n"
               << "' \"$XL_ACC\" \"$XL_WCMD\" 2>&1\n"
               << "else\n"
               << "  echo 'python3 is required for su password prompt'\n"
               << "fi\n";
        }

        begin_op("Authenticating (" + acc + ")...");
        wm().async.run(sh.str(), [this, action_desc, cb](const std::string& out) {
            bool auth_ok = (out.find("__XL_AUTH_OK__") != std::string::npos);
            std::string cleaned = out;
            auto pos = cleaned.find("__XL_AUTH_OK__");
            if (pos != std::string::npos) {
                cleaned = cleaned.substr(pos + std::strlen("__XL_AUTH_OK__"));
            }
            cleaned.erase(std::remove(cleaned.begin(), cleaned.end(), '\r'), cleaned.end());
            cleaned = sysutil::trim(cleaned);
            if (!auth_ok) {
                std::string err = cleaned.empty() ? "Authentication failed" : cleaned;
                end_op(err);
                if (cb) cb(true, err);
                return;
            }
            end_op(action_desc + " complete");
            if (cb) cb(false, cleaned);
        });
    }

    void run_privileged(const std::string& account, const std::string& password,
                        bool use_sudo, const std::string& action_desc,
                        const std::string& inner_cmd,
                        std::function<void(bool ok, bool auth_failed, const std::string& msg)> cb) {
        run_privileged_raw(account, password, use_sudo, action_desc, inner_cmd,
                           [this, action_desc, cb](bool auth_failed, const std::string& cleaned) {
            if (auth_failed) {
                if (cb) cb(false, true, cleaned);
                return;
            }
            bool ok = cleaned.empty() ||
                      (cleaned.find("Everything is Ok") != std::string::npos &&
                       cleaned.find("ERROR:") == std::string::npos &&
                       !is_perm_error(cleaned));
            std::string msg = ok ? (action_desc + " complete") : cleaned;
            status_msg = msg;
            if (on_state_changed) on_state_changed();
            if (cb) cb(ok, false, msg);
        });
    }
    
    void copy_or_move(const std::vector<std::string>& src_paths, const std::string& dest_dir,
                      bool is_move, std::function<void(bool ok, const std::string& msg)> cb) {
        if (src_paths.empty()) return;
        std::string ndst = normalize_path(dest_dir);
        for (const auto& sp : src_paths) {
            std::string nsp = normalize_path(sp);
            if (ndst == nsp || (nsp != "/" && ndst.rfind(nsp + "/", 0) == 0)) {
                end_op("Cannot copy/move a folder into itself");
                if (cb) cb(false, "Cannot copy/move a folder into itself");
                return;
            }
        }
        std::ostringstream sh;
        sh << "{\nset -e\n";
        int count = 0;
        for (const auto& sp : src_paths) {
            std::string bn = basename_of(sp);
            std::string dst = join_path(dest_dir, bn);
            if (is_move && normalize_path(sp) == normalize_path(dst)) continue;
            if (!is_move && normalize_path(parent_path(sp)) == normalize_path(dest_dir)) {
                dst = make_unique_dest(dest_dir, bn, true);
            } else {
                struct stat st{};
                if (lstat(dst.c_str(), &st) == 0 && !is_move) {
                    dst = make_unique_dest(dest_dir, bn, false);
                }
            }
            sh << (is_move ? "mv -f -- " : "cp -a -- ")
               << sysutil::shell_quote(sp) << " " << sysutil::shell_quote(dst) << "\n";
            count++;
        }
        sh << "} 2>&1\n";
        if (count == 0) {
            if (cb) cb(true, "");
            return;
        }
        std::string cmd = sh.str();
        std::string desc = is_move ? "Move items" : "Copy items";
        begin_op(is_move ? "Moving items..." : "Copying items...");
        wm().async.run(cmd, [this, is_move, desc, cmd, cb](const std::string& out) {
            if (!out.empty() && is_perm_error(out) && on_perm_denied) {
                end_op("Permission required");
                on_perm_denied(desc, cmd, cb);
                return;
            }
            std::string msg = out.empty()
                ? (is_move ? "Move complete" : "Copy complete")
                : sysutil::trim(out);
            end_op(msg);
            if (cb) cb(out.empty(), msg);
        });
    }

    void duplicate_items(const std::vector<std::string>& src_paths, const std::string& dir,
                         std::function<void(bool ok, const std::string& msg)> cb) {
        copy_or_move(src_paths, dir, false, std::move(cb));
    }

    void move_to_trash(const std::vector<std::string>& src_paths,
                       std::function<void(bool ok, const std::string& msg)> cb) {
        if (src_paths.empty()) return;
        std::string tf = trash_files_dir();
        std::string ti = trash_info_dir();
        std::ostringstream sh;
        sh << "{\n";
        sh << "if command -v gio >/dev/null 2>&1 && gio trash --";
        for (const auto& sp : src_paths) sh << " " << sysutil::shell_quote(sp);
        sh << " 2>/dev/null; then\n"
           << "  :\n"
           << "else\n"
           << "  mkdir -p " << sysutil::shell_quote(tf) << " " << sysutil::shell_quote(ti) << "\n"
           << "  TS=$(date +%Y-%m-%dT%H:%M:%S)\n";
        for (const auto& sp : src_paths) {
            std::string bn = basename_of(sp);
            sh << "  DST_NAME=" << sysutil::shell_quote(bn) << "\n"
               << "  N=1\n"
               << "  while [ -e " << sysutil::shell_quote(tf) << "/\"$DST_NAME\" ]; do\n"
               << "    DST_NAME=" << sysutil::shell_quote(bn) << "\".$N\"; N=$((N+1))\n"
               << "  done\n"
               << "  printf '[Trash Info]\\nPath=%s\\nDeletionDate=%s\\n' "
               << sysutil::shell_quote(sp) << " \"$TS\" > " << sysutil::shell_quote(ti) << "/\"$DST_NAME.trashinfo\"\n"
               << "  mv -f -- " << sysutil::shell_quote(sp) << " " << sysutil::shell_quote(tf) << "/\"$DST_NAME\"\n";
        }
        sh << "fi\n} 2>&1\n";
        std::string cmd = sh.str();
        begin_op("Moving to Trash...");
        wm().async.run(cmd, [this, cmd, cb](const std::string& out) {
            if (!out.empty() && is_perm_error(out) && on_perm_denied) {
                end_op("Permission required");
                on_perm_denied("Move to Trash", cmd, cb);
                return;
            }
            std::string msg = out.empty() ? "Moved to Trash" : sysutil::trim(out);
            end_op(msg);
            if (cb) cb(out.empty(), msg);
        });
    }

    void empty_trash(std::function<void(bool ok, const std::string& msg)> cb) {
        std::string tf = trash_files_dir();
        std::string ti = trash_info_dir();
        std::ostringstream sh;
        sh << "rm -rf -- " << sysutil::shell_quote(tf) << "/* " << sysutil::shell_quote(tf) << "/.[^.]* "
           << sysutil::shell_quote(ti) << "/* 2>&1 || true\n";
        std::string cmd = sh.str();
        begin_op("Emptying Trash...");
        wm().async.run(cmd, [this, cmd, cb](const std::string& out) {
            if (!out.empty() && is_perm_error(out) && on_perm_denied) {
                end_op("Permission required");
                on_perm_denied("Empty Trash", cmd, cb);
                return;
            }
            end_op("Trash emptied");
            if (cb) cb(true, "Trash emptied");
        });
    }

    void delete_permanently(const std::vector<std::string>& src_paths,
                            std::function<void(bool ok, const std::string& msg)> cb) {
        if (src_paths.empty()) return;
        std::ostringstream sh;
        sh << "rm -rf --";
        for (const auto& sp : src_paths) sh << " " << sysutil::shell_quote(sp);
        sh << " 2>&1";
        std::string cmd = sh.str();
        begin_op("Deleting permanently...");
        wm().async.run(cmd, [this, cmd, cb](const std::string& out) {
            if (!out.empty() && is_perm_error(out) && on_perm_denied) {
                end_op("Permission required");
                on_perm_denied("Delete permanently", cmd, cb);
                return;
            }
            std::string msg = out.empty() ? "Deleted" : sysutil::trim(out);
            end_op(msg);
            if (cb) cb(out.empty(), msg);
        });
    }

    void compute_dir_size(const std::string& path, std::function<void(const std::string&)> cb) {
        std::string cmd = "du -sh -- " + sysutil::shell_quote(path) + " 2>/dev/null | cut -f1";
        wm().async.run(cmd, [cb](const std::string& out) {
            if (cb) cb(sysutil::trim(out));
        });
    }

    // ---- 7-Zip Agent
    void compress_7z(const std::string& base_dir, const std::vector<std::string>& item_names,
                     const std::string& out_archive_path, const std::string& format, int level,
                     const std::string& password, bool encrypt_headers,
                     std::function<void(bool ok, const std::string& msg)> cb) {
        std::string bin = find_7z_bin();
        if (bin.empty()) {
            end_op("7z / 7zz / 7za not installed");
            if (cb) cb(false, "7z not found");
            return;
        }
        std::ostringstream sh;
        sh << "{ cd " << sysutil::shell_quote(base_dir) << " && ";
        if (format == "tar.gz" || format == "tar.xz") {
            std::string inner_tar = out_archive_path + ".tmp.tar";
            std::string comp_fmt = (format == "tar.gz") ? "gzip" : "xz";
            sh << bin << " a -y -ttar " << sysutil::shell_quote(inner_tar);
            for (const auto& nm : item_names) sh << " " << sysutil::shell_quote(nm);
            sh << " && " << bin << " a -y -t" << comp_fmt << " -mx=" << level
               << " " << sysutil::shell_quote(out_archive_path) << " " << sysutil::shell_quote(inner_tar)
               << " && rm -f -- " << sysutil::shell_quote(inner_tar);
        } else {
            sh << bin << " a -y -t" << format << " -mx=" << level;
            if (!password.empty()) {
                sh << " -p" << sysutil::shell_quote(password);
                if (encrypt_headers && format == "7z") sh << " -mhe=on";
            }
            sh << " " << sysutil::shell_quote(out_archive_path);
            for (const auto& nm : item_names) sh << " " << sysutil::shell_quote(nm);
        }
        sh << "; } 2>&1";
        std::string cmd = sh.str();
        begin_op("Compressing with 7-Zip...");
        wm().async.run(cmd, [this, cmd, cb, out_archive_path](const std::string& out) {
            bool ok = (access(out_archive_path.c_str(), F_OK) == 0) && out.find("ERROR:") == std::string::npos;
            if (!ok && is_perm_error(out) && on_perm_denied) {
                end_op("Permission required");
                on_perm_denied("Compress " + basename_of(out_archive_path), cmd, cb);
                return;
            }
            std::string msg = ok ? ("Created " + basename_of(out_archive_path)) : sysutil::trim(out);
            end_op(msg);
            if (cb) cb(ok, msg);
        });
    }

    void extract_7z(const std::string& archive_path, const std::string& dest_dir, bool into_subdir,
                    std::function<void(bool ok, const std::string& msg)> cb) {
        std::string bin = find_7z_bin();
        if (bin.empty()) {
            end_op("7z / 7zz / 7za not installed");
            if (cb) cb(false, "7z not found");
            return;
        }
        std::string target = into_subdir
            ? join_path(dest_dir, archive_stem(basename_of(archive_path)))
            : dest_dir;
        std::ostringstream sh;
        sh << "{ mkdir -p " << sysutil::shell_quote(target) << " && "
           << bin << " x -y -o" << sysutil::shell_quote(target)
           << " " << sysutil::shell_quote(archive_path) << "; } 2>&1";
        std::string cmd = sh.str();
        begin_op("Extracting with 7-Zip...");
        wm().async.run(cmd, [this, cmd, cb](const std::string& out) {
            bool ok = (out.find("Everything is Ok") != std::string::npos) ||
                      (out.find("ERROR:") == std::string::npos && !is_perm_error(out));
            if (!ok && is_perm_error(out) && on_perm_denied) {
                end_op("Permission required");
                on_perm_denied("Extract archive", cmd, cb);
                return;
            }
            std::string msg = ok ? "Extraction complete" : "Extraction failed";
            end_op(msg);
            if (cb) cb(ok, msg);
        });
    }

    void extract_7z_entries(const std::string& archive_path, const std::vector<std::string>& rel_items,
                            const std::string& dest_dir,
                            std::function<void(bool ok, const std::string& msg)> cb) {
        std::string bin = find_7z_bin();
        if (bin.empty()) { if (cb) cb(false, "7z not found"); return; }
        std::ostringstream sh;
        sh << "{ mkdir -p " << sysutil::shell_quote(dest_dir) << " && "
           << bin << " x -y -o" << sysutil::shell_quote(dest_dir)
           << " " << sysutil::shell_quote(archive_path);
        for (const auto& r : rel_items) sh << " " << sysutil::shell_quote(r);
        sh << "; } 2>&1";
        std::string cmd = sh.str();
        begin_op("Extracting selected items...");
        wm().async.run(cmd, [this, cmd, cb](const std::string& out) {
            bool ok = (out.find("Everything is Ok") != std::string::npos) ||
                      (out.find("ERROR:") == std::string::npos && !is_perm_error(out));
            if (!ok && is_perm_error(out) && on_perm_denied) {
                end_op("Permission required");
                on_perm_denied("Extract selected items", cmd, cb);
                return;
            }
            std::string msg = ok ? "Extracted selection" : "Extraction failed";
            end_op(msg);
            if (cb) cb(ok, msg);
        });
    }

    void test_7z(const std::string& archive_path,
                 std::function<void(bool ok, const std::string& msg)> cb) {
        std::string bin = find_7z_bin();
        if (bin.empty()) { if (cb) cb(false, "7z not found"); return; }
        std::string cmd = bin + " t -y " + sysutil::shell_quote(archive_path) + " 2>&1";
        begin_op("Testing archive...");
        wm().async.run(cmd, [this, cb](const std::string& out) {
            bool ok = out.find("Everything is Ok") != std::string::npos;
            std::string msg = ok ? "Archive test passed (OK)" : "Archive test failed or encrypted";
            end_op(msg);
            if (cb) cb(ok, msg);
        });
    }

    void list_7z(const std::string& archive_path,
                 std::function<void(bool ok, std::vector<FileEntry>)> cb) {
        std::string bin = find_7z_bin();
        if (bin.empty()) { if (cb) cb(false, {}); return; }
        std::string cmd = bin + " l -slt -y " + sysutil::shell_quote(archive_path) + " 2>&1";
        begin_op("Reading archive...");
        wm().async.run(cmd, [this, archive_path, cb](const std::string& out) {
            std::vector<FileEntry> entries;
            std::istringstream ss(out);
            std::string line;
            bool in_blocks = false;
            FileEntry cur;
            bool has_cur = false;

            auto flush_cur = [&]() {
                if (!has_cur || cur.archive_rel.empty()) { has_cur = false; cur = FileEntry{}; return; }
                cur.name = cur.archive_rel;
                cur.full_path = archive_path;
                if (!cur.is_dir) cur.ext = ext_lower(cur.name);
                entries.push_back(std::move(cur));
                cur = FileEntry{};
                has_cur = false;
            };

            while (std::getline(ss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line == "----------") { in_blocks = true; continue; }
                if (!in_blocks) continue;
                if (line.empty()) { flush_cur(); continue; }
                auto eq = line.find(" = ");
                if (eq == std::string::npos) continue;
                std::string k = line.substr(0, eq);
                std::string v = line.substr(eq + 3);
                if (k == "Path") {
                    cur.archive_rel = v;
                    has_cur = true;
                } else if (k == "Folder") {
                    cur.is_dir = (v == "+");
                } else if (k == "Attributes") {
                    if (!v.empty() && v[0] == 'D') cur.is_dir = true;
                } else if (k == "Size") {
                    cur.size = (uint64_t)std::strtoull(v.c_str(), nullptr, 10);
                } else if (k == "Modified") {
                    struct tm tmv{};
                    if (std::sscanf(v.c_str(), "%d-%d-%d %d:%d:%d",
                                    &tmv.tm_year, &tmv.tm_mon, &tmv.tm_mday,
                                    &tmv.tm_hour, &tmv.tm_min, &tmv.tm_sec) >= 5) {
                        tmv.tm_year -= 1900;
                        tmv.tm_mon  -= 1;
                        tmv.tm_isdst = -1;
                        cur.mtime = mktime(&tmv);
                    }
                }
            }
            flush_cur();
            end_op(entries.empty() ? "Archive empty or unsupported" : ("Loaded " + std::to_string(entries.size()) + " items"));
            if (cb) cb(!entries.empty(), std::move(entries));
        });
    }
};

// ------------------------------------------------------------------ Async Thumbnail Cache
class ThumbCache {
    std::unordered_map<std::string, SharedSurface> mem;
    std::unordered_set<std::string> pending;

    static std::string cache_dir() {
        const char* xdg = getenv("XDG_CACHE_HOME");
        std::string base = (xdg && *xdg) ? std::string(xdg) : (home_dir() + "/.cache");
        mkdir(base.c_str(), 0755);
        std::string xl = base + "/xlight";
        mkdir(xl.c_str(), 0755);
        std::string td = xl + "/thumbs";
        mkdir(td.c_str(), 0755);
        return td;
    }

    static std::string hash_key(const std::string& key) {
        uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : key) { h ^= c; h *= 1099511628211ULL; }
        char buf[32];
        std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
        return std::string(buf);
    }

    static SharedSurface load_png_scaled(const std::string& path, int sz) {
        cairo_surface_t* raw = cairo_image_surface_create_from_png(path.c_str());
        if (!raw || cairo_surface_status(raw) != CAIRO_STATUS_SUCCESS) {
            if (raw) cairo_surface_destroy(raw);
            return {};
        }
        return wrap_surface(sysutil::scale_surface_hq(raw, sz, sz));
    }

public:
    std::function<void()> on_thumb_ready;

    SharedSurface lookup_or_request(const FileEntry& fe, int target_sz) {
        if (fe.is_dir || fe.size > 512ULL * 1024 * 1024) return {};
        if (!is_image_ext(fe.ext) && !is_video_ext(fe.ext)) return {};

        std::string key = fe.full_path + "|" + std::to_string((long long)fe.mtime) + "|" + std::to_string(target_sz);
        auto it = mem.find(key);
        if (it != mem.end()) return it->second;

        if (mem.size() > 400) mem.clear();

        if (fe.ext == "svg") {
            SharedSurface s = wrap_surface(ui::load_svg_icon(fe.full_path, target_sz));
            if (s) mem[key] = s;
            return s;
        }
        if (fe.ext == "png" && fe.size <= 4ULL * 1024 * 1024) {
            SharedSurface s = load_png_scaled(fe.full_path, target_sz);
            if (s) mem[key] = s;
            return s;
        }

        std::string thumb_png = cache_dir() + "/" + hash_key(fe.full_path + "|" + std::to_string((long long)fe.mtime)) + ".png";
        if (access(thumb_png.c_str(), R_OK) == 0) {
            SharedSurface s = load_png_scaled(thumb_png, target_sz);
            if (s) { mem[key] = s; return s; }
        }

        if (pending.count(key)) return {};
        pending.insert(key);

        std::string qsrc = sysutil::shell_quote(fe.full_path);
        std::string qdst = sysutil::shell_quote(thumb_png);
        std::ostringstream sh;
        if (is_video_ext(fe.ext)) {
            sh << "if command -v ffmpegthumbnailer >/dev/null 2>&1; then "
               << "ffmpegthumbnailer -i " << qsrc << " -o " << qdst << " -s 128 2>/dev/null; "
               << "elif command -v ffmpeg >/dev/null 2>&1; then "
               << "ffmpeg -y -ss 00:00:02 -i " << qsrc << " -vframes 1 -vf scale=128:-1 " << qdst << " 2>/dev/null; fi";
        } else {
            sh << "if command -v magick >/dev/null 2>&1; then "
               << "magick " << qsrc << "[0] -thumbnail 128x128 " << qdst << " 2>/dev/null; "
               << "elif command -v convert >/dev/null 2>&1; then "
               << "convert " << qsrc << "[0] -thumbnail 128x128 " << qdst << " 2>/dev/null; "
               << "elif command -v ffmpeg >/dev/null 2>&1; then "
               << "ffmpeg -y -i " << qsrc << " -vf scale=128:-1 " << qdst << " 2>/dev/null; "
               << "elif command -v python3 >/dev/null 2>&1; then "
               << "python3 -c \"from PIL import Image; im=Image.open(" << qsrc << "); im.thumbnail((128,128)); im.save(" << qdst << ",'PNG')\" 2>/dev/null; fi";
        }
        wm().async.run(sh.str(), [this, key, thumb_png, target_sz](const std::string&) {
            pending.erase(key);
            if (access(thumb_png.c_str(), R_OK) == 0) {
                if (SharedSurface s = load_png_scaled(thumb_png, target_sz)) {
                    mem[key] = s;
                    if (on_thumb_ready) on_thumb_ready();
                }
            }
        });
        return {};
    }
};

} // namespace xfiles
