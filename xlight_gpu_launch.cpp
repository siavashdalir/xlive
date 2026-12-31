// xlight_gpu_launch.cpp - Device-agnostic GPU launch wrapper & session env sync for Xlight.
// Reads ~/.config/xlight/gpu-preferences.conf.
//
// Usage:
//   xlight-gpu-launch --sync-session [--explain]
//   xlight-gpu-launch --print-session-env
//   xlight-gpu-launch [--explain] [--gpu default|power_saving|high_performance|PCI] [--] CMD [ARGS...]
//   xlight-gpu-launch [--explain] [--gpu ...] --sh "shell command"

#include "gpu_launcher.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

namespace g = xlight::graphics;
namespace gl = xlight::graphics::launcher;

static void print_usage(const char* argv0) {
    std::cerr << "Usage:\n"
              << "  " << argv0 << " --sync-session [--explain]\n"
              << "  " << argv0 << " --print-session-env\n"
              << "  " << argv0 << " [--explain] [--gpu default|power_saving|high_performance|0000:XX:XX.X] [--] CMD [ARGS...]\n"
              << "  " << argv0 << " [--explain] [--gpu ...] --sh \"SHELL_CMD\"\n";
}

static int exec_plan(const g::LaunchPlan& plan) {
    for (const auto& k : plan.env_unset) {
        if (::unsetenv(k.c_str()) != 0) {
            std::cerr << "xlight-gpu-launch: unsetenv(" << k << ") failed\n";
            return 1;
        }
    }
    for (const auto& kv : plan.env_overrides) {
        if (::setenv(kv.first.c_str(), kv.second.c_str(), 1) != 0) {
            std::cerr << "xlight-gpu-launch: setenv(" << kv.first << ") failed\n";
            return 1;
        }
    }
    std::vector<char*> cargv;
    cargv.reserve(plan.args.size() + 2);
    cargv.push_back(const_cast<char*>(plan.exec_path.c_str()));
    for (const auto& a : plan.args) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);
    ::execvp(cargv[0], cargv.data());
    std::cerr << "xlight-gpu-launch: failed to exec '" << plan.exec_path
              << "': " << std::strerror(errno) << "\n";
    return 127;
}

