// polkit_agent.hpp - Conservative polkit session-agent detection and handoff.
// This does not implement polkit authentication protocol or claim that a process
// listing proves registration. It reuses a desktop agent when present, or starts
// one installed supported agent without shell evaluation.
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <cstdlib>

namespace xlight::services {

class PolkitAgentSupervisor {
public:
    enum class State {
        Unknown,
        ExistingAgentProcessUnverified,
        NoSupportedAgent,
        SessionBusUnavailable,
        Launching,
        LaunchedProcessUnverified,
        LaunchFailed,
        Exited
    };

    struct AgentStatus {
        State state = State::Unknown;
        std::string executable;
        std::string detail;
        bool registration_confirmed = false; // Intentionally remains false: /proc cannot prove polkit registration.
    };

    PolkitAgentSupervisor() = default;
    ~PolkitAgentSupervisor() { stop(); }
    PolkitAgentSupervisor(const PolkitAgentSupervisor&) = delete;
    PolkitAgentSupervisor& operator=(const PolkitAgentSupervisor&) = delete;

    const AgentStatus& status() const { return status_; }
    pid_t owned_pid() const { return pid_; }
    int exec_status_fd() const { return exec_fd_; }

    // Process detection is restricted to this user's processes. A match means
    // only that a known agent executable is running; it is not an authority query.
    AgentStatus detect() {
        const std::vector<std::string> candidates = known_executables();
        DIR* proc = opendir("/proc");
        if (!proc) {
            status_ = {State::Unknown, {}, "Could not inspect /proc; polkit agent state is unknown.", false};
            return status_;
        }
        while (dirent* ent = readdir(proc)) {
            if (!*ent->d_name || !all_digits(ent->d_name)) continue;
            const pid_t p = (pid_t)std::strtol(ent->d_name, nullptr, 10);
            if (p <= 0 || p == getpid()) continue;
            const std::string base = std::string("/proc/") + ent->d_name;
            if (!same_user(base + "/status")) continue;
            std::vector<std::string> argv = read_cmdline(base + "/cmdline");
            if (argv.empty()) continue;
            const std::string exe = basename(argv.front());
            auto it = std::find_if(candidates.begin(), candidates.end(), [&](const std::string& c) {
                return basename(c) == exe;
            });
            if (it != candidates.end()) {
                closedir(proc);
                status_ = {State::ExistingAgentProcessUnverified, argv.front(),
                           "A supported polkit agent process is running for this user. Its D-Bus registration cannot be verified by process inspection.", false};
                return status_;
            }
        }
        closedir(proc);
        status_ = {State::NoSupportedAgent, {},
                   "No supported polkit authentication-agent process was found for this user.", false};
        return status_;
    }

    // Starts the first executable that exists. No sudo/root fallback is used.
    // A session bus is required for the desktop authentication agent to register.
    bool launch_preferred() {
        if (pid_ > 0) return true;
        const char* bus = std::getenv("DBUS_SESSION_BUS_ADDRESS");
        if (!bus || !*bus) {
            status_ = {State::SessionBusUnavailable, {},
                       "The session D-Bus address is unavailable; a polkit agent cannot be started reliably.", false};
            return false;
        }
        const std::vector<std::string> candidates = known_executables();
        for (const auto& path : candidates) {
            struct stat st{};
            if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(path.c_str(), X_OK) == 0)
                return launch(path, {});
        }
        status_ = {State::NoSupportedAgent, {},
                   "No supported polkit agent executable is installed. Install a session agent package; Xlight does not replace polkit or grant privileges itself.", false};
        return false;
    }

