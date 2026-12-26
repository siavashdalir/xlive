// xlight_files.cpp - Standalone single-instance native tabbed File Explorer for Xlight (xlive).
#include <X11/Xlib.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#ifdef HAVE_DBUS
#include <dbus/dbus.h>
#endif

#include "file_explorer.hpp"
#include "file_dialog.hpp"

static void on_child(int) {
    while (waitpid(-1, nullptr, WNOHANG) > 0) {}
}

static int xfiles_xerror(Display*, XErrorEvent*) {
    return 0;
}

static std::string ipc_socket_path() {
    const char* disp = getenv("DISPLAY");
    std::string d = disp ? disp : ":0";
    for (char& c : d) {
        if (c == ':' || c == '/' || c == '.') c = '_';
    }
    return "/tmp/xlight-files-" + std::to_string((unsigned long)getuid()) + "-" + d + ".sock";
}

static bool send_to_existing_instance(const std::string& target, bool open_props) {
    std::string spath = ipc_socket_path();
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (spath.size() >= sizeof(addr.sun_path)) { close(fd); return false; }
    std::strcpy(addr.sun_path, spath.c_str());

    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    std::string msg = (open_props ? "PROPS " : "OPEN ") + target + "\n";
    size_t off = 0;
    while (off < msg.size()) {
        ssize_t n = write(fd, msg.data() + off, msg.size() - off);
        if (n <= 0) break;
        off += (size_t)n;
    }
    close(fd);
    return true;
}

static int start_ipc_server() {
    std::string spath = ipc_socket_path();
    unlink(spath.c_str());
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (spath.size() >= sizeof(addr.sun_path)) { close(fd); return -1; }
    std::strcpy(addr.sun_path, spath.c_str());

    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    return fd;
}

static void handle_ipc_accept(int srv_fd) {
    while (true) {
        int cfd = accept(srv_fd, nullptr, nullptr);
        if (cfd < 0) break;
        fcntl(cfd, F_SETFL, fcntl(cfd, F_GETFL, 0) & ~O_NONBLOCK);
        std::string cmd;
        char buf[1024];
        while (true) {
            ssize_t n = read(cfd, buf, sizeof(buf));
            if (n > 0) cmd.append(buf, (size_t)n);
            else break;
        }
        close(cfd);

        std::string line = sysutil::trim(cmd);
        if (line.rfind("OPEN ", 0) == 0) {
            xfiles::explorer_mgr().open_or_select_in_existing(line.substr(5), false);
        } else if (line.rfind("PROPS ", 0) == 0) {
            xfiles::explorer_mgr().open_or_select_in_existing(line.substr(6), true);
        }
    }
}

#ifdef HAVE_DBUS
struct DbusFm1 {
    DBusConnection* conn = nullptr;
    int fd = -1;
    bool got_call = false;

