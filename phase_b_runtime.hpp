// phase_b_runtime.hpp - Adapter for Phase B providers on Xlight's existing poll/X11 loop.
// The owner remains responsible for rendering the surrounding settings/popup UI.
#pragma once

#include <algorithm>
#include <memory>
#include <poll.h>
#include <vector>
#include <X11/Xlib.h>

#include "display_manager.hpp"
#include "file_dialog.hpp"
#include "network_manager.hpp"
#include "polkit_agent.hpp"

namespace xlight::phase_b {

class Runtime {
public:
    using SecretPrompt = network::SecretPrompt;
    using DialogCompletion = files::NativeFileDialog::Completion;

    Runtime() = default;
    ~Runtime() = default;
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Call once after the WM's X display connection and main window exist.
    void initialize(Display* display, Window owner_window, SecretPrompt secret_prompt = {}) {
        display_ = display;
        owner_window_ = owner_window;
        display_manager_.set_display(display);
        display_status_ = display_manager_.refresh();
        network_manager_.set_secret_prompt(std::move(secret_prompt));
        network_status_ = network_manager_.initialize();
        polkit_status_ = polkit_agent_.detect();
        file_dialog_.reset(new files::NativeFileDialog(display, owner_window));
    }

    void set_secret_prompt(SecretPrompt prompt) {
        network_manager_.set_secret_prompt(std::move(prompt));
    }

    bool show_file_dialog(const files::FileDialogOptions& options, DialogCompletion completion) {
        if (!display_ || !file_dialog_) return false;
        file_dialog_->set_completion(std::move(completion));
        return file_dialog_->show(options);
    }

    files::NativeFileDialog* file_dialog() { return file_dialog_.get(); }
    display::DisplayManager& displays() { return display_manager_; }
    network::NetworkManagerProvider& network() { return network_manager_; }
    services::PolkitAgentSupervisor& polkit() { return polkit_agent_; }
    const display::Result& display_status() const { return display_status_; }
    const network::Result& network_status() const { return network_status_; }
    const services::PolkitAgentSupervisor::AgentStatus& polkit_status() const { return polkit_agent_.status(); }

    // Only launches a supported installed agent when the process scan finds no
    // existing agent. Process detection is advisory, not registration proof.
    services::PolkitAgentSupervisor::AgentStatus ensure_polkit_agent() {
        polkit_status_ = polkit_agent_.detect();
        if (polkit_status_.state == services::PolkitAgentSupervisor::State::NoSupportedAgent)
            polkit_agent_.launch_preferred();
        polkit_status_ = polkit_agent_.status();
        return polkit_status_;
    }

    void append_pollfds(std::vector<pollfd>& out) const {
        network_manager_.append_pollfds(out);
        if (file_dialog_ && file_dialog_->scan_fd() >= 0)
            out.push_back({file_dialog_->scan_fd(), (short)(POLLIN | POLLHUP | POLLERR), 0});
        if (polkit_agent_.exec_status_fd() >= 0)
            out.push_back({polkit_agent_.exec_status_fd(), (short)(POLLIN | POLLHUP | POLLERR), 0});
    }

    // Pass the pollfd array after poll() returns. Readiness is matched by fd,
    // so the runtime can coexist with the WM's other poll descriptors.
    void dispatch_pollfds(const std::vector<pollfd>& fds) {
        bool network_ready = false;
        std::vector<pollfd> network_fds;
        network_manager_.append_pollfds(network_fds);
        const int scan_fd = file_dialog_ ? file_dialog_->scan_fd() : -1;
        const int polkit_fd = polkit_agent_.exec_status_fd();
        for (const auto& p : fds) {
            if (!p.revents) continue;
            if (p.fd == scan_fd && scan_fd >= 0) file_dialog_->dispatch_scan();
            if (p.fd == polkit_fd && polkit_fd >= 0) polkit_agent_.dispatch_exec_status();
            if (std::any_of(network_fds.begin(), network_fds.end(), [&](const pollfd& n) { return n.fd == p.fd; }))
                network_ready = true;
        }
        // ProcessRunner owns additional fds not individually exposed; let it
        // drain nonblocking pipes on every wake to keep callback dispatch simple.
        if (network_ready || network_manager_.timeout_ms() == 0) network_manager_.handle_poll();
    }

    // Route every X event through this before the WM's generic/unhandled-event path.
    bool handle_xevent(XEvent& event) {
        if (display_manager_.handle_event(event)) {
            display_status_ = display_manager_.last_refresh_result();
            return true;
        }
        return file_dialog_ && file_dialog_->handle_xevent(event);
    }

    // Call from the normal UI tick; no busy loop or helper thread is introduced.
    void tick() {
        network_manager_.tick();
        if (display_manager_.tick()) display_status_ = {display::DisplayStatus::Ok, "A display preview timed out and the previous layout was restored."};
        polkit_agent_.tick();
        polkit_status_ = polkit_agent_.status();
    }

    int timeout_ms() const {
        int result = -1;
        auto take = [&](int candidate) {
            if (candidate < 0) return;
            result = result < 0 ? candidate : std::min(result, candidate);
        };
        take(network_manager_.timeout_ms());
        take(display_manager_.timeout_ms());
        return result;
    }

    void shutdown() {
        network_manager_.stop();
        if (file_dialog_) file_dialog_->close(false);
        polkit_agent_.stop();
    }

private:
    Display* display_ = nullptr;
    Window owner_window_ = None;
    display::DisplayManager display_manager_;
    std::unique_ptr<files::NativeFileDialog> file_dialog_;
    network::NetworkManagerProvider network_manager_;
    services::PolkitAgentSupervisor polkit_agent_;
    display::Result display_status_{display::DisplayStatus::Unavailable, "X11 display is not initialized."};
    network::Result network_status_{network::NetworkStatus::Unavailable, "NetworkManager is not initialized."};
    services::PolkitAgentSupervisor::AgentStatus polkit_status_;
};

} // namespace xlight::phase_b
