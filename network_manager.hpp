// network_manager.hpp - NetworkManager provider with a real SecretAgent path and safe nmcli fallback.
// No Wi-Fi secret is passed to nmcli, shell text, or ordinary Xlight configuration.
#pragma once

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>

#include "service_process.hpp"

#if defined(HAVE_DBUS)
#include <dbus/dbus.h>
#endif

namespace xlight::network {

enum class NetworkStatus { Ok, Unsupported, Unavailable, PermissionDenied, Invalid, Cancelled, Failed };
struct Result {
    NetworkStatus status = NetworkStatus::Ok;
    std::string message;
    explicit operator bool() const { return status == NetworkStatus::Ok; }
};
struct AccessPoint {
    std::string ssid;
    std::string bssid;
    std::string security;
    int signal = 0;
    bool in_use = false;
};
struct SecretRequest {
    std::string connection_path;
    std::string setting_name;
    std::string ssid;
    std::vector<std::string> hints;
    std::string secret_name;
    bool request_new = false;
};
using SecretCompletion = std::function<void(bool accepted, std::string secret)>;
using SecretPrompt = std::function<void(const SecretRequest&, SecretCompletion)>;

#if defined(HAVE_DBUS)
class NetworkManagerSecretAgent {
public:
    NetworkManagerSecretAgent() = default;
    ~NetworkManagerSecretAgent() { stop(); }
    NetworkManagerSecretAgent(const NetworkManagerSecretAgent&) = delete;
    NetworkManagerSecretAgent& operator=(const NetworkManagerSecretAgent&) = delete;

    Result start(SecretPrompt prompt) {
        if (connection_) return {NetworkStatus::Ok, "The Xlight NetworkManager SecretAgent is already running."};
        prompt_ = std::move(prompt);
        active_ = true;
        registration_error_.clear();
        DBusError error; dbus_error_init(&error);
        connection_ = dbus_bus_get_private(DBUS_BUS_SYSTEM, &error);
        if (!connection_) {
            std::string detail = error.message ? error.message : "system bus unavailable";
            dbus_error_free(&error);
            return {NetworkStatus::Unavailable, "NetworkManager secret prompts are unavailable: " + detail};
        }
        dbus_connection_set_exit_on_disconnect(connection_, FALSE);
        if (!dbus_connection_register_object_path(connection_, object_path(), &vtable_, this)) {
            dbus_connection_close(connection_); dbus_connection_unref(connection_); connection_ = nullptr;
            return {NetworkStatus::Failed, "Could not register the Xlight SecretAgent object path."};
        }
        DBusMessage* message = dbus_message_new_method_call(
            "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager/AgentManager",
            "org.freedesktop.NetworkManager.AgentManager", "RegisterWithCapabilities");
        if (!message) { stop(); return {NetworkStatus::Failed, "Could not create the NetworkManager registration request."}; }
        DBusMessageIter args; dbus_message_iter_init_append(message, &args);
        const char* id = "org.meraat.Xlight";
        // VPN_HINTS is required for NetworkManager's interactive VPN
        // authentication path: it forwards plugin secret names (for example
        // "password" and "ipsec-psk") to GetSecrets. Without it, NM may fall
        // back to legacy VPN Connect and the Xlight prompt cannot identify
        // which L2TP credential the plugin is requesting.
        dbus_uint32_t capabilities = 1u; // NM_SECRET_AGENT_CAPABILITY_VPN_HINTS
        dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &id);
        dbus_message_iter_append_basic(&args, DBUS_TYPE_UINT32, &capabilities);
        DBusPendingCall* pending = nullptr;
        const dbus_bool_t sent = dbus_connection_send_with_reply(connection_, message, &pending, 2500);
        dbus_message_unref(message);
        if (!sent || !pending || !dbus_pending_call_set_notify(pending, &NetworkManagerSecretAgent::on_register_reply, this, nullptr)) {
            if (pending) dbus_pending_call_unref(pending);
            stop();
            return {NetworkStatus::Failed, "NetworkManager did not accept an asynchronous SecretAgent registration request."};
        }
        register_call_ = pending;
        return {NetworkStatus::Ok, "SecretAgent registration is pending."};
    }

    void stop() {
        active_ = false;
        if (register_call_) {
            dbus_pending_call_set_notify(register_call_, nullptr, nullptr, nullptr);
            dbus_pending_call_cancel(register_call_);
            dbus_pending_call_unref(register_call_);
            register_call_ = nullptr;
        }
        if (connection_) {
            if (registered_) {
                DBusMessage* msg = dbus_message_new_method_call(
                    "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager/AgentManager",
                    "org.freedesktop.NetworkManager.AgentManager", "Unregister");
                if (msg) { dbus_connection_send(connection_, msg, nullptr); dbus_message_unref(msg); dbus_connection_flush(connection_); }
            }
            for (auto& p : pending_) {
                if (p) {
                    p->done = true;
                    clear_secret_map(p->collected_secrets);
                }
                if (p && p->call) { dbus_message_unref(p->call); p->call = nullptr; }
            }
            pending_.clear();
            dbus_connection_unregister_object_path(connection_, object_path());
            dbus_connection_close(connection_); dbus_connection_unref(connection_); connection_ = nullptr;
        }
        registered_ = false;
        prompt_ = {};
        clear_secrets();
    }

    bool registered() const { return registered_; }
    const std::string& registration_error() const { return registration_error_; }
    bool registration_pending() const { return connection_ && register_call_ != nullptr; }
    bool available() const { return connection_ && registered_; }
    int poll_fd() const {
        if (!connection_) return -1;
        int fd = -1;
        return dbus_connection_get_unix_fd(connection_, &fd) ? fd : -1;
    }
    void dispatch_io() {
        if (!connection_) return;
        if (!dbus_connection_read_write(connection_, 0)) { stop(); return; }
        while (dbus_connection_dispatch(connection_) == DBUS_DISPATCH_DATA_REMAINS) {}
    }
    void set_prompt(SecretPrompt prompt) { prompt_ = std::move(prompt); }

private:
    struct Pending {
        DBusMessage* call = nullptr;
        std::string connection_path;
        std::string setting_name;
        std::string ssid;
        std::vector<std::string> missing_secrets;
        std::map<std::string, std::string> collected_secrets;
        std::vector<std::string> prompted_secrets;
        size_t next_secret = 0;
        bool done = false;
    };
    static constexpr const char* object_path() { return "/org/freedesktop/NetworkManager/SecretAgent"; }
    static constexpr uint32_t AllowInteraction = 1u;
    static constexpr uint32_t RequestNew = 2u;

    DBusConnection* connection_ = nullptr;
    DBusPendingCall* register_call_ = nullptr;
    bool registered_ = false;
    bool active_ = true;
    SecretPrompt prompt_;
    std::vector<std::shared_ptr<Pending>> pending_;
    std::map<std::string, std::string> session_secrets_;

    static void on_register_reply(DBusPendingCall* pending, void* user_data) {
        auto* self = static_cast<NetworkManagerSecretAgent*>(user_data);
        DBusMessage* reply = dbus_pending_call_steal_reply(pending);
        if (self && self->connection_ && self->active_ && reply) {
            self->registered_ = dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_METHOD_RETURN;
            if (!self->registered_) {
                const char* name = dbus_message_get_error_name(reply);
                self->registration_error_ = name ? name : "NetworkManager rejected the SecretAgent registration.";
            }
        }
        if (reply) dbus_message_unref(reply);
        if (self && self->register_call_ == pending) self->register_call_ = nullptr;
        dbus_pending_call_unref(pending);
    }

