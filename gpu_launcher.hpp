#pragma once
// gpu_launcher.hpp - Shared device-agnostic desktop/app lookup and per-process GPU
// launch helpers above graphics_manager.hpp. Zero X11 dependency so both Xlight UI
// modules and the standalone xlight-gpu-launch CLI share identical logic.

#include "graphics_manager.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace xlight::graphics::launcher {

struct DesktopGpuEntry {
    std::string desktop_id;
    std::string app_id; // "user:<desktop_id>" or "system:<desktop_id>"
    std::string name;
    std::string exec_raw;
    std::string wm_class;
    bool is_user = false;
    bool terminal = false;
    bool prefers_non_default_gpu = false;
};

struct LaunchCommandResult {
    LaunchPlan plan;
    std::string shell_command;
    std::string matched_app_id;
    bool running_instance_detected = false;
    std::string warning;
};

inline std::string quote_shell(const std::string& s) {
    std::string r = "'";
    for (char c : s) r += (c == '\'') ? "'\\''" : std::string(1, c);
    r += "'";
    return r;
}

inline std::string build_shell_command(const LaunchPlan& plan) {
    std::string cmd;
    if (!plan.env_unset.empty() || !plan.env_overrides.empty()) {
        cmd = "env";
        for (const auto& k : plan.env_unset) {
            cmd += " -u " + quote_shell(k);
        }
        for (const auto& kv : plan.env_overrides) {
            cmd += " " + kv.first + "=" + quote_shell(kv.second);
        }
        cmd += " ";
    }
    cmd += quote_shell(plan.exec_path);
    for (const auto& a : plan.args) cmd += " " + quote_shell(a);
    return cmd;
}

inline std::string path_basename_lower(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    std::string b = (slash == std::string::npos) ? path : path.substr(slash + 1);
    return detail::to_lower(detail::trim(b));
}

inline bool is_generic_wrapper_binary(const std::string& base_lower) {
    return base_lower.empty() || base_lower == "sh" || base_lower == "bash" ||
           base_lower == "dash" || base_lower == "zsh" || base_lower == "env" ||
           base_lower == "xdg-open" || base_lower == "switcherooctl" ||
           base_lower == "xlight-gpu-launch" || base_lower == "flatpak" ||
           base_lower == "snap";
}

inline std::vector<std::string> tokenize_exec_line(const std::string& raw) {
    std::vector<std::string> tokens;
    std::string cur;
    bool in_single = false, in_double = false, escaped = false, has_tok = false;
    for (char ch : raw) {
        if (escaped) { cur.push_back(ch); escaped = false; has_tok = true; continue; }
        if (in_single) {
            if (ch == '\'') in_single = false;
            else cur.push_back(ch);
            has_tok = true;
            continue;
        }
        if (in_double) {
            if (ch == '\\') escaped = true;
            else if (ch == '"') in_double = false;
            else cur.push_back(ch);
            has_tok = true;
            continue;
        }
        if (ch == '\\') { escaped = true; has_tok = true; }
        else if (ch == '\'') { in_single = true; has_tok = true; }
        else if (ch == '"') { in_double = true; has_tok = true; }
        else if (std::isspace(static_cast<unsigned char>(ch))) {
            if (has_tok) { tokens.push_back(std::move(cur)); cur.clear(); has_tok = false; }
        } else {
            cur.push_back(ch);
            has_tok = true;
        }
    }
    if (has_tok) tokens.push_back(std::move(cur));
    return tokens;
}

inline std::vector<std::string> expand_desktop_exec_argv(const std::string& exec_raw,
                                                         const std::vector<std::string>& targets = {}) {
    std::vector<std::string> raw_tokens = tokenize_exec_line(exec_raw);
    std::vector<std::string> argv;
    for (const auto& tok : raw_tokens) {
        if (tok == "%u" || tok == "%f") {
            if (!targets.empty()) argv.push_back(targets.front());
            continue;
        }
        if (tok == "%U" || tok == "%F") {
            for (const auto& t : targets) argv.push_back(t);
            continue;
        }
        if (tok.size() == 2 && tok[0] == '%' && tok[1] != '%') continue;
        std::string expanded;
        for (size_t i = 0; i < tok.size(); ++i) {
            if (tok[i] == '%' && i + 1 < tok.size()) {
                const char code = tok[i + 1];
                if (code == '%') expanded.push_back('%');
                else if ((code == 'u' || code == 'f') && !targets.empty()) expanded += targets.front();
                ++i;
            } else {
                expanded.push_back(tok[i]);
            }
        }
        if (!expanded.empty()) argv.push_back(std::move(expanded));
    }
    return argv;
}