int main(int argc, char** argv) {
    bool explain = false;
    bool shell_mode = false;
    bool sync_session = false;
    bool print_session_env = false;
    std::string gpu_arg;
    int i = 1;
    for (; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--") { ++i; break; }
        if (a == "-h" || a == "--help") { print_usage(argv[0]); return 0; }
        if (a == "--explain") { explain = true; continue; }
        if (a == "--sync-session") { sync_session = true; continue; }
        if (a == "--print-session-env") { print_session_env = true; continue; }
        if (a == "--sh") { shell_mode = true; ++i; break; }
        if (a == "--gpu" && i + 1 < argc) { gpu_arg = argv[++i]; continue; }
        if (a.rfind("--gpu=", 0) == 0) { gpu_arg = a.substr(6); continue; }
        break;
    }
    if (!sync_session && !print_session_env && i >= argc) { print_usage(argv[0]); return 2; }

    g::AppPreferenceStore store;
    store.load();
    auto gpus = g::discover_gpus();
    const size_t usable = static_cast<size_t>(std::count_if(gpus.begin(), gpus.end(),
        [](const g::GpuDevice& d) {
            return !d.bound_driver.empty() && d.has_render_node && d.render_node_accessible;
        }));
    g::SwitcherooStatus sw;
    if (usable >= 2) {
        sw = g::query_switcheroo_control(gpus);
        g::apply_switcheroo_roles(gpus, sw);
    }

    const bool was_explicit = store.has_explicit_default_policy();
    const bool auto_updated = g::ensure_auto_gpu_preferences(store, gpus, sw, sync_session);

    if (sync_session || print_session_env) {
        const g::SessionEnvPlan sess = g::build_session_env_plan(
            store.default_policy(), store.default_policy_pci(), gpus, sw);
        if (print_session_env) {
            for (const auto& kv : sess.env_set) {
                std::cout << kv.first << "=" << kv.second << "\n";
            }
            return 0;
        }
        const auto env_d_path = g::default_environment_d_path();
        const bool file_ok = g::sync_environment_d_file(sess, env_d_path);
        const std::string sync_cmd = g::build_dbus_systemd_sync_command(sess);
        (void)g::run_probe_bounded({"/bin/sh", "-c", sync_cmd}, 2500, 4096);
        if (explain) {
            std::cout << "Session GPU active: " << (sess.active ? "yes" : "no") << "\n"
                      << "Policy: " << g::to_string(store.default_policy())
                      << " (" << (was_explicit ? "explicit" : (auto_updated ? "auto-generated" : "auto-default")) << ")\n"
                      << "Decision source: " << sess.decision_source << "\n"
                      << "Target PCI: " << (sess.target_pci_address.empty() ? "(system default)" : sess.target_pci_address) << "\n"
                      << "preferences: " << g::AppPreferenceStore::default_store_path().string() << "\n"
                      << "environment.d: " << (env_d_path.empty() ? "(unset)" : env_d_path.string())
                      << " (" << (file_ok ? "ok" : "failed") << ")\n"
                      << "Reason: " << sess.reason << "\n";
            for (const auto& kv : sess.env_set) {
                std::cout << "  set " << kv.first << "=" << kv.second << "\n";
            }
        }
        return file_ok ? 0 : 1;
    }

    std::string exec_path;
    std::vector<std::string> exec_args;
    std::optional<g::AppGpuPreference> explicit_override;
    bool desktop_prefers_dgpu = false;
    std::string matched_app_id;
    std::string check_running_bin;

    if (shell_mode) {
        const std::string sh_cmd = argv[i];
        exec_path = "/bin/sh";
        exec_args = {"-c", sh_cmd};
        check_running_bin = gl::first_non_env_binary(sh_cmd);
        if (auto entry = gl::match_desktop_entry(sh_cmd)) {
            matched_app_id = entry->app_id;
            explicit_override = gl::lookup_override_with_fallback(store, *entry);
            desktop_prefers_dgpu = entry->prefers_non_default_gpu;
        }
    } else {
        exec_path = argv[i];
        for (int k = i + 1; k < argc; ++k) exec_args.emplace_back(argv[k]);
        check_running_bin = exec_path;

        // Resolve xdg-open targets to their real default .desktop handler so
        // URL/file launches honor per-app GPU preferences without relying on
        // D-Bus/gio to preserve environment variables.
        if (gl::path_basename_lower(exec_path) == "xdg-open" && !exec_args.empty()) {
            if (auto desktop_id = gl::resolve_default_desktop_for_target(exec_args.front())) {
                if (auto entry = gl::find_desktop_by_id(*desktop_id)) {
                    matched_app_id = entry->app_id;
                    explicit_override = gl::lookup_override_with_fallback(store, *entry);
                    desktop_prefers_dgpu = entry->prefers_non_default_gpu;
                    if (!entry->terminal) {
                        auto resolved_argv = gl::expand_desktop_exec_argv(entry->exec_raw, exec_args);
                        if (!resolved_argv.empty()) {
                            exec_path = resolved_argv.front();
                            exec_args.assign(resolved_argv.begin() + 1, resolved_argv.end());
                            check_running_bin = exec_path;
                        }
                    }
                }
            }
        } else if (auto entry = gl::match_desktop_entry(exec_path)) {
            matched_app_id = entry->app_id;
            explicit_override = gl::lookup_override_with_fallback(store, *entry);
            desktop_prefers_dgpu = entry->prefers_non_default_gpu;
        }
    }

    g::DefaultGpuPolicy policy = store.default_policy();
    std::string policy_pci = store.default_policy_pci();
    if (!gpu_arg.empty()) {
        const std::string g_low = g::detail::to_lower(gpu_arg);
        if (g_low == "default" || g_low == "system_default") {
            g::AppGpuPreference pin;
            pin.method = g::OffloadMethod::SystemDefault;
            explicit_override = pin;
        } else if (g_low == "power_saving" || g_low == "igpu" || g_low == "integrated") {
            explicit_override.reset();
            desktop_prefers_dgpu = false;
            policy = g::DefaultGpuPolicy::PowerSaving;
            policy_pci.clear();
        } else if (g_low == "high_performance" || g_low == "dgpu" || g_low == "discrete") {
            explicit_override.reset();
            desktop_prefers_dgpu = false;
            policy = g::DefaultGpuPolicy::HighPerformance;
            policy_pci.clear();
        } else if (g::detail::is_valid_pci_address(g_low)) {
            g::AppGpuPreference ov;
            ov.target_pci_address = g_low;
            ov.method = g::OffloadMethod::Unsupported;
            for (const auto& gpu : gpus) {
                if (g::detail::to_lower(gpu.pci_address) == g_low) {
                    ov.method = g::preferred_offload_method_for_gpu(gpu, sw);
                    break;
                }
            }
            explicit_override = ov;
        } else {
            std::cerr << "xlight-gpu-launch: invalid --gpu value '" << gpu_arg << "'\n";
            return 2;
        }
    }

    g::LaunchPlan plan = g::build_effective_launch_plan(
        explicit_override, desktop_prefers_dgpu, policy, policy_pci,
        gpus, sw, exec_path, exec_args, true);

    const bool running = !check_running_bin.empty() &&
                         gl::is_binary_running_for_user(check_running_bin);

    if (explain) {
        std::cout << "Matched app ID: " << (matched_app_id.empty() ? "(none)" : matched_app_id) << "\n"
                  << "Usable GPUs: " << usable << "\n"
                  << "Decision source: " << plan.decision_source << "\n"
                  << "Allowed: " << (plan.allowed ? "yes" : "no") << "\n"
                  << "Method: " << g::to_string(plan.effective_method) << "\n"
                  << "Target PCI: " << (plan.target_pci_address.empty() ? "(system default)" : plan.target_pci_address) << "\n"
                  << "Reason: " << plan.explanation << "\n"
                  << "Command: " << gl::build_shell_command(plan) << "\n";
        if (!plan.preview_env.empty()) {
            std::cout << "Environment (effective/preview):\n";
            for (const auto& kv : plan.preview_env) {
                std::cout << "  " << kv.first << "=" << kv.second << "\n";
            }
        }
        if (running && plan.effective_method != g::OffloadMethod::SystemDefault) {
            std::cout << "Warning: '" << gl::path_basename_lower(check_running_bin)
                      << "' is already running; single-instance apps must be closed and relaunched.\n";
        }
        return 0;
    }

    if (!plan.allowed) {
        std::cerr << "xlight-gpu-launch: " << plan.explanation << " (falling back to system default)\n";
        g::LaunchPlan fallback;
        fallback.exec_path = exec_path;
        fallback.args = exec_args;
        fallback.env_unset = g::managed_gpu_env_keys();
        return exec_plan(fallback);
    }
    if (running && plan.effective_method != g::OffloadMethod::SystemDefault) {
        std::cerr << "xlight-gpu-launch: warning: '" << gl::path_basename_lower(check_running_bin)
                  << "' is already running; close all windows and relaunch for GPU change to take effect.\n";
    }
    return exec_plan(plan);
}