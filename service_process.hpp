// service_process.hpp - Non-blocking, shell-free subprocess support for typed providers.
#pragma once

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <functional>
#include <poll.h>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#include <chrono>

namespace xlight::services {

struct ProcessResult {
    std::string output; // stdout and stderr, suitable for parsing after redaction.
    int exit_code = -1;
    int signal = 0;
    bool timed_out = false;
};

class AsyncProcessRunner {
public:
    using Completion = std::function<void(const ProcessResult&)>;
    ~AsyncProcessRunner() { cancel_all(); }
    AsyncProcessRunner() = default;
    AsyncProcessRunner(const AsyncProcessRunner&) = delete;
    AsyncProcessRunner& operator=(const AsyncProcessRunner&) = delete;

    bool run(const std::vector<std::string>& args, int timeout_ms, Completion completion) {
        if (args.empty() || args.front().empty() || timeout_ms < 100 || timeout_ms > 300000) return false;
        int fds[2];
        if (pipe(fds) != 0) return false;
        const pid_t pid = fork();
        if (pid == 0) {
            close(fds[0]);
            dup2(fds[1], STDOUT_FILENO);
            dup2(fds[1], STDERR_FILENO);
            close(fds[1]);
            int nullfd = open("/dev/null", O_RDONLY | O_CLOEXEC);
            if (nullfd >= 0) { dup2(nullfd, STDIN_FILENO); close(nullfd); }
            std::vector<char*> argv;
            argv.reserve(args.size() + 1);
            for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
            argv.push_back(nullptr);
            execv(args.front().c_str(), argv.data());
            _exit(errno == ENOENT ? 127 : 126);
        }
        close(fds[1]);
        if (pid < 0) { close(fds[0]); return false; }
        int flags = fcntl(fds[0], F_GETFL, 0);
        if (flags >= 0) fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
        Task task;
        task.fd = fds[0]; task.pid = pid; task.completion = std::move(completion);
        task.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        tasks_.push_back(std::move(task));
        return true;
    }

    void append_pollfds(std::vector<pollfd>& out) const {
        for (const auto& t : tasks_) out.push_back({t.fd, (short)(POLLIN | POLLHUP | POLLERR), 0});
    }

    void handle_poll() {
        for (size_t i = 0; i < tasks_.size();) {
            Task& t = tasks_[i];
            char buf[8192]; bool eof = false;
            for (;;) {
                ssize_t n = read(t.fd, buf, sizeof(buf));
                if (n > 0) {
                    constexpr size_t max_output = 1024 * 1024;
                    if (t.result.output.size() < max_output) {
                        const size_t keep = std::min((size_t)n, max_output - t.result.output.size());
                        t.result.output.append(buf, keep);
                    }
                    continue;
                }
                if (n == 0) { eof = true; break; }
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                eof = true; break;
            }
            if (!eof) { ++i; continue; }
            close(t.fd); t.fd = -1;
            int status = 0;
            pid_t w = waitpid(t.pid, &status, WNOHANG);
            if (w == 0) waitpid(t.pid, &status, 0);
            if (WIFEXITED(status)) t.result.exit_code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) t.result.signal = WTERMSIG(status);
            Completion cb = std::move(t.completion);
            ProcessResult result = std::move(t.result);
            tasks_.erase(tasks_.begin() + (long)i);
            if (cb) cb(result);
        }
    }

    // Must be called by the owner when the poll loop wakes for another reason.
    void tick() {
        const auto now = std::chrono::steady_clock::now();
        for (size_t i = 0; i < tasks_.size();) {
            Task& t = tasks_[i];
            if (now < t.deadline) { ++i; continue; }
            if (t.pid > 0) kill(t.pid, SIGTERM);
            int status = 0;
            pid_t w = 0;
            for (int attempt = 0; attempt < 10 && w == 0; ++attempt) {
                w = waitpid(t.pid, &status, WNOHANG);
                if (w == 0) usleep(10000);
            }
            if (w == 0) { kill(t.pid, SIGKILL); while (waitpid(t.pid, &status, 0) < 0 && errno == EINTR) {} }
            if (t.fd >= 0) close(t.fd);
            t.result.timed_out = true;
            if (WIFEXITED(status)) t.result.exit_code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) t.result.signal = WTERMSIG(status);
            Completion cb = std::move(t.completion);
            ProcessResult result = std::move(t.result);
            tasks_.erase(tasks_.begin() + (long)i);
            if (cb) cb(result);
        }
    }

    int timeout_ms() const {
        if (tasks_.empty()) return -1;
        const auto now = std::chrono::steady_clock::now();
        auto best = std::chrono::milliseconds(300000);
        for (const auto& t : tasks_) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(t.deadline - now);
            best = std::min(best, std::max(std::chrono::milliseconds(0), left));
        }
        return (int)best.count();
    }
    bool busy() const { return !tasks_.empty(); }

    void cancel_all() {
        for (auto& t : tasks_) {
            if (t.pid > 0) {
                kill(t.pid, SIGTERM);
                int status = 0; pid_t w = 0;
                for (int attempt = 0; attempt < 10 && w == 0; ++attempt) {
                    w = waitpid(t.pid, &status, WNOHANG);
                    if (w == 0) usleep(10000);
                }
                if (w == 0) { kill(t.pid, SIGKILL); while (waitpid(t.pid, &status, 0) < 0 && errno == EINTR) {} }
            }
            if (t.fd >= 0) close(t.fd);
        }
        tasks_.clear();
    }

private:
    struct Task {
        int fd = -1;
        pid_t pid = -1;
        ProcessResult result;
        Completion completion;
        std::chrono::steady_clock::time_point deadline{};
    };
    std::vector<Task> tasks_;
};

} // namespace xlight::services