inline std::string first_non_env_binary(const std::string& cmd_line) {
    const auto tokens = tokenize_exec_line(cmd_line);
    for (size_t i = 0; i < tokens.size(); ++i) {
        const std::string& t = tokens[i];
        if (i == 0 && (path_basename_lower(t) == "env" || path_basename_lower(t) == "xlight-gpu-launch")) continue;
        if (t.find('=') != std::string::npos && !t.empty() && t[0] != '/') continue;
        if (!t.empty() && t[0] == '-') continue;
        return t;
    }
    return {};
}

inline std::optional<DesktopGpuEntry> parse_desktop_file(const std::filesystem::path& path,
                                                         bool is_user) {
    std::ifstream in(path);
    if (!in) return std::nullopt;
    bool in_entry = false, hidden = false, is_app = false;
    DesktopGpuEntry e;
    e.desktop_id = path.filename().string();
    e.app_id = std::string(is_user ? "user:" : "system:") + e.desktop_id;
    e.is_user = is_user;
    std::string line;
    while (std::getline(in, line)) {
        line = detail::trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') { in_entry = (line == "[Desktop Entry]"); continue; }
        if (!in_entry) continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = detail::trim(line.substr(0, eq));
        const std::string v = detail::trim(line.substr(eq + 1));
        if (k == "Type") is_app = (v == "Application");
        else if (k == "Name" && e.name.empty()) e.name = v;
        else if (k == "Exec" && e.exec_raw.empty()) e.exec_raw = v;
        else if (k == "StartupWMClass") e.wm_class = v;
        else if (k == "Terminal" && detail::to_lower(v) == "true") e.terminal = true;
        else if ((k == "NoDisplay" || k == "Hidden") && detail::to_lower(v) == "true") hidden = true;
        else if ((k == "PrefersNonDefaultGPU" || k == "X-KDE-RunOnDiscreteGpu") &&
                 detail::to_lower(v) == "true") e.prefers_non_default_gpu = true;
    }
    if (!is_app || hidden || e.exec_raw.empty()) return std::nullopt;
    return e;
}

inline std::vector<DesktopGpuEntry> load_desktop_gpu_entries() {
    std::vector<DesktopGpuEntry> result;
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    std::vector<std::pair<std::filesystem::path, bool>> dirs;
    if (xdg && *xdg) dirs.emplace_back(std::filesystem::path(xdg) / "applications", true);
    else if (home && *home) dirs.emplace_back(std::filesystem::path(home) / ".local/share/applications", true);
    dirs.emplace_back("/usr/local/share/applications", false);
    dirs.emplace_back("/usr/share/applications", false);

    std::vector<std::string> seen_ids;
    std::error_code ec;
    for (const auto& [dir, is_user] : dirs) {
        if (!std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (ec) break;
            const std::string fn = entry.path().filename().string();
            if (fn.size() < 9 || fn.substr(fn.size() - 8) != ".desktop") continue;
            if (std::find(seen_ids.begin(), seen_ids.end(), fn) != seen_ids.end()) continue;
            if (auto parsed = parse_desktop_file(entry.path(), is_user)) {
                seen_ids.push_back(fn);
                result.push_back(std::move(*parsed));
            }
        }
    }
    return result;
}

inline std::optional<DesktopGpuEntry> find_desktop_by_id(const std::string& desktop_id) {
    if (desktop_id.empty() || desktop_id.find('/') != std::string::npos ||
        desktop_id.find("..") != std::string::npos) return std::nullopt;
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    std::vector<std::pair<std::filesystem::path, bool>> dirs;
    if (xdg && *xdg) dirs.emplace_back(std::filesystem::path(xdg) / "applications", true);
    else if (home && *home) dirs.emplace_back(std::filesystem::path(home) / ".local/share/applications", true);
    dirs.emplace_back("/usr/local/share/applications", false);
    dirs.emplace_back("/usr/share/applications", false);
    std::error_code ec;
    for (const auto& [dir, is_user] : dirs) {
        const auto p = dir / desktop_id;
        if (std::filesystem::is_regular_file(p, ec)) {
            if (auto parsed = parse_desktop_file(p, is_user)) return parsed;
        }
    }
    return std::nullopt;
}