    static DBusHandlerResult on_message(DBusConnection*, DBusMessage* message, void* user_data) {
        auto* self = static_cast<NetworkManagerSecretAgent*>(user_data);
        if (!self || !message || dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL)
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        const char* interface = dbus_message_get_interface(message);
        const char* member = dbus_message_get_member(message);
        if (!interface || std::strcmp(interface, "org.freedesktop.NetworkManager.SecretAgent") != 0 || !member)
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        if (!std::strcmp(member, "GetSecrets")) { self->handle_get_secrets(message); return DBUS_HANDLER_RESULT_HANDLED; }
        if (!std::strcmp(member, "CancelGetSecrets")) { self->handle_cancel(message); return DBUS_HANDLER_RESULT_HANDLED; }
        if (!std::strcmp(member, "SaveSecrets")) { self->handle_save(message); return DBUS_HANDLER_RESULT_HANDLED; }
        if (!std::strcmp(member, "DeleteSecrets")) { self->handle_delete(message); return DBUS_HANDLER_RESULT_HANDLED; }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    static void on_unregister(DBusConnection*, void*) {}
    inline static DBusObjectPathVTable vtable_ = {
        &NetworkManagerSecretAgent::on_unregister,
        &NetworkManagerSecretAgent::on_message,
        nullptr, nullptr, nullptr, nullptr
    };

    static std::string read_string(DBusMessageIter& iter) {
        const char* value = nullptr;
        const int type = dbus_message_iter_get_arg_type(&iter);
        if (type == DBUS_TYPE_STRING || type == DBUS_TYPE_OBJECT_PATH)
            dbus_message_iter_get_basic(&iter, &value);
        return value ? value : "";
    }
    static bool variant_string(DBusMessageIter& variant, std::string& out) {
        if (dbus_message_iter_get_arg_type(&variant) != DBUS_TYPE_VARIANT) return false;
        DBusMessageIter sub; dbus_message_iter_recurse(&variant, &sub);
        if (dbus_message_iter_get_arg_type(&sub) != DBUS_TYPE_STRING) return false;
        out = read_string(sub); return true;
    }
    static std::string connection_ssid(DBusMessageIter connection) {
        if (dbus_message_iter_get_arg_type(&connection) != DBUS_TYPE_ARRAY) return {};
        DBusMessageIter setting_entry; dbus_message_iter_recurse(&connection, &setting_entry);
        while (dbus_message_iter_get_arg_type(&setting_entry) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter fields; dbus_message_iter_recurse(&setting_entry, &fields);
            if (dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_STRING) { dbus_message_iter_next(&setting_entry); continue; }
            const std::string setting = read_string(fields);
            dbus_message_iter_next(&fields);
            if (setting == "802-11-wireless" && dbus_message_iter_get_arg_type(&fields) == DBUS_TYPE_ARRAY) {
                DBusMessageIter values; dbus_message_iter_recurse(&fields, &values);
                while (dbus_message_iter_get_arg_type(&values) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter kv; dbus_message_iter_recurse(&values, &kv);
                    const std::string key = read_string(kv); dbus_message_iter_next(&kv);
                    if (key == "ssid" && dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                        DBusMessageIter bytes; dbus_message_iter_recurse(&kv, &bytes);
                        if (dbus_message_iter_get_arg_type(&bytes) == DBUS_TYPE_ARRAY) {
                            DBusMessageIter data; dbus_message_iter_recurse(&bytes, &data);
                            if (dbus_message_iter_get_arg_type(&data) == DBUS_TYPE_BYTE) {
                                void* raw_data = nullptr; int length = 0;
                                dbus_message_iter_get_fixed_array(&data, &raw_data, &length);
                                const auto* raw = static_cast<const unsigned char*>(raw_data);
                                if (raw && length > 0) return std::string(reinterpret_cast<const char*>(raw), (size_t)length);
                            }
                        }
                    }
                    dbus_message_iter_next(&values);
                }
            }
            dbus_message_iter_next(&setting_entry);
        }
        return {};
    }
    static std::vector<std::string> read_string_array(DBusMessageIter& iter) {
        std::vector<std::string> out;
        if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return out;
        DBusMessageIter sub; dbus_message_iter_recurse(&iter, &sub);
        while (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_STRING) { out.push_back(read_string(sub)); dbus_message_iter_next(&sub); }
        return out;
    }
    static std::string secret_key(const std::string& path, const std::string& setting) { return path + "\n" + setting; }

    void handle_get_secrets(DBusMessage* message) {
        DBusMessageIter args;
        if (!dbus_message_iter_init(message, &args) || dbus_message_iter_get_arg_type(&args) != DBUS_TYPE_ARRAY) {
            send_error(message, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "Invalid secret request."); return;
        }
        DBusMessageIter connection; dbus_message_iter_recurse(&args, &connection);
        const std::string ssid = connection_ssid(connection);
        if (!dbus_message_iter_next(&args)) { send_error(message, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "Missing connection path."); return; }
        const std::string path = read_string(args);
        if (!dbus_message_iter_next(&args)) { send_error(message, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "Missing setting name."); return; }
        const std::string setting = read_string(args);
        if (!dbus_message_iter_next(&args)) { send_error(message, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "Missing secret hints."); return; }
        const std::vector<std::string> hints = read_string_array(args);
        if (!dbus_message_iter_next(&args)) { send_error(message, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "Missing interaction flags."); return; }
        dbus_uint32_t flags = 0; dbus_message_iter_get_basic(&args, &flags);
        const bool request_new = (flags & RequestNew) != 0;
        if (setting != "802-11-wireless-security" && setting != "802-1x" && setting != "vpn") {
            send_error(message, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "Xlight does not support this NetworkManager secret type."); return;
        }

        // VPN plugins can request multiple independent secrets in one call,
        // notably the L2TP user password and IPsec PSK. Return every requested
        // key; prompting for only hints.front() leaves the other secret missing.
        std::vector<std::string> names;
        for (const auto& hint : hints)
            if (!hint.empty() && std::find(names.begin(), names.end(), hint) == names.end())
                names.push_back(hint);
        if (names.empty())
            names.push_back(setting == "vpn" || setting == "802-1x" ? "password" : "psk");

        auto pending = std::make_shared<Pending>();
        pending->call = dbus_message_ref(message);
        pending->connection_path = path;
        pending->setting_name = setting;
        pending->ssid = ssid;
        for (const auto& name : names) {
            const std::string key = secret_key(path, setting + ":" + name);
            auto saved = session_secrets_.find(key);
            if (!request_new && saved != session_secrets_.end()) {
                pending->collected_secrets[name] = saved->second;
            } else {
                pending->missing_secrets.push_back(name);
            }
        }
        if (pending->missing_secrets.empty()) {
            send_secret_reply(message, setting, pending->collected_secrets);
            clear_secret_map(pending->collected_secrets);
            dbus_message_unref(pending->call);
            pending->call = nullptr;
            return;
        }
        // REQUEST_NEW itself implies that interaction is allowed by
        // NetworkManager, even if ALLOW_INTERACTION is not also present.
        if (!(flags & (AllowInteraction | RequestNew)) || !prompt_) {
            send_error(message, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "No session secret is available and NetworkManager did not allow interactive authentication.");
            clear_secret_map(pending->collected_secrets);
            dbus_message_unref(pending->call);
            pending->call = nullptr;
            return;
        }
        pending_.push_back(pending);
        prompt_pending_secret(pending);
    }

    void prompt_pending_secret(const std::shared_ptr<Pending>& pending) {
        if (!pending || pending->done || !active_) return;
        if (pending->next_secret >= pending->missing_secrets.size()) {
            send_secret_reply(pending->call, pending->setting_name, pending->collected_secrets);
            release_pending(pending);
            return;
        }
        const std::string name = pending->missing_secrets[pending->next_secret];
        SecretRequest request;
        request.connection_path = pending->connection_path;
        request.setting_name = pending->setting_name;
        request.ssid = pending->ssid;
        request.secret_name = name;
        request.hints = {name};
        request.request_new = true;
        try {
            prompt_(request, [this, pending, name](bool accepted, std::string secret) {
                if (!pending || pending->done || !active_) { secure_clear(secret); return; }
                if (!accepted || secret.empty()) {
                    pending->done = true;
                    send_error(pending->call, "org.freedesktop.NetworkManager.SecretAgent.Error.UserCanceled", "The network credential request was cancelled.");
                    secure_clear(secret);
                    erase_prompted_secrets(pending);
                    release_pending(pending);
                    return;
                }
                const std::string key = secret_key(pending->connection_path,
                                                   pending->setting_name + ":" + name);
                auto& stored = session_secrets_[key];
                secure_clear(stored);
                stored = secret;
                pending->collected_secrets[name] = stored;
                pending->prompted_secrets.push_back(name);
                secure_clear(secret);
                ++pending->next_secret;
                prompt_pending_secret(pending);
            });
        } catch (...) {
            pending->done = true;
            send_error(pending->call, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets", "The Xlight credential prompt could not be opened.");
            erase_prompted_secrets(pending);
            release_pending(pending);
        }
    }
    void handle_cancel(DBusMessage* message) {
        DBusMessageIter args;
        if (!dbus_message_iter_init(message, &args)) { send_empty_reply(message); return; }
        const std::string path = read_string(args);
        if (dbus_message_iter_next(&args)) {
            const std::string setting = read_string(args);
            for (auto& p : pending_) if (p && !p->done && p->connection_path == path && p->setting_name == setting) {
                p->done = true;
                send_error(p->call, "org.freedesktop.NetworkManager.SecretAgent.Error.AgentCanceled", "The secret request was cancelled by NetworkManager.");
                erase_prompted_secrets(p);
                clear_secret_map(p->collected_secrets);
                if (p->call) { dbus_message_unref(p->call); p->call = nullptr; }
            }
            pending_.erase(std::remove_if(pending_.begin(), pending_.end(), [](const auto& p) { return !p || p->done; }), pending_.end());
        }
        send_empty_reply(message);
    }
    void handle_save(DBusMessage* message) {
        DBusMessageIter args;
        if (dbus_message_iter_init(message, &args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_ARRAY) {
            DBusMessageIter connection; dbus_message_iter_recurse(&args, &connection);
            const bool have_path = dbus_message_iter_next(&args);
            const std::string path = have_path ? read_string(args) : std::string{};
            if (!path.empty()) store_secrets_from_connection(connection, path);
        }
        send_empty_reply(message);
    }
    void handle_delete(DBusMessage* message) {
        DBusMessageIter args;
        if (dbus_message_iter_init(message, &args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_ARRAY) {
            if (dbus_message_iter_next(&args)) {
                const std::string path = read_string(args);
                if (!path.empty()) erase_secret_for_path(path);
            }
        }
        send_empty_reply(message);
    }
    void store_secrets_from_connection(DBusMessageIter connection, const std::string& path) {
        DBusMessageIter entry; dbus_message_iter_recurse(&connection, &entry);
        while (dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter fields; dbus_message_iter_recurse(&entry, &fields);
            const std::string setting = read_string(fields); dbus_message_iter_next(&fields);
            if (setting == "802-11-wireless-security" || setting == "802-1x" || setting == "vpn") {
                DBusMessageIter kv; dbus_message_iter_recurse(&fields, &kv);
                while (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter parts; dbus_message_iter_recurse(&kv, &parts);
                    const std::string key = read_string(parts); dbus_message_iter_next(&parts);
                    std::string value;
                    if ((key == "psk" || key == "password" || setting == "vpn") &&
                        variant_string(parts, value) && !value.empty()) {
                        auto& stored = session_secrets_[secret_key(path, setting + ":" + key)];
                        secure_clear(stored);
                        stored = value;
                    }
                    secure_clear(value);
                    dbus_message_iter_next(&kv);
                }
            }
            dbus_message_iter_next(&entry);
        }
    }
    void erase_secret_for_path(const std::string& path) {
        for (auto it = session_secrets_.begin(); it != session_secrets_.end();) {
            if (it->first.rfind(path + "\n", 0) == 0) {
                secure_clear(it->second); it = session_secrets_.erase(it);
            } else ++it;
        }
    }
    static void secure_clear(std::string& value) {
        volatile char* p = value.empty() ? nullptr : &value[0];
        for (size_t i = 0; p && i < value.size(); ++i) p[i] = 0;
        value.clear(); value.shrink_to_fit();
    }
    static void clear_secret_map(std::map<std::string, std::string>& values) {
        for (auto& item : values) secure_clear(item.second);
        values.clear();
    }
    void clear_secrets() { for (auto& p : session_secrets_) secure_clear(p.second); session_secrets_.clear(); }
    void erase_prompted_secrets(const std::shared_ptr<Pending>& p) {
        if (!p) return;
        for (const auto& name : p->prompted_secrets) {
            const std::string key = secret_key(p->connection_path, p->setting_name + ":" + name);
            auto it = session_secrets_.find(key);
            if (it != session_secrets_.end()) {
                secure_clear(it->second);
                session_secrets_.erase(it);
            }
        }
        p->prompted_secrets.clear();
    }
    void release_pending(const std::shared_ptr<Pending>& p) {
        if (p) clear_secret_map(p->collected_secrets);
        if (p && p->call) { dbus_message_unref(p->call); p->call = nullptr; }
        pending_.erase(std::remove(pending_.begin(), pending_.end(), p), pending_.end());
    }
    void send_empty_reply(DBusMessage* call) {
        if (!connection_ || !call) return;
        DBusMessage* reply = dbus_message_new_method_return(call);
        if (reply) { dbus_connection_send(connection_, reply, nullptr); dbus_message_unref(reply); dbus_connection_flush(connection_); }
    }
    void send_error(DBusMessage* call, const char* name, const char* message) {
        if (!connection_ || !call) return;
        DBusMessage* reply = dbus_message_new_error(call, name, message);
        if (reply) { dbus_connection_send(connection_, reply, nullptr); dbus_message_unref(reply); dbus_connection_flush(connection_); }
    }
    void append_string_variant(DBusMessageIter& array, const char* key, const std::string& value) {
        DBusMessageIter entry, variant;
        dbus_message_iter_open_container(&array, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        const char* k = key; dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
        const char* v = value.c_str(); dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &v);
        dbus_message_iter_close_container(&entry, &variant); dbus_message_iter_close_container(&array, &entry);
    }
    void send_secret_reply(DBusMessage* call, const std::string& setting,
                           const std::map<std::string, std::string>& secrets) {
        if (!connection_ || !call || secrets.empty()) return;
        DBusMessage* reply = dbus_message_new_method_return(call);
        if (!reply) return;
        DBusMessageIter root, outer, entry, setting_dict;
        dbus_message_iter_init_append(reply, &root);
        dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sa{sv}}", &outer);
        dbus_message_iter_open_container(&outer, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        const char* sname = setting.c_str(); dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &sname);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_ARRAY, "{sv}", &setting_dict);
        for (const auto& item : secrets)
            append_string_variant(setting_dict, item.first.c_str(), item.second);
        dbus_message_iter_close_container(&entry, &setting_dict);
        dbus_message_iter_close_container(&outer, &entry);
        dbus_message_iter_close_container(&root, &outer);
        dbus_connection_send(connection_, reply, nullptr); dbus_message_unref(reply); dbus_connection_flush(connection_);
    }
    std::string registration_error_;
};
#else
class NetworkManagerSecretAgent {
public:
    Result start(SecretPrompt) { return {NetworkStatus::Unsupported, "Xlight was built without libdbus-1; NetworkManager SecretAgent support is unavailable."}; }
    void stop() {}
    void set_prompt(SecretPrompt) {}
    bool registered() const { return false; }
    bool available() const { return false; }
    bool registration_pending() const { return false; }
    const std::string& registration_error() const { static const std::string none; return none; }
    int poll_fd() const { return -1; }
    void dispatch_io() {}
};
#endif

class NetworkManagerProvider {
public:
    using ScanCompletion = std::function<void(const Result&, const std::vector<AccessPoint>&)>;
    using OperationCompletion = std::function<void(const Result&)>;

    NetworkManagerProvider() = default;
    void set_secret_prompt(SecretPrompt prompt) { secret_agent_.set_prompt(std::move(prompt)); }
    Result initialize(SecretPrompt prompt = {}) {
        if (!nmcli_path().empty()) nmcli_available_ = true;
        Result agent = secret_agent_.start(std::move(prompt));
        if (!nmcli_available_) {
            secret_agent_.stop();
            return {NetworkStatus::Unavailable, "NetworkManager command-line helper nmcli is not installed."};
        }
#if defined(HAVE_DBUS)
        if (agent.status != NetworkStatus::Ok) {
            last_detail_ = agent.message;
            return {agent.status, last_detail_};
        }
        if (secret_agent_.available()) {
            last_detail_ = "NetworkManager and Xlight SecretAgent are ready.";
            return {NetworkStatus::Ok, last_detail_};
        }
        // Registration is asynchronous. Report the provider as initializing rather
        // than prematurely presenting a transient D-Bus reply as a hard failure.
        last_detail_ = "NetworkManager was detected. Interactive Wi-Fi secrets are initializing; wait for SecretAgent registration before connecting to secured networks.";
        return {NetworkStatus::Ok, last_detail_};
#else
        last_detail_ = agent.message;
        return {NetworkStatus::Unsupported, "nmcli is available for scans and saved profiles, but this build lacks libdbus-1 and cannot provide Xlight's interactive SecretAgent."};
#endif
    }
    bool available() const { return nmcli_available_; }
    bool secret_agent_ready() const { return secret_agent_.available(); }
    bool secret_agent_initializing() const {
#if defined(HAVE_DBUS)
        return nmcli_available_ && secret_agent_.registration_pending();
#else
        return false;
#endif
    }
    const std::string& detail() const { return last_detail_; }
    const std::string& secret_agent_error() const { return secret_agent_.registration_error(); }
    int secret_agent_fd() const { return secret_agent_.poll_fd(); }
    void dispatch_secret_agent() { secret_agent_.dispatch_io(); }

    void append_pollfds(std::vector<pollfd>& pfds) const {
        processes_.append_pollfds(pfds);
        const int fd = secret_agent_.poll_fd();
        if (fd >= 0) pfds.push_back({fd, (short)(POLLIN | POLLHUP | POLLERR), 0});
    }
    void handle_poll() {
        processes_.handle_poll();
#if defined(HAVE_DBUS)
        secret_agent_.dispatch_io();
#endif
    }
    void tick() { processes_.tick(); }
    int timeout_ms() const { return processes_.timeout_ms(); }

    bool scan_wifi(ScanCompletion completion) {
        if (!nmcli_available_) { if (completion) completion({NetworkStatus::Unavailable, "NetworkManager's nmcli helper is not installed."}, {}); return false; }
        std::vector<std::string> args{nmcli_path(), "--terse", "--escape", "yes", "--fields", "IN-USE,SSID,BSSID,SIGNAL,SECURITY",
                                      "device", "wifi", "list", "--rescan", "yes"};
        return processes_.run(args, 30000, [completion = std::move(completion)](const services::ProcessResult& p) {
            if (p.timed_out) { if (completion) completion({NetworkStatus::Failed, "The Wi-Fi scan timed out."}, {}); return; }
            if (p.exit_code != 0) { if (completion) completion({NetworkStatus::Failed, safe_detail(p.output, "NetworkManager could not scan for wireless networks.")}, {}); return; }
            auto aps = parse_access_points(p.output);
            if (completion) completion({NetworkStatus::Ok, {}}, aps);
        });
    }
    bool connect_wifi(const std::string& ssid, const std::string& bssid, OperationCompletion completion) {
        if (!nmcli_available_) { if (completion) completion({NetworkStatus::Unavailable, "NetworkManager is not available."}); return false; }
        if (ssid.empty() || ssid.size() > 32 || ssid.find('\0') != std::string::npos) {
            if (completion) completion({NetworkStatus::Invalid, "The Wi-Fi network name is invalid."});
            return false;
        }
        std::vector<std::string> args{nmcli_path(), "--wait", "30", "device", "wifi", "connect", ssid};
        if (!bssid.empty()) {
            if (!valid_bssid(bssid)) { if (completion) completion({NetworkStatus::Invalid, "The access-point address is invalid."}); return false; }
            args.push_back("bssid"); args.push_back(bssid);
        }
        // Never pass the password through argv, a shell, or a temporary file. NetworkManager
        // requests secrets through its registered SecretAgent when interaction is permitted.
        return processes_.run(args, 35000, [completion = std::move(completion)](const services::ProcessResult& p) {
            if (p.timed_out) { if (completion) completion({NetworkStatus::Failed, "The connection attempt timed out."}); return; }
            if (p.exit_code == 0) { if (completion) completion({NetworkStatus::Ok, "Connected to the Wi-Fi network."}); return; }
            if (completion) completion({NetworkStatus::Failed, classify_connect_error(p.output)});
        });
    }
    bool disconnect(const std::string& interface_name, OperationCompletion completion) {
        if (!nmcli_available_) { if (completion) completion({NetworkStatus::Unavailable, "NetworkManager is not available."}); return false; }
        if (!valid_interface(interface_name)) { if (completion) completion({NetworkStatus::Invalid, "The network interface name is invalid."}); return false; }
        return processes_.run({nmcli_path(), "device", "disconnect", interface_name}, 15000,
            [completion = std::move(completion)](const services::ProcessResult& p) {
                if (completion) completion(p.exit_code == 0 && !p.timed_out ? Result{NetworkStatus::Ok, "Disconnected."} :
                                           Result{NetworkStatus::Failed, safe_detail(p.output, "The device could not be disconnected.")});
            });
    }
    void stop() { processes_.cancel_all(); secret_agent_.stop(); }

private:
    mutable services::AsyncProcessRunner processes_;
    NetworkManagerSecretAgent secret_agent_;
    bool nmcli_available_ = false;
    std::string last_detail_;

    static std::string nmcli_path() {
        if (access("/usr/bin/nmcli", X_OK) == 0) return "/usr/bin/nmcli";
        if (access("/bin/nmcli", X_OK) == 0) return "/bin/nmcli";
        if (access("/usr/sbin/nmcli", X_OK) == 0) return "/usr/sbin/nmcli";
        if (access("/usr/local/bin/nmcli", X_OK) == 0) return "/usr/local/bin/nmcli";
        return {};
    }
    static bool valid_interface(const std::string& s) {
        if (s.empty() || s.size() > 15) return false;
        return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == ':'; });
    }
    static bool valid_bssid(const std::string& s) {
        if (s.size() != 17) return false;
        for (size_t i = 0; i < s.size(); ++i) {
            if (i % 3 == 2) { if (s[i] != ':') return false; }
            else if (!std::isxdigit((unsigned char)s[i])) return false;
        }
        return true;
    }
    static std::vector<std::string> split_nmcli(const std::string& line) {
        std::vector<std::string> fields(1);
        bool escape = false;
        for (char c : line) {
            if (escape) { fields.back().push_back(c); escape = false; }
            else if (c == '\\') escape = true;
            else if (c == ':') fields.emplace_back();
            else if (c != '\r') fields.back().push_back(c);
        }
        if (escape) fields.back().push_back('\\');
        return fields;
    }
    static std::vector<AccessPoint> parse_access_points(const std::string& output) {
        std::vector<AccessPoint> result;
        size_t start = 0;
        while (start < output.size()) {
            size_t end = output.find('\n', start);
            if (end == std::string::npos) end = output.size();
            std::string line = output.substr(start, end - start); start = end + 1;
            if (line.empty()) continue;
            auto f = split_nmcli(line); if (f.size() < 5) continue;
            AccessPoint ap; ap.in_use = f[0] == "*"; ap.ssid = f[1]; ap.bssid = f[2];
            ap.signal = std::clamp(std::atoi(f[3].c_str()), 0, 100); ap.security = f[4];
            if (!ap.ssid.empty() && valid_bssid(ap.bssid)) result.push_back(std::move(ap));
        }
        std::stable_sort(result.begin(), result.end(), [](const AccessPoint& a, const AccessPoint& b) {
            if (a.in_use != b.in_use) return a.in_use > b.in_use;
            return a.signal > b.signal;
        });
        return result;
    }
    static std::string safe_detail(std::string output, const std::string& fallback) {
        // Redact common password-like fields and cap command output before presenting it.
        const std::vector<std::string> keys = {"psk=", "password=", "802-11-wireless-security.psk:"};
        for (const auto& key : keys) {
            size_t p = 0;
            while ((p = output.find(key, p)) != std::string::npos) {
                size_t end = output.find_first_of(" \r\n,;", p + key.size());
                if (end == std::string::npos) end = output.size();
                output.replace(p + key.size(), end - p - key.size(), "[redacted]");
                p += key.size() + 10;
            }
        }
        output.erase(std::remove(output.begin(), output.end(), '\0'), output.end());
        while (!output.empty() && (output.back() == '\n' || output.back() == '\r' || output.back() == ' ')) output.pop_back();
        if (output.empty()) return fallback;
        if (output.size() > 500) output.resize(500);
        return output;
    }
    static std::string classify_connect_error(const std::string& output) {
        const std::string detail = safe_detail(output, "NetworkManager could not activate the Wi-Fi connection.");
        const std::string l = [&] { std::string x = detail; std::transform(x.begin(), x.end(), x.begin(), [](unsigned char c){ return (char)std::tolower(c); }); return x; }();
        if (l.find("no secrets") != std::string::npos || l.find("no agents") != std::string::npos)
            return "NetworkManager could not obtain Wi-Fi credentials. Check that Xlight's SecretAgent is registered and that the network allows interactive secrets. " + detail;
        if (l.find("secrets were required") != std::string::npos || l.find("password") != std::string::npos || l.find("psk") != std::string::npos)
            return "NetworkManager rejected or could not retrieve the network secret. Re-enter the Wi-Fi password. " + detail;
        if (l.find("dhcp") != std::string::npos || l.find("ip-config") != std::string::npos)
            return "Wi-Fi authentication may have succeeded, but IP configuration failed. Check the router's DHCP service. " + detail;
        if (l.find("permission") != std::string::npos || l.find("not authorized") != std::string::npos)
            return "NetworkManager denied the operation. A polkit authorization may be required. " + detail;
        return detail;
    }
};

} // namespace xlight::network