    static DBusHandlerResult on_message(DBusConnection* c, DBusMessage* msg, void* user_data) {
        auto* self = static_cast<DbusFm1*>(user_data);
        if (dbus_message_get_type(msg) == DBUS_MESSAGE_TYPE_METHOD_CALL) {
            bool is_folders = dbus_message_is_method_call(msg, "org.freedesktop.FileManager1", "ShowFolders");
            bool is_items   = dbus_message_is_method_call(msg, "org.freedesktop.FileManager1", "ShowItems");
            bool is_props   = dbus_message_is_method_call(msg, "org.freedesktop.FileManager1", "ShowItemProperties");
            if (is_folders || is_items || is_props) {
                self->got_call = true;
                DBusMessageIter iter, arr;
                if (dbus_message_iter_init(msg, &iter) &&
                    dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_ARRAY) {
                    dbus_message_iter_recurse(&iter, &arr);
                    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRING) {
                        const char* uri = nullptr;
                        dbus_message_iter_get_basic(&arr, &uri);
                        if (uri && *uri) {
                            xfiles::explorer_mgr().open_or_select_in_existing(uri, is_props);
                        }
                        dbus_message_iter_next(&arr);
                    }
                }
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_connection_send(c, reply, nullptr);
                    dbus_message_unref(reply);
                    dbus_connection_flush(c);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Peer", "Ping")) {
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_connection_send(c, reply, nullptr);
                    dbus_message_unref(reply);
                    dbus_connection_flush(c);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
                const char* xml =
                    "<node><interface name=\"org.freedesktop.FileManager1\">"
                    "<method name=\"ShowFolders\"><arg type=\"as\" name=\"URIs\" direction=\"in\"/><arg type=\"s\" name=\"StartupId\" direction=\"in\"/></method>"
                    "<method name=\"ShowItems\"><arg type=\"as\" name=\"URIs\" direction=\"in\"/><arg type=\"s\" name=\"StartupId\" direction=\"in\"/></method>"
                    "<method name=\"ShowItemProperties\"><arg type=\"as\" name=\"URIs\" direction=\"in\"/><arg type=\"s\" name=\"StartupId\" direction=\"in\"/></method>"
                    "</interface></node>";
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
                    dbus_connection_send(c, reply, nullptr);
                    dbus_message_unref(reply);
                    dbus_connection_flush(c);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    bool init() {
        DBusError err;
        dbus_error_init(&err);
        conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
        if (dbus_error_is_set(&err) || !conn) {
            dbus_error_free(&err);
            conn = nullptr;
            return false;
        }
        dbus_connection_set_exit_on_disconnect(conn, FALSE);
        dbus_connection_add_filter(conn, &DbusFm1::on_message, this, nullptr);
        int ret = dbus_bus_request_name(conn, "org.freedesktop.FileManager1",
                                        DBUS_NAME_FLAG_REPLACE_EXISTING | DBUS_NAME_FLAG_ALLOW_REPLACEMENT,
                                        &err);
        if (dbus_error_is_set(&err) || ret < 0) {
            dbus_error_free(&err);
        }
        dbus_connection_get_unix_fd(conn, &fd);
        return true;
    }

    void dispatch() {
        if (!conn) return;
        dbus_connection_read_write(conn, 0);
        while (dbus_connection_dispatch(conn) == DBUS_DISPATCH_DATA_REMAINS) {}
    }

    void shutdown() {
        if (conn) {
            dbus_connection_unref(conn);
            conn = nullptr;
        }
    }
};

struct DbusPortal {
    struct ActiveReq {
        std::string handle;
        DBusMessage* msg = nullptr;
        std::shared_ptr<xlight::files::NativeFileDialog> dialog;
        xfiles::PickerRequest req;
    };

    DBusConnection* conn = nullptr;
    int fd = -1;
    bool quit_requested = false;
    // Only one modal X11 chooser is displayed at a time, but concurrent portal
    // callers are queued instead of receiving a spurious "other error" response.
    std::vector<ActiveReq> active;
    std::vector<ActiveReq> pending;

    static std::string read_byte_array(DBusMessageIter* iter) {
        if (dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_ARRAY ||
            dbus_message_iter_get_element_type(iter) != DBUS_TYPE_BYTE) {
            return "";
        }
        DBusMessageIter arr;
        dbus_message_iter_recurse(iter, &arr);
        const unsigned char* bytes = nullptr;
        int nbytes = 0;
        dbus_message_iter_get_fixed_array(&arr, &bytes, &nbytes);
        if (!bytes || nbytes <= 0) return "";
        std::string s(reinterpret_cast<const char*>(bytes), (size_t)nbytes);
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }

    static xfiles::PickerFilter read_filter_struct(DBusMessageIter* iter) {
        xfiles::PickerFilter flt;
        if (dbus_message_iter_get_arg_type(iter) != DBUS_TYPE_STRUCT) return flt;
        DBusMessageIter st;
        dbus_message_iter_recurse(iter, &st);
        if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING) {
            const char* lbl = nullptr;
            dbus_message_iter_get_basic(&st, &lbl);
            if (lbl) flt.label = lbl;
        }
        if (dbus_message_iter_next(&st) && dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_ARRAY) {
            DBusMessageIter rules_arr;
            dbus_message_iter_recurse(&st, &rules_arr);
            while (dbus_message_iter_get_arg_type(&rules_arr) == DBUS_TYPE_STRUCT) {
                DBusMessageIter rule_st;
                dbus_message_iter_recurse(&rules_arr, &rule_st);
                xfiles::PickerFilterRule r;
                if (dbus_message_iter_get_arg_type(&rule_st) == DBUS_TYPE_UINT32) {
                    dbus_uint32_t t = 0;
                    dbus_message_iter_get_basic(&rule_st, &t);
                    r.type = (int)t;
                }
                if (dbus_message_iter_next(&rule_st) &&
                    dbus_message_iter_get_arg_type(&rule_st) == DBUS_TYPE_STRING) {
                    const char* pat = nullptr;
                    dbus_message_iter_get_basic(&rule_st, &pat);
                    if (pat) r.pattern = pat;
                }
                if (!r.pattern.empty()) flt.rules.push_back(std::move(r));
                dbus_message_iter_next(&rules_arr);
            }
        }
        return flt;
    }

    static void parse_options(DBusMessageIter* dict_iter, xfiles::PickerRequest& req,
                              bool& multiple_out, bool& directory_out) {
        if (dbus_message_iter_get_arg_type(dict_iter) != DBUS_TYPE_ARRAY) return;
        DBusMessageIter entries;
        dbus_message_iter_recurse(dict_iter, &entries);
        bool has_cur_flt = false;
        xfiles::PickerFilter cur_flt;

        while (dbus_message_iter_get_arg_type(&entries) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter kv;
            dbus_message_iter_recurse(&entries, &kv);
            const char* key = nullptr;
            if (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&kv, &key);
            }
            if (key && dbus_message_iter_next(&kv) &&
                dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                DBusMessageIter var;
                dbus_message_iter_recurse(&kv, &var);
                int vtype = dbus_message_iter_get_arg_type(&var);

                if (std::strcmp(key, "accept_label") == 0 && vtype == DBUS_TYPE_STRING) {
                    const char* s = nullptr;
                    dbus_message_iter_get_basic(&var, &s);
                    if (s) req.accept_label = s;
                } else if (std::strcmp(key, "multiple") == 0 && vtype == DBUS_TYPE_BOOLEAN) {
                    dbus_bool_t b = FALSE;
                    dbus_message_iter_get_basic(&var, &b);
                    multiple_out = (b != FALSE);
                } else if (std::strcmp(key, "directory") == 0 && vtype == DBUS_TYPE_BOOLEAN) {
                    dbus_bool_t b = FALSE;
                    dbus_message_iter_get_basic(&var, &b);
                    directory_out = (b != FALSE);
                } else if (std::strcmp(key, "current_name") == 0 && vtype == DBUS_TYPE_STRING) {
                    const char* s = nullptr;
                    dbus_message_iter_get_basic(&var, &s);
                    if (s) req.initial_filename = s;
                } else if (std::strcmp(key, "current_folder") == 0 && vtype == DBUS_TYPE_ARRAY) {
                    std::string p = read_byte_array(&var);
                    if (!p.empty()) req.initial_folder = p;
                } else if (std::strcmp(key, "current_file") == 0 && vtype == DBUS_TYPE_ARRAY) {
                    std::string p = read_byte_array(&var);
                    if (!p.empty()) {
                        if (req.initial_folder.empty()) req.initial_folder = xfiles::parent_path(p);
                        if (req.initial_filename.empty()) req.initial_filename = xfiles::basename_of(p);
                    }
                } else if (std::strcmp(key, "files") == 0 && vtype == DBUS_TYPE_ARRAY) {
                    DBusMessageIter arr;
                    dbus_message_iter_recurse(&var, &arr);
                    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_ARRAY) {
                        std::string fn = read_byte_array(&arr);
                        if (!fn.empty()) req.save_files.push_back(std::move(fn));
                        dbus_message_iter_next(&arr);
                    }
                } else if (std::strcmp(key, "filters") == 0 && vtype == DBUS_TYPE_ARRAY) {
                    DBusMessageIter arr;
                    dbus_message_iter_recurse(&var, &arr);
                    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT) {
                        xfiles::PickerFilter flt = read_filter_struct(&arr);
                        if (!flt.label.empty()) req.filters.push_back(std::move(flt));
                        dbus_message_iter_next(&arr);
                    }
                } else if (std::strcmp(key, "current_filter") == 0 && vtype == DBUS_TYPE_STRUCT) {
                    cur_flt = read_filter_struct(&var);
                    has_cur_flt = !cur_flt.label.empty();
                }
            }
            dbus_message_iter_next(&entries);
        }

        if (has_cur_flt) {
            for (int i = 0; i < (int)req.filters.size(); i++) {
                if (req.filters[(size_t)i].label == cur_flt.label) {
                    req.current_filter_idx = i;
                    return;
                }
            }
            req.filters.push_back(std::move(cur_flt));
            req.current_filter_idx = (int)req.filters.size() - 1;
        }
    }

    static void append_filter_struct(DBusMessageIter* parent, const xfiles::PickerFilter& flt) {
        DBusMessageIter st, rules_arr;
        dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, nullptr, &st);
        const char* lbl = flt.label.c_str();
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &lbl);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "(us)", &rules_arr);
        for (const auto& r : flt.rules) {
            DBusMessageIter rs;
            dbus_message_iter_open_container(&rules_arr, DBUS_TYPE_STRUCT, nullptr, &rs);
            dbus_uint32_t t = (dbus_uint32_t)r.type;
            const char* pat = r.pattern.c_str();
            dbus_message_iter_append_basic(&rs, DBUS_TYPE_UINT32, &t);
            dbus_message_iter_append_basic(&rs, DBUS_TYPE_STRING, &pat);
            dbus_message_iter_close_container(&rules_arr, &rs);
        }
        dbus_message_iter_close_container(&st, &rules_arr);
        dbus_message_iter_close_container(parent, &st);
    }

    static xlight::files::FileDialogOptions make_dialog_options(const xfiles::PickerRequest& req) {
        xlight::files::FileDialogOptions out;
        out.title = req.title;
        out.initial_directory = req.initial_folder;
        out.suggested_name = req.initial_filename;
        out.accept_label = req.accept_label;
        out.remember_recent_locations = false;
        out.allow_create_folder = true;
        if (req.mode == xfiles::PickerMode::SaveFile) {
            out.mode = xlight::files::DialogMode::SaveFile;
        } else if (req.mode == xfiles::PickerMode::SelectFolder ||
                   req.mode == xfiles::PickerMode::SaveFiles) {
            out.mode = xlight::files::DialogMode::SelectFolder;
        } else if (req.mode == xfiles::PickerMode::OpenMultiple) {
            out.mode = xlight::files::DialogMode::OpenFiles;
        } else {
            out.mode = xlight::files::DialogMode::OpenFile;
        }
        for (const auto& source : req.filters) {
            xlight::files::FileFilter filter;
            filter.label = source.label;
            for (const auto& rule : source.rules) {
                // XDG FileChooser rule type 0 is a glob and type 1 is a MIME type.
                if (rule.type == 0) {
                    const std::string& pattern = rule.pattern;
                    if (pattern == "*" || pattern == "*.*") continue;
                    filter.globs.push_back(pattern);
                    if (pattern.size() > 2 && pattern[0] == '*' && pattern[1] == '.')
                        filter.extensions.push_back(pattern.substr(1));
                    else if (!pattern.empty() && pattern[0] == '.')
                        filter.extensions.push_back(pattern);
                } else if (rule.type == 1) {
                    filter.mime_types.push_back(rule.pattern);
                }
            }
            out.filters.push_back(std::move(filter));
        }
        if (!out.filters.empty()) {
            out.active_filter = req.current_filter_idx >= 0 &&
                req.current_filter_idx < (int)out.filters.size()
                ? (size_t)req.current_filter_idx : 0;
        }
        return out;
    }

    static std::string unique_save_path(const std::string& directory, const std::string& original) {
        const std::string base = xfiles::basename_of(original);
        if (base.empty()) return {};
        auto join = [&](const std::string& name) {
            return directory == "/" ? "/" + name : directory + "/" + name;
        };
        struct stat st{};
        if (lstat(join(base).c_str(), &st) != 0 && errno == ENOENT) return join(base);
        const size_t dot = base.find_last_of('.');
        const bool has_ext = dot != std::string::npos && dot > 0;
        const std::string stem = has_ext ? base.substr(0, dot) : base;
        const std::string ext = has_ext ? base.substr(dot) : std::string{};
        for (unsigned i = 1; i < 10000; ++i) {
            const std::string candidate = stem + " (" + std::to_string(i) + ")" + ext;
            const std::string path = join(candidate);
            if (lstat(path.c_str(), &st) != 0 && errno == ENOENT) return path;
        }
        return {};
    }

    void finish_dialog(const std::string& handle, const xlight::files::DialogResult& result) {
        for (auto& item : active) {
            if (item.handle != handle) continue;
            std::vector<std::string> paths = result.paths;
            bool accepted = result.accepted;
            const int filter_idx = item.dialog ? item.dialog->active_filter_index() : item.req.current_filter_idx;
            if (accepted && item.req.mode == xfiles::PickerMode::SaveFiles) {
                if (paths.empty()) accepted = false;
                else {
                    const std::string directory = paths.front();
                    paths.clear();
                    for (const auto& file : item.req.save_files) {
                        const std::string target = unique_save_path(directory, file);
                        if (target.empty()) { accepted = false; paths.clear(); break; }
                        paths.push_back(target);
                    }
                    // SaveFiles results correspond to the caller's requested names.
                    // An empty files list therefore produces an empty URI list, not
                    // a URI for the containing directory.
                }
            }
            finish_req(handle, accepted ? 0u : 1u, paths, filter_idx);
            start_next_request();
            return;
        }
    }

    void send_reply(DBusMessage* msg, dbus_uint32_t response,
                    const std::vector<std::string>& paths,
                    const xfiles::PickerRequest& req, int filter_idx) {
        if (!conn || !msg) return;
        DBusMessage* reply = dbus_message_new_method_return(msg);
        if (!reply) return;

        DBusMessageIter iter, dict;
        dbus_message_iter_init_append(reply, &iter);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_UINT32, &response);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);

        if (response == 0) {
            DBusMessageIter kv, var, arr;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &kv);
            const char* k_uris = "uris";
            dbus_message_iter_append_basic(&kv, DBUS_TYPE_STRING, &k_uris);
            dbus_message_iter_open_container(&kv, DBUS_TYPE_VARIANT, "as", &var);
            dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
            for (const auto& p : paths) {
                std::string uri = xfiles::encode_file_uri(p);
                const char* u = uri.c_str();
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &u);
            }
            dbus_message_iter_close_container(&var, &arr);
            dbus_message_iter_close_container(&kv, &var);
            dbus_message_iter_close_container(&dict, &kv);

            if (filter_idx >= 0 && filter_idx < (int)req.filters.size()) {
                DBusMessageIter fkv, fvar;
                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &fkv);
                const char* k_flt = "current_filter";
                dbus_message_iter_append_basic(&fkv, DBUS_TYPE_STRING, &k_flt);
                dbus_message_iter_open_container(&fkv, DBUS_TYPE_VARIANT, "(sa(us))", &fvar);
                append_filter_struct(&fvar, req.filters[(size_t)filter_idx]);
                dbus_message_iter_close_container(&fkv, &fvar);
                dbus_message_iter_close_container(&dict, &fkv);
            }
        }

        dbus_message_iter_close_container(&iter, &dict);
        dbus_connection_send(conn, reply, nullptr);
        dbus_message_unref(reply);
        dbus_connection_flush(conn);
    }

    void finish_req(const std::string& handle, dbus_uint32_t response,
                    const std::vector<std::string>& paths, int filter_idx) {
        for (size_t i = 0; i < active.size(); i++) {
            if (active[i].handle == handle) {
                ActiveReq ar = std::move(active[i]);
                active.erase(active.begin() + (ptrdiff_t)i);
                send_reply(ar.msg, response, paths, ar.req, filter_idx);
                if (ar.msg) dbus_message_unref(ar.msg);
                return;
            }
        }
    }

    void emit_created(const std::string& handle) {
        if (!conn) return;
        DBusMessage* created = dbus_message_new_signal(
            handle.c_str(), "org.freedesktop.impl.portal.Request", "Created");
        if (created) {
            dbus_connection_send(conn, created, nullptr);
            dbus_message_unref(created);
            dbus_connection_flush(conn);
        }
    }

    void start_next_request() {
        while (active.empty() && !pending.empty()) {
            ActiveReq next = std::move(pending.front());
            pending.erase(pending.begin());
            const std::string handle = next.handle;
            const Window transient = (Window)next.req.transient_for;
            next.dialog = std::make_shared<xlight::files::NativeFileDialog>(wm().dpy, transient);
            next.dialog->set_completion([this, handle](const xlight::files::DialogResult& result) {
                finish_dialog(handle, result);
            });
            active.push_back(std::move(next));

            const auto dialog_options = make_dialog_options(active.back().req);
            if (!active.back().dialog || !active.back().dialog->show(dialog_options)) {
                finish_req(handle, 2u, {}, -1); // portal response 2 = other error
                continue;
            }

            return;
        }
    }

    static DBusHandlerResult on_message(DBusConnection* c, DBusMessage* msg, void* user_data) {
        auto* self = static_cast<DbusPortal*>(user_data);
        int mtype = dbus_message_get_type(msg);

        if (mtype == DBUS_MESSAGE_TYPE_SIGNAL &&
            dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameLost")) {
            const char* nm = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &nm, DBUS_TYPE_INVALID) &&
                nm && std::strcmp(nm, "org.freedesktop.impl.portal.desktop.xlight") == 0) {
                self->quit_requested = true;
            }
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }

        if (mtype != DBUS_MESSAGE_TYPE_METHOD_CALL) {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }

        if (dbus_message_is_method_call(msg, "org.freedesktop.impl.portal.Request", "Close")) {
            const char* path = dbus_message_get_path(msg);
            if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                dbus_connection_send(c, reply, nullptr);
                dbus_message_unref(reply);
                dbus_connection_flush(c);
            }
            if (path) {
                bool removed_active = false;
                for (size_t i = 0; i < self->active.size(); i++) {
                    if (self->active[i].handle == path) {
                        ActiveReq ar = std::move(self->active[i]);
                        self->active.erase(self->active.begin() + (ptrdiff_t)i);
                        if (ar.dialog) ar.dialog->close(false);
                        self->send_reply(ar.msg, 1, {}, ar.req, -1);
                        if (ar.msg) dbus_message_unref(ar.msg);
                        removed_active = true;
                        break;
                    }
                }
                if (removed_active) {
                    self->start_next_request();
                } else {
                    for (size_t i = 0; i < self->pending.size(); i++) {
                        if (self->pending[i].handle == path) {
                            ActiveReq ar = std::move(self->pending[i]);
                            self->pending.erase(self->pending.begin() + (ptrdiff_t)i);
                            self->send_reply(ar.msg, 1, {}, ar.req, -1);
                            if (ar.msg) dbus_message_unref(ar.msg);
                            break;
                        }
                    }
                }
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
            const char* iface = nullptr;
            const char* property = nullptr;
            if (!dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface,
                                       DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID))
                return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
            const bool is_file_chooser = iface &&
                std::strcmp(iface, "org.freedesktop.impl.portal.FileChooser") == 0;
            const bool is_request = iface &&
                std::strcmp(iface, "org.freedesktop.impl.portal.Request") == 0;
            if (!is_file_chooser && !is_request) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
            if (!property || std::strcmp(property, "version") != 0) {
                DBusMessage* err = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY,
                    is_request ? "Unknown Request property" : "Unknown FileChooser property");
                if (err) {
                    dbus_connection_send(c, err, nullptr);
                    dbus_message_unref(err);
                    dbus_connection_flush(c);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }
            DBusMessage* reply = dbus_message_new_method_return(msg);
            if (reply) {
                DBusMessageIter it, var;
                dbus_uint32_t version = is_file_chooser ? 3u : 2u;
                dbus_message_iter_init_append(reply, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "u", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &version);
                dbus_message_iter_close_container(&it, &var);
                dbus_connection_send(c, reply, nullptr);
                dbus_message_unref(reply);
                dbus_connection_flush(c);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
            const char* iface = nullptr;
            if (!dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID) || !iface)
                return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
            const bool is_file_chooser = std::strcmp(iface, "org.freedesktop.impl.portal.FileChooser") == 0;
            const bool is_request = std::strcmp(iface, "org.freedesktop.impl.portal.Request") == 0;
            if (!is_file_chooser && !is_request) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
            DBusMessage* reply = dbus_message_new_method_return(msg);
            if (reply) {
                DBusMessageIter it, dict, entry, var;
                dbus_uint32_t version = is_file_chooser ? 3u : 2u;
                const char* key = "version";
                dbus_message_iter_init_append(reply, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
                dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &version);
                dbus_message_iter_close_container(&entry, &var);
                dbus_message_iter_close_container(&dict, &entry);
                dbus_message_iter_close_container(&it, &dict);
                dbus_connection_send(c, reply, nullptr);
                dbus_message_unref(reply);
                dbus_connection_flush(c);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        bool is_open  = dbus_message_is_method_call(msg, "org.freedesktop.impl.portal.FileChooser", "OpenFile");
        bool is_save  = dbus_message_is_method_call(msg, "org.freedesktop.impl.portal.FileChooser", "SaveFile");
        bool is_saves = dbus_message_is_method_call(msg, "org.freedesktop.impl.portal.FileChooser", "SaveFiles");
        if (is_open || is_save || is_saves) {
            DBusMessageIter iter;
            if (!dbus_message_iter_init(msg, &iter)) return DBUS_HANDLER_RESULT_HANDLED;

            const char* handle = nullptr;
            const char* app_id = nullptr;
            const char* parent_win = nullptr;
            const char* title = nullptr;

            if (dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_OBJECT_PATH)
                dbus_message_iter_get_basic(&iter, &handle);
            if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_STRING)
                dbus_message_iter_get_basic(&iter, &app_id);
            if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_STRING)
                dbus_message_iter_get_basic(&iter, &parent_win);
            if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_STRING)
                dbus_message_iter_get_basic(&iter, &title);

            xfiles::PickerRequest req;
            if (title) req.title = title;
            if (parent_win && std::strncmp(parent_win, "x11:", 4) == 0) {
                req.transient_for = std::strtoul(parent_win + 4, nullptr, 0);
            }

            bool multiple = false, directory = false;
            if (dbus_message_iter_next(&iter)) {
                parse_options(&iter, req, multiple, directory);
            }

            if (is_save) req.mode = xfiles::PickerMode::SaveFile;
            else if (is_saves) req.mode = xfiles::PickerMode::SaveFiles;
            else if (directory) req.mode = xfiles::PickerMode::SelectFolder;
            else if (multiple) req.mode = xfiles::PickerMode::OpenMultiple;
            else req.mode = xfiles::PickerMode::OpenFile;

            std::string hstr = handle ? handle : "";
            if (hstr.empty()) {
                DBusMessage* error = dbus_message_new_error(msg, DBUS_ERROR_INVALID_ARGS,
                    "FileChooser request is missing its request object path");
                if (error) {
                    dbus_connection_send(c, error, nullptr);
                    dbus_message_unref(error);
                    dbus_connection_flush(c);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }

            // Queue concurrent requests. The UI remains a single modal chooser,
            // but clients are not failed merely because another request is open.
            ActiveReq ar;
            ar.handle = hstr;
            ar.msg = dbus_message_ref(msg);
            ar.req = std::move(req);
            self->pending.push_back(std::move(ar));
            // The request is now registered in active/pending state and can
            // receive Request.Close, even while it waits for the modal UI slot.
            self->emit_created(hstr);
            self->start_next_request();
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Peer", "Ping")) {
            if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                dbus_connection_send(c, reply, nullptr);
                dbus_message_unref(reply);
                dbus_connection_flush(c);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
            const char* xml =
                "<node>"
                "<interface name=\"org.freedesktop.impl.portal.FileChooser\">"
                "<method name=\"OpenFile\">"
                "<arg type=\"o\" name=\"handle\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"title\" direction=\"in\"/>"
                "<arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
                "<arg type=\"u\" name=\"response\" direction=\"out\"/>"
                "<arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
                "</method>"
                "<method name=\"SaveFile\">"
                "<arg type=\"o\" name=\"handle\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"title\" direction=\"in\"/>"
                "<arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
                "<arg type=\"u\" name=\"response\" direction=\"out\"/>"
                "<arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
                "</method>"
                "<method name=\"SaveFiles\">"
                "<arg type=\"o\" name=\"handle\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"parent_window\" direction=\"in\"/>"
                "<arg type=\"s\" name=\"title\" direction=\"in\"/>"
                "<arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
                "<arg type=\"u\" name=\"response\" direction=\"out\"/>"
                "<arg type=\"a{sv}\" name=\"results\" direction=\"out\"/>"
                "</method>"
                "<property name=\"version\" type=\"u\" access=\"read\"/>"
                "</interface>"
                "<interface name=\"org.freedesktop.DBus.Properties\">"
                "<method name=\"Get\"><arg type=\"s\" name=\"interface\" direction=\"in\"/><arg type=\"s\" name=\"property\" direction=\"in\"/><arg type=\"v\" name=\"value\" direction=\"out\"/></method>"
                "<method name=\"GetAll\"><arg type=\"s\" name=\"interface\" direction=\"in\"/><arg type=\"a{sv}\" name=\"properties\" direction=\"out\"/></method>"
                "</interface>"
                "<interface name=\"org.freedesktop.impl.portal.Request\">"
                "<method name=\"Close\"/>"
                "<signal name=\"Created\"/>"
                "<property name=\"version\" type=\"u\" access=\"read\"/>"
                "</interface>"
                "</node>";
            if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
                dbus_connection_send(c, reply, nullptr);
                dbus_message_unref(reply);
                dbus_connection_flush(c);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    bool init() {
        DBusError err;
        dbus_error_init(&err);
        conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
        if (dbus_error_is_set(&err) || !conn) {
            dbus_error_free(&err);
            conn = nullptr;
            return false;
        }
        dbus_connection_set_exit_on_disconnect(conn, FALSE);
        dbus_connection_add_filter(conn, &DbusPortal::on_message, this, nullptr);
        dbus_bus_add_match(conn,
            "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameLost'", &err);
        if (dbus_error_is_set(&err)) {
            std::fprintf(stderr, "xlight-files --portal: cannot subscribe to NameLost: %s\n", err.message ? err.message : "unknown error");
            dbus_error_free(&err); dbus_connection_unref(conn); conn = nullptr; return false;
        }
        int ret = dbus_bus_request_name(conn, "org.freedesktop.impl.portal.desktop.xlight",
                                        DBUS_NAME_FLAG_REPLACE_EXISTING | DBUS_NAME_FLAG_ALLOW_REPLACEMENT,
                                        &err);
        if (dbus_error_is_set(&err) ||
            (ret != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER && ret != DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER)) {
            std::fprintf(stderr, "xlight-files --portal: cannot own portal backend name\n");
            if (dbus_error_is_set(&err)) dbus_error_free(&err);
            dbus_connection_unref(conn); conn = nullptr; return false;
        }
        dbus_error_free(&err);
        dbus_connection_get_unix_fd(conn, &fd);
        return true;
    }

    bool handle_xevent(XEvent& ev) {
        for (size_t i = 0; i < active.size(); ++i) {
            if (active[i].dialog && active[i].dialog->window() == ev.xany.window) {
                // A completion callback can erase this request from active while the
                // dialog is still processing the event. Keep a local owner until return.
                auto dialog = active[i].dialog;
                return dialog->handle_xevent(ev);
            }
        }
        return false;
    }

    void append_scan_pollfds(std::vector<pollfd>& pfds) const {
        for (const auto& item : active) {
            if (!item.dialog) continue;
            const int scan = item.dialog->scan_fd();
            if (scan >= 0) pfds.push_back({scan, POLLIN | POLLHUP | POLLERR, 0});
        }
    }

    void dispatch_scan_fd(int fd) {
        for (auto& item : active) {
            if (item.dialog && item.dialog->scan_fd() == fd) {
                auto dialog = item.dialog;
                dialog->dispatch_scan();
                return;
            }
        }
    }

    void dispatch() {
        if (!conn) return;
        dbus_connection_read_write(conn, 0);
        while (dbus_connection_dispatch(conn) == DBUS_DISPATCH_DATA_REMAINS) {}
        if (!dbus_connection_get_is_connected(conn)) quit_requested = true;
    }

    void shutdown() {
        for (auto& ar : active) {
            if (ar.msg) {
                send_reply(ar.msg, 1, {}, ar.req, -1);
                dbus_message_unref(ar.msg);
            }
            if (ar.dialog) ar.dialog->close(false);
        }
        active.clear();
        for (auto& ar : pending) {
            if (ar.msg) {
                send_reply(ar.msg, 1, {}, ar.req, -1);
                dbus_message_unref(ar.msg);
            }
        }
        pending.clear();
        if (conn) {
            dbus_connection_unref(conn);
            conn = nullptr;
        }
    }
};
#endif