inline std::optional<std::filesystem::path> resolve_executable_in_path(const std::string& bin) {
    if (bin.empty()) return std::nullopt;
    std::error_code ec;
    if (bin.find('/') != std::string::npos) {
        std::filesystem::path p(bin);
        if (std::filesystem::exists(p, ec)) return p;
        return std::nullopt;
    }
    const char* path_env = std::getenv("PATH");
    if (!path_env || !*path_env) return std::nullopt;
    std::istringstream iss(path_env);
    std::string dir;
    while (std::getline(iss, dir, ':')) {
        if (dir.empty()) continue;
        std::filesystem::path cand = std::filesystem::path(dir) / bin;
        if (::access(cand.c_str(), X_OK) == 0) return cand;
    }
    return std::nullopt;
}

inline std::filesystem::path canonical_or_self(const std::filesystem::path& p) {
    std::error_code ec;
    auto c = std::filesystem::weakly_canonical(p, ec);
    return ec ? p : c;
}

// Inspect a small shell wrapper script (without executing it) for `exec ...`
// target binaries so launching the underlying binary (e.g. /opt/app/bin) still
// matches the .desktop entry pointing to its /usr/bin/* wrapper script.
inline std::vector<std::filesystem::path> extract_wrapper_exec_targets(
    const std::filesystem::path& script_path) {
    std::vector<std::filesystem::path> targets;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(script_path, ec)) return targets;
    const auto sz = std::filesystem::file_size(script_path, ec);
    if (ec || sz == 0 || sz > 32768) return targets;
    std::ifstream in(script_path);
    if (!in) return targets;
    std::string first_line;
    if (!std::getline(in, first_line) || first_line.rfind("#!", 0) != 0) return targets;

    const std::filesystem::path script_dir = script_path.parent_path();
    std::string line;
    while (std::getline(in, line)) {
        std::string t = detail::trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t.rfind("exec ", 0) != 0) continue;
        const auto toks = tokenize_exec_line(t.substr(5));
        for (size_t i = 0; i < toks.size(); ++i) {
            const std::string& tok = toks[i];
            if (tok == "-a" && i + 1 < toks.size()) { ++i; continue; }
            if (!tok.empty() && tok[0] == '-') continue;
            if (tok.find('=') != std::string::npos && tok[0] != '/') continue;
            if (tok.empty() || tok[0] == '<' || tok[0] == '>') break;
            std::string expanded = tok;
            for (const std::string var : {"$HERE/", "${HERE}/"}) {
                if (expanded.rfind(var, 0) == 0) {
                    expanded = (script_dir / expanded.substr(var.size())).string();
                    break;
                }
            }
            if (!expanded.empty() && expanded[0] == '/' && expanded.find('$') == std::string::npos) {
                std::filesystem::path tp(expanded);
                if (std::filesystem::exists(tp, ec)) {
                    targets.push_back(canonical_or_self(tp));
                }
            }
            break;
        }
    }
    return targets;
}

inline std::vector<std::filesystem::path> collect_executable_identities(const std::string& bin) {
    std::vector<std::filesystem::path> out;
    auto push_unique = [&](const std::filesystem::path& p) {
        if (p.empty()) return;
        if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    };
    auto resolved = resolve_executable_in_path(bin);
    if (!resolved) return out;
    const auto canon = canonical_or_self(*resolved);
    push_unique(canon);
    for (const auto& t : extract_wrapper_exec_targets(canon)) {
        push_unique(t);
    }
    if (*resolved != canon) {
        for (const auto& t : extract_wrapper_exec_targets(*resolved)) {
            push_unique(t);
        }
    }
    return out;
}

