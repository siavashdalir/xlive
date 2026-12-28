// privilege.hpp - Shared PolicyKit elevation for privileged Start Menu / Settings actions.
#pragma once

#include <cerrno>
#include <cstdlib>
#include <limits.h>
#include <poll.h>
#include <string>
#include <unistd.h>

#include "polkit_agent.hpp"
#include "sys_utils.hpp"

namespace xlight::services {

inline std::string find_executable_in_path(const std::string& name) {
    const char* raw = std::getenv("PATH");
    if (!raw || !*raw) return {};

    const std::string path(raw);
    size_t start = 0;
    while (start <= path.size()) {
        const size_t end = path.find(':', start);
        const std::string dir = path.substr(
            start, end == std::string::npos ? std::string::npos : end - start);
        const std::string candidate = (dir.empty() ? "." : dir) + "/" + name;
        if (access(candidate.c_str(), X_OK) == 0) {
            char resolved[PATH_MAX];
            if (realpath(candidate.c_str(), resolved)) return resolved;
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return {};
}

// Ensure a desktop PolicyKit authentication agent is available before starting
// pkexec. Process detection is advisory only; pkexec remains the authority check.
inline bool ensure_session_polkit_agent(std::string* error = nullptr) {
    static PolkitAgentSupervisor supervisor;
    const std::string pkexec = find_executable_in_path("pkexec");
    if (pkexec.empty()) {
        if (error) *error = "PolicyKit (pkexec) is unavailable. Install polkit to perform administrator actions.";
        return false;
    }

    auto status = supervisor.detect();
    if (status.state == PolkitAgentSupervisor::State::ExistingAgentProcessUnverified)
        return true;

    if (status.state == PolkitAgentSupervisor::State::NoSupportedAgent ||
        status.state == PolkitAgentSupervisor::State::Unknown) {
        if (!supervisor.launch_preferred()) {
            if (error) *error = supervisor.status().detail;
            return false;
        }

        const int fd = supervisor.exec_status_fd();
        if (fd >= 0) {
            pollfd pfd{fd, (short)(POLLIN | POLLHUP | POLLERR), 0};
            int rc;
            do {
                rc = poll(&pfd, 1, 2000);
            } while (rc < 0 && errno == EINTR);
            if (rc > 0) supervisor.dispatch_exec_status();
        }
    }

    status = supervisor.status();
    if (status.state == PolkitAgentSupervisor::State::LaunchedProcessUnverified)
        return true;

    if (error) {
        *error = status.detail.empty()
            ? "No usable PolicyKit authentication agent is available in this desktop session."
            : status.detail;
    }
    return false;
}

// The password is entered only in the desktop's registered PolicyKit agent.
// Xlight never collects, stores, or forwards the user's administrator password.
inline std::string privileged_shell_command(const std::string& command) {
    if (geteuid() == 0) return command;

    std::string error;
    if (command.empty() || !ensure_session_polkit_agent(&error)) {
        if (error.empty()) error = "Refusing to execute an empty privileged operation.";
        return "printf '%s\\n' " + sysutil::shell_quote(error) + " >&2; exit 126";
    }

    const std::string pkexec = find_executable_in_path("pkexec");
    return sysutil::shell_quote(pkexec) + " /bin/sh -c " + sysutil::shell_quote(command);
}

} // namespace xlight::services