int main(int argc, char** argv) {
    struct sigaction sa{};
    sa.sa_handler = on_child;
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, nullptr);

    bool new_window = false;
    bool open_props = false;
    bool dbus_service = false;
    bool portal_mode = false;
    std::string start_path;
    for (int i = 1; i < argc; i++) {
        if (!argv[i]) continue;
        std::string a = argv[i];
        if (a == "--new-window") new_window = true;
        else if (a == "--properties") open_props = true;
        else if (a == "--dbus-service") dbus_service = true;
        else if (a == "--portal") portal_mode = true;
        else if (a.rfind("--select=", 0) == 0) start_path = a.substr(9);
        else if (a.rfind("--show-item=", 0) == 0) start_path = a.substr(12);
        else if (a == "--select" || a == "--show-item") continue;
        else if (a.rfind("--", 0) == 0) continue;
        else if (start_path.empty()) start_path = a;
    }

    if (!start_path.empty() && start_path.rfind("file://", 0) != 0 && start_path[0] != '/') {
        char rp[4096];
        if (realpath(start_path.c_str(), rp)) start_path = rp;
    }

    if (!new_window && !dbus_service && !portal_mode) {
        std::string target = start_path.empty() ? xfiles::home_dir() : start_path;
        if (send_to_existing_instance(target, open_props)) return 0;
    }

    if (!lang::initialize()) {
        std::fprintf(stderr, "xlight-files: language database unavailable (%s); using source-language labels\n",
                     lang::last_error().c_str());
    }

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        std::fprintf(stderr, "xlight-files: cannot open X display\n");
        return 1;
    }
    XSetErrorHandler(xfiles_xerror);

    Window root = DefaultRootWindow(dpy);
    int scr = DefaultScreen(dpy);
    ui::ctx().init(dpy);

    auto& api = wm();
    api.dpy = dpy;
    api.root = root;
    api.scr_w = DisplayWidth(dpy, scr);
    api.scr_h = DisplayHeight(dpy, scr);
    api.spawn = [dpy](const char* cmd) {
        if (fork() == 0) {
            setsid();
            if (dpy) close(ConnectionNumber(dpy));
            execlp("sh", "sh", "-c", cmd, (char*)nullptr);
            _exit(1);
        }
    };
    api.restore_wm_focus = [dpy]() {
        Window w = xfiles::explorer_mgr().active_window();
        if (w) XSetInputFocus(dpy, w, RevertToPointerRoot, CurrentTime);
    };

    int ipc_fd = (new_window || portal_mode) ? -1 : start_ipc_server();