inline std::optional<DesktopGpuEntry> match_desktop_entry(
    const std::string& command_line,
    const std::string& wm_class_hint = {},
    const std::vector<DesktopGpuEntry>& entries = load_desktop_gpu_entries()) {
    const std::string bin_raw = first_non_env_binary(command_line);
    const std::string bin_base = path_basename_lower(bin_raw);
    const std::string cls_low = detail::to_lower(detail::trim(wm_class_hint));
    if (!bin_base.empty() && !is_generic_wrapper_binary(bin_base)) {
        // 1. Direct basename match (fastest path).
        for (const auto& e : entries) {
            if (path_basename_lower(first_non_env_binary(e.exec_raw)) == bin_base) return e;
        }
        // 2. Canonical symlink / shell-wrapper target match (e.g. /opt/app/bin
        //    vs /usr/bin/app-stable wrapper, or PATH aliases sharing realpath).
        const auto target_ids = collect_executable_identities(bin_raw);
        if (!target_ids.empty()) {
            for (const auto& e : entries) {
                const std::string e_bin = first_non_env_binary(e.exec_raw);
                if (e_bin.empty() || is_generic_wrapper_binary(path_basename_lower(e_bin))) continue;
                const auto entry_ids = collect_executable_identities(e_bin);
                for (const auto& tid : target_ids) {
                    if (std::find(entry_ids.begin(), entry_ids.end(), tid) != entry_ids.end()) {
                        return e;
                    }
                }
            }
        }
        // 3. Desktop-file stem fallback (e.g. `foo-bar` -> `foo-bar.desktop`).
        for (const auto& e : entries) {
            if (e.desktop_id.size() > 8) {
                const std::string stem = detail::to_lower(e.desktop_id.substr(0, e.desktop_id.size() - 8));
                if (stem == bin_base) return e;
            }
        }
    }
    if (!cls_low.empty()) {
        for (const auto& e : entries) {
            if (!e.wm_class.empty() && detail::to_lower(e.wm_class) == cls_low) return e;
        }
    }
    return std::nullopt;
}

inline bool is_binary_running_for_user(const std::string& executable_or_name) {
    const std::string target = path_basename_lower(executable_or_name);
    if (is_generic_wrapper_binary(target)) return false;
    DIR* proc = ::opendir("/proc");
    if (!proc) return false;
    const unsigned long uid = static_cast<unsigned long>(::geteuid());
    const pid_t self = ::getpid();
    bool found = false;
    while (dirent* ent = ::readdir(proc)) {
        const char* name = ent->d_name;
        if (!name[0] || !std::isdigit(static_cast<unsigned char>(name[0]))) continue;
        char* endp = nullptr;
        const long pid = std::strtol(name, &endp, 10);
        if (!endp || *endp != '\0' || pid <= 0 || static_cast<pid_t>(pid) == self) continue;

        const std::string base = std::string("/proc/") + name;
        std::ifstream status_in(base + "/status");
        if (!status_in) continue;
        std::string line;
        bool same_uid = false;
        while (std::getline(status_in, line)) {
            if (line.rfind("Uid:", 0) == 0) {
                unsigned long r = 0, e = 0;
                if (std::sscanf(line.c_str() + 4, "%lu %lu", &r, &e) == 2 && (r == uid || e == uid)) {
                    same_uid = true;
                }
                break;
            }
        }
        if (!same_uid) continue;

        const std::string comm = detail::to_lower(detail::read_small_file(base + "/comm", 128));
        if (comm == target) { found = true; break; }
        std::error_code ec;
        const auto exe = std::filesystem::read_symlink(base + "/exe", ec);
        if (!ec && path_basename_lower(exe.string()) == target) { found = true; break; }
    }
    ::closedir(proc);
    return found;
}

inline std::optional<std::string> resolve_default_desktop_for_target(const std::string& arg) {
    if (arg.empty()) return std::nullopt;
    const size_t scheme_end = arg.find("://");
    std::string mime;
    if (scheme_end != std::string::npos && scheme_end > 0) {
        const std::string scheme = detail::to_lower(arg.substr(0, scheme_end));
        bool valid_scheme = std::isalpha(static_cast<unsigned char>(scheme[0])) != 0;
        for (char c : scheme) {
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.')) {
                valid_scheme = false;
                break;
            }
        }
        if (valid_scheme) mime = "x-scheme-handler/" + scheme;
    }
    if (mime.empty()) {
        struct stat st{};
        if (::stat(arg.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) return std::nullopt;
        const auto ft = run_probe_bounded({"xdg-mime", "query", "filetype", arg}, 1500, 1024);
        if (ft.status != ProbeStatus::Succeeded) return std::nullopt;
        mime = detail::trim(ft.output);
        if (mime.empty() || mime == "inode/directory") return std::nullopt;
    }
    const auto def = run_probe_bounded({"xdg-mime", "query", "default", mime}, 1500, 1024);
    if (def.status != ProbeStatus::Succeeded) return std::nullopt;
    const std::string desktop = detail::trim(def.output);
    if (desktop.size() < 9 || desktop.substr(desktop.size() - 8) != ".desktop" ||
        desktop.find('/') != std::string::npos || desktop.find("..") != std::string::npos) {
        return std::nullopt;
    }
    return desktop;
}