    bool launch(const std::string& executable, const std::vector<std::string>& arguments) {
        if (pid_ > 0 || executable.empty()) return false;
        const char* bus = std::getenv("DBUS_SESSION_BUS_ADDRESS");
        if (!bus || !*bus) {
            status_ = {State::SessionBusUnavailable, executable,
                       "The session D-Bus address is unavailable; a polkit agent cannot be started reliably.", false};
            return false;
        }
        struct stat st{};
        if (stat(executable.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || access(executable.c_str(), X_OK) != 0) {
            status_ = {State::LaunchFailed, executable, "The requested polkit agent executable is unavailable or not executable.", false};
            return false;
        }
        int pipefd[2];
        if (pipe2(pipefd, O_CLOEXEC | O_NONBLOCK) != 0) {
            status_ = {State::LaunchFailed, executable, std::string("Could not create exec-status pipe: ") + std::strerror(errno), false};
            return false;
        }
        const pid_t child = fork();
        if (child < 0) {
            const int e = errno; close(pipefd[0]); close(pipefd[1]);
            status_ = {State::LaunchFailed, executable, std::string("Could not start polkit agent: ") + std::strerror(e), false};
            return false;
        }
        if (child == 0) {
            close(pipefd[0]);
            setsid();
            int nullfd = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (nullfd >= 0) {
                dup2(nullfd, STDIN_FILENO); dup2(nullfd, STDOUT_FILENO); dup2(nullfd, STDERR_FILENO);
                if (nullfd > STDERR_FILENO) close(nullfd);
            }
            std::vector<char*> argv;
            argv.reserve(arguments.size() + 2);
            argv.push_back(const_cast<char*>(executable.c_str()));
            for (const auto& arg : arguments) argv.push_back(const_cast<char*>(arg.c_str()));
            argv.push_back(nullptr);
            execv(executable.c_str(), argv.data());
            const int e = errno;
            size_t error_bytes_written = 0;
            while (error_bytes_written < sizeof(e)) {
                const ssize_t n = write(
                    pipefd[1],
                    reinterpret_cast<const char*>(&e) + error_bytes_written,
                    sizeof(e) - error_bytes_written);
                if (n > 0) {
                    error_bytes_written += static_cast<size_t>(n);
                } else if (n < 0 && errno == EINTR) {
                    continue;
                } else {
                    break; // Best-effort report; the child must still exit after execv fails.
                }
            }
            _exit(127);
        }
        close(pipefd[1]);
        pid_ = child;
        exec_fd_ = pipefd[0];
        status_ = {State::Launching, executable,
                   "Starting the session polkit agent; successful exec does not prove D-Bus registration.", false};
        return true;
    }

    // Call on POLLIN/POLLHUP/POLLERR for exec_status_fd(), and from the regular
    // event-loop tick to detect an agent that subsequently exits.
    void dispatch_exec_status() {
        if (exec_fd_ >= 0) {
            int child_errno = 0;
            ssize_t n;
            do { n = read(exec_fd_, &child_errno, sizeof(child_errno)); } while (n < 0 && errno == EINTR);
            if (n == (ssize_t)sizeof(child_errno)) {
                close(exec_fd_); exec_fd_ = -1;
                status_.state = State::LaunchFailed;
                status_.detail = std::string("Could not execute polkit agent: ") + std::strerror(child_errno);
                reap_owned(true);
                return;
            }
            if (n == 0) {
                close(exec_fd_); exec_fd_ = -1;
                status_.state = State::LaunchedProcessUnverified;
                status_.detail = "The polkit agent executable started. Its registration with the authority is not confirmed; retry the privileged operation to verify the authentication flow.";
            }
        }
        tick();
    }

    void tick() {
        if (pid_ <= 0) return;
        int st = 0;
        const pid_t r = waitpid(pid_, &st, WNOHANG);
        if (r == pid_) {
            pid_ = -1;
            if (exec_fd_ >= 0) { close(exec_fd_); exec_fd_ = -1; }
            status_.state = State::Exited;
            status_.detail = "The polkit agent process exited. Agent registration and authorization state are unavailable.";
        }
    }

    // Only terminate a process launched by this supervisor; never kill an agent
    // discovered in the user's existing session.
    void stop() {
        if (pid_ > 0) {
            kill(pid_, SIGTERM);
            int st = 0;
            for (int i = 0; i < 10; ++i) {
                pid_t r = waitpid(pid_, &st, WNOHANG);
                if (r == pid_ || (r < 0 && errno == ECHILD)) { pid_ = -1; break; }
                usleep(10000);
            }
            if (pid_ > 0) { kill(pid_, SIGKILL); waitpid(pid_, &st, 0); pid_ = -1; }
        }
        if (exec_fd_ >= 0) { close(exec_fd_); exec_fd_ = -1; }
    }

private:
    AgentStatus status_;
    pid_t pid_ = -1;
    int exec_fd_ = -1;

    static bool all_digits(const char* s) {
        if (!s || !*s) return false;
        for (; *s; ++s) if (*s < '0' || *s > '9') return false;
        return true;
    }
    static std::string basename(const std::string& path) {
        const size_t p = path.find_last_of('/');
        return p == std::string::npos ? path : path.substr(p + 1);
    }
    static bool same_user(const std::string& path) {
        FILE* f = std::fopen(path.c_str(), "r");
        if (!f) return false;
        char line[256]; bool match = false;
        while (std::fgets(line, sizeof(line), f)) {
            if (std::strncmp(line, "Uid:", 4) == 0) {
                unsigned long real = 0, effective = 0;
                if (std::sscanf(line + 4, "%lu %lu", &real, &effective) == 2)
                    match = real == (unsigned long)getuid() && effective == (unsigned long)getuid();
                break;
            }
        }
        std::fclose(f);
        return match;
    }
    static std::vector<std::string> read_cmdline(const std::string& path) {
        std::vector<std::string> out;
        int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return out;
        char buf[8192]; ssize_t n = read(fd, buf, sizeof(buf)); close(fd);
        if (n <= 0) return out;
        size_t start = 0;
        for (ssize_t i = 0; i <= n; ++i) {
            if (i == n || buf[i] == '\0') {
                if ((size_t)i > start) out.emplace_back(buf + start, (size_t)i - start);
                start = (size_t)i + 1;
            }
        }
        return out;
    }
    static const std::vector<std::string>& known_executables() {
        static const std::vector<std::string> paths = {
            "/usr/bin/polkit-gnome-authentication-agent-1",
            "/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1",
            "/usr/lib/policykit-1-gnome/polkit-gnome-authentication-agent-1",
            "/usr/libexec/polkit-gnome-authentication-agent-1",
            "/usr/bin/lxqt-policykit-agent",
            "/usr/libexec/lxqt-policykit-agent",
            "/usr/bin/xfce-polkit",
            "/usr/lib/xfce-polkit/xfce-polkit",
            "/usr/libexec/xfce-polkit",
            "/usr/lib/x86_64-linux-gnu/libexec/polkit-kde-authentication-agent-1",
            "/usr/libexec/polkit-kde-authentication-agent-1",
            "/usr/lib/polkit-kde-authentication-agent-1",
            "/usr/bin/polkit-mate-authentication-agent-1",
            "/usr/libexec/polkit-mate-authentication-agent-1",
            "/usr/bin/hyprpolkitagent",
            "/usr/libexec/hyprpolkitagent"
        };
        return paths;
    }
    void reap_owned(bool force) {
        if (pid_ <= 0) return;
        int st = 0;
        pid_t r = waitpid(pid_, &st, WNOHANG);
        if (r == 0 && force) { kill(pid_, SIGKILL); waitpid(pid_, &st, 0); }
        if (r == pid_ || force || (r < 0 && errno == ECHILD)) pid_ = -1;
    }
};

} // namespace xlight::services