#ifdef HAVE_DBUS
    DbusFm1 dbus_fm;
    DbusPortal dbus_portal;
    if (portal_mode) {
        if (!dbus_portal.init()) {
            std::fprintf(stderr, "xlight-files --portal: failed to connect to session D-Bus\n");
            XCloseDisplay(dpy);
            return 1;
        }
    } else if (!new_window) {
        dbus_fm.init();
        if (dbus_service && dbus_fm.fd >= 0) {
            double deadline = anim::now_ms() + 800.0;
            while (!dbus_fm.got_call && anim::now_ms() < deadline) {
                dbus_fm.dispatch();
                if (dbus_fm.got_call) break;
                pollfd p{dbus_fm.fd, POLLIN, 0};
                poll(&p, 1, 50);
            }
        }
    }
#else
    if (portal_mode) {
        std::fprintf(stderr, "xlight-files --portal: built without D-Bus support\n");
        XCloseDisplay(dpy);
        return 1;
    }
#endif

    if (!portal_mode && !xfiles::explorer_mgr().has_open()) {
        xfiles::explorer_mgr().open_new(start_path);
        if (open_props && !start_path.empty()) {
            xfiles::explorer_mgr().open_or_select_in_existing(start_path, true);
        }
    }

    const int xfd = ConnectionNumber(dpy);
    auto keep_running = [&]() {
#ifdef HAVE_DBUS
        if (portal_mode) return !dbus_portal.quit_requested;
#endif
        return xfiles::explorer_mgr().has_open();
    };

    while (keep_running()) {
        XEvent ev;
        while (XPending(dpy)) {
            XNextEvent(dpy, &ev);
#ifdef HAVE_DBUS
            if (portal_mode && dbus_portal.handle_xevent(ev)) continue;
#endif
            if (wm().active_popup && wm().active_popup->is_open()) {
                if (wm().active_popup->handle_xevent(ev)) continue;
            }
            xfiles::explorer_mgr().handle_xevent(ev);
        }
#ifdef HAVE_DBUS
        if (portal_mode) dbus_portal.dispatch();
        else dbus_fm.dispatch();
#endif

        ui::ctx().sched.run(anim::now_ms());
        ui::ctx().flush_dirty();
        XFlush(dpy);

        if (!keep_running()) break;
        if (XPending(dpy)) continue;

        std::vector<pollfd> pfds;
        pfds.push_back({xfd, POLLIN, 0});
        int ipc_idx = -1, dbus_idx = -1, portal_idx = -1;
        if (ipc_fd >= 0) { ipc_idx = (int)pfds.size(); pfds.push_back({ipc_fd, POLLIN, 0}); }
#ifdef HAVE_DBUS
        if (portal_mode && dbus_portal.fd >= 0) {
            portal_idx = (int)pfds.size();
            pfds.push_back({dbus_portal.fd, POLLIN, 0});
        } else if (!portal_mode && dbus_fm.fd >= 0) {
            dbus_idx = (int)pfds.size();
            pfds.push_back({dbus_fm.fd, POLLIN, 0});
        }
#endif
        size_t portal_scan_start = pfds.size();
#ifdef HAVE_DBUS
        if (portal_mode) dbus_portal.append_scan_pollfds(pfds);
#endif
        size_t portal_scan_end = pfds.size();
        size_t async_start = pfds.size();
        wm().async.append_pollfds(pfds);

        int ret = poll(pfds.data(), (nfds_t)pfds.size(), ui::ctx().sched.timeout_ms(anim::now_ms()));
        if (pfds[0].revents & (POLLERR | POLLHUP)) break;
        if (ret > 0) {
            if (ipc_idx >= 0 && (pfds[(size_t)ipc_idx].revents & POLLIN)) handle_ipc_accept(ipc_fd);
#ifdef HAVE_DBUS
            if (dbus_idx >= 0 && (pfds[(size_t)dbus_idx].revents & (POLLIN | POLLERR | POLLHUP))) {
                dbus_fm.dispatch();
            }
            if (portal_idx >= 0 && (pfds[(size_t)portal_idx].revents & (POLLIN | POLLERR | POLLHUP))) {
                dbus_portal.dispatch();
            }
            for (size_t i = portal_scan_start; i < portal_scan_end; ++i) {
                if (pfds[i].revents & (POLLIN | POLLERR | POLLHUP)) dbus_portal.dispatch_scan_fd(pfds[i].fd);
            }
#endif
            if (pfds.size() > async_start) wm().async.handle_poll();
        }
    }

    wm().close_popup();
    xfiles::explorer_mgr().close_all();
    if (ipc_fd >= 0) {
        close(ipc_fd);
        unlink(ipc_socket_path().c_str());
    }
#ifdef HAVE_DBUS
    dbus_fm.shutdown();
    dbus_portal.shutdown();
#endif
    XCloseDisplay(dpy);
    return 0;
}