inline std::string find_gpu_launcher_binary() {
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        std::string self_path(buf, static_cast<size_t>(n));
        const std::string del = " (deleted)";
        if (self_path.size() > del.size() &&
            self_path.compare(self_path.size() - del.size(), del.size(), del) == 0) {
            self_path.erase(self_path.size() - del.size());
        }
        const auto beside = std::filesystem::path(self_path).parent_path() / "xlight-gpu-launch";
        if (::access(beside.c_str(), X_OK) == 0) return beside.string();
    }
    if (::access("/usr/local/bin/xlight-gpu-launch", X_OK) == 0) return "/usr/local/bin/xlight-gpu-launch";
    return {};
}

inline std::string wrap_shell_command_with_gpu_launcher(const std::string& raw_cmd) {
    const std::string launcher = find_gpu_launcher_binary();
    if (launcher.empty()) return raw_cmd;
    return quote_shell(launcher) + " --sh " + quote_shell(raw_cmd);
}

inline std::string wrap_argv_with_gpu_launcher(const std::vector<std::string>& argv) {
    if (argv.empty()) return {};
    const std::string launcher = find_gpu_launcher_binary();
    std::string cmd;
    if (!launcher.empty()) cmd = quote_shell(launcher) + " --";
    for (const auto& a : argv) {
        if (!cmd.empty()) cmd.push_back(' ');
        cmd += quote_shell(a);
    }
    return cmd;
}

inline std::optional<AppGpuPreference> lookup_override_with_fallback(
    const AppPreferenceStore& store,
    const DesktopGpuEntry& entry) {
    if (auto exact = store.find(entry.app_id)) return exact;
    const std::string alt = std::string(entry.is_user ? "system:" : "user:") + entry.desktop_id;
    return store.find(alt);
}

inline LaunchCommandResult resolve_command_launch(
    const std::string& raw_cmd,
    const std::string& wm_class_hint,
    const AppPreferenceStore& store,
    const std::vector<GpuDevice>& gpus,
    const SwitcherooStatus& switcheroo) {
    LaunchCommandResult res;
    std::optional<AppGpuPreference> ov;
    bool prefers_dgpu = false;
    std::string target_bin = first_non_env_binary(raw_cmd);
    if (auto entry = match_desktop_entry(raw_cmd, wm_class_hint)) {
        res.matched_app_id = entry->app_id;
        ov = lookup_override_with_fallback(store, *entry);
        prefers_dgpu = entry->prefers_non_default_gpu;
        if (target_bin.empty()) target_bin = first_non_env_binary(entry->exec_raw);
    }
    res.plan = build_effective_launch_plan(
        ov, prefers_dgpu, store.default_policy(), store.default_policy_pci(),
        gpus, switcheroo, "/bin/sh", {"-c", raw_cmd}, true);
    res.shell_command = res.plan.allowed ? build_shell_command(res.plan) : raw_cmd;
    if (res.plan.effective_method != OffloadMethod::SystemDefault &&
        !target_bin.empty() && is_binary_running_for_user(target_bin)) {
        res.running_instance_detected = true;
        res.warning = "An instance of '" + path_basename_lower(target_bin) +
                      "' is already running. Close all of its windows and relaunch for the new GPU to apply.";
    }
    return res;
}

// Process-wide cache updated asynchronously by Xlight so UI launches do not stall.
struct CachedGpuState {
    std::vector<GpuDevice> gpus;
    SwitcherooStatus switcheroo;
    AppPreferenceStore store;
    unsigned long long generation = 0;

    void refresh_local() {
        store.load();
        gpus = discover_gpus();
        apply_switcheroo_roles(gpus, switcheroo);
    }
};

inline CachedGpuState& cached_gpu_state() {
    static CachedGpuState state;
    return state;
}

} // namespace xlight::graphics::launcher