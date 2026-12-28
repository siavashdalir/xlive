/*
 * Xlight GTK 3 legacy file-chooser bridge.
 *
 * This module redirects GtkFileChooserDialog widgets to the standard XDG
 * FileChooser portal.  The portal router then selects Xlight's backend.
 *
 * Important boundaries:
 *  - GTK 3 only.  The launcher uses GTK3_MODULES, never GTK_MODULES, so GTK 2
 *    applications are not asked to load this GTK 3 module.
 *  - GtkFileChooserNative is handled by GTK itself when GTK_USE_PORTAL=1.
 *  - GTK file-filter rules and extra widgets cannot be faithfully represented
 *    by the generic portal API from the public GtkFileChooserDialog API.  This
 *    bridge preserves action, multiple-selection, folder/name and parent
 *    window, but not app-specific extra widgets or filter rules.
 *  - If the portal cannot be reached, the original GTK dialog is shown as a
 *    fallback. Create-folder dialogs are not intercepted.
 *
 * The module is loaded into GTK 3 applications started directly or through
 * the user's D-Bus/systemd activation environment. Portal daemons are
 * detected and skipped so the GTK portal fallback cannot recursively invoke
 * the same bridge for its own chooser.
 */

#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <gio/gio.h>
#include <gmodule.h>
#include <unistd.h>
#include <string.h>

#define XLIGHT_PORTAL_NAME "org.freedesktop.portal.Desktop"
#define XLIGHT_PORTAL_PATH "/org/freedesktop/portal/desktop"
#define XLIGHT_PORTAL_IFACE "org.freedesktop.portal.FileChooser"
#define XLIGHT_REQUEST_IFACE "org.freedesktop.portal.Request"
#define XLIGHT_BUSY_KEY "xlight-gtk-picker-busy"
#define XLIGHT_SKIP_KEY "xlight-gtk-picker-skip-next-show"


typedef enum {
    XLIGHT_PICKER_FAILED = 0,
    XLIGHT_PICKER_ACCEPTED,
    XLIGHT_PICKER_CANCELLED
} XlightPickerOutcome;

typedef struct {
    GtkWidget *dialog;
    GMainLoop *loop;
    GDBusConnection *bus;
    guint subscription_id;
    gchar *request_path;
    gboolean method_done;
    gboolean response_done;
    gboolean method_failed;
    guint response_code;
    GPtrArray *paths; /* gchar*, free func g_free */
    GError *error;
} XlightPortalCall;

static GQuark busy_quark;
static GQuark skip_quark;
static gint token_counter = 0;
static gulong show_hook_id = 0;

static gboolean name_is_portal_process(const gchar *name)
{
    if (!name || !*name)
        return FALSE;
    return strstr(name, "xdg-desktop-portal") != NULL ||
           strstr(name, "portal-gtk") != NULL;
}

static gboolean process_is_portal_backend(void)
{
    const gchar *name = g_get_prgname();
    gchar *executable = NULL;
    gboolean is_portal;

    if (g_strcmp0(g_getenv("XLIGHT_GTK3_PICKER_BYPASS"), "1") == 0)
        return TRUE;

    is_portal = name_is_portal_process(name);
    if (is_portal)
        return TRUE;

    /* g_get_prgname() is normally the executable basename, but inspect the
     * actual executable too in case a service changed argv[0]. */
    executable = g_file_read_link("/proc/self/exe", NULL);
    is_portal = name_is_portal_process(executable);
    g_free(executable);
    return is_portal;
}

static gchar *xlight_parent_identifier(GtkWidget *dialog)
{
    GtkWindow *parent = NULL;
    GtkWidget *top = gtk_widget_get_toplevel(dialog);
    GdkWindow *gdk_window = NULL;

    if (GTK_IS_WINDOW(dialog)) {
        /* The chooser is itself a GtkWindow. Parent the portal to the
         * application's owner window, never to the hidden chooser being
         * replaced. If no owner exists, the portal parent id stays empty. */
        parent = gtk_window_get_transient_for(GTK_WINDOW(dialog));
        if (!parent && top != dialog && GTK_IS_WINDOW(top))
            parent = GTK_WINDOW(top);
    } else if (GTK_IS_WINDOW(top)) {
        parent = GTK_WINDOW(top);
    }

    if (!parent)
        return g_strdup("");

    gdk_window = gtk_widget_get_window(GTK_WIDGET(parent));
    if (gdk_window && GDK_IS_X11_WINDOW(gdk_window)) {
        Window xid = gdk_x11_window_get_xid(gdk_window);
        return g_strdup_printf("x11:0x%lx", (unsigned long)xid);
    }

    return g_strdup("");
}

static gchar *xlight_strip_mnemonics(const gchar *label)
{
    GString *out;
    const gchar *p;

    if (!label || !*label)
        return NULL;

    out = g_string_new(NULL);
    for (p = label; *p; ++p) {
        if (*p == '_') {
            if (p[1] == '_') {
                g_string_append_c(out, '_');
                ++p;
            }
            continue;
        }
        g_string_append_c(out, *p);
    }
    if (out->len == 0) {
        g_string_free(out, TRUE);
        return NULL;
    }
    return g_string_free(out, FALSE);
}

static gchar *xlight_normalize_accept_label(const gchar *label,
                                            gboolean use_underline)
{
    static const struct {
        const gchar *stock_id;
        const gchar *text;
    } stock_map[] = {
        { "gtk-open", "Open" },
        { "gtk-save", "Save" },
        { "gtk-save-as", "Save As" },
        { "gtk-ok", "OK" },
        { "gtk-apply", "Apply" },
        { "gtk-yes", "Yes" },
        { "gtk-add", "Add" },
        { "gtk-directory", "Select" },
    };
    guint i;

    if (!label || !*label)
        return NULL;

    if (g_str_has_prefix(label, "gtk-")) {
        for (i = 0; i < G_N_ELEMENTS(stock_map); ++i) {
            if (g_strcmp0(label, stock_map[i].stock_id) == 0)
                return g_strdup(stock_map[i].text);
        }
        return NULL;
    }

    if (use_underline)
        return xlight_strip_mnemonics(label);
    return g_strdup(label);
}

static gchar *xlight_accept_label(GtkWidget *dialog)
{
    GtkWidget *button = gtk_dialog_get_widget_for_response(
        GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    if (!button)
        button = gtk_dialog_get_widget_for_response(
            GTK_DIALOG(dialog), GTK_RESPONSE_OK);
    if (button && GTK_IS_BUTTON(button)) {
        const gchar *label = gtk_button_get_label(GTK_BUTTON(button));
        gboolean use_underline =
            gtk_button_get_use_underline(GTK_BUTTON(button));
        return xlight_normalize_accept_label(label, use_underline);
    }
    return NULL;
}

static gchar *xlight_request_path(GDBusConnection *bus, const gchar *token)
{
    const gchar *unique_name = g_dbus_connection_get_unique_name(bus);
    gchar *sender;
    gchar *p;
    gchar *path;

    if (!unique_name || unique_name[0] != ':')
        return NULL;

    sender = g_strdup(unique_name + 1);
    for (p = sender; *p; ++p) {
        if (*p == '.')
            *p = '_';
    }

    path = g_strdup_printf("/org/freedesktop/portal/desktop/request/%s/%s",
                           sender, token);
    g_free(sender);
    return path;
}

static void xlight_response_signal(GDBusConnection *connection,
                                   const gchar *sender_name,
                                   const gchar *object_path,
                                   const gchar *interface_name,
                                   const gchar *signal_name,
                                   GVariant *parameters,
                                   gpointer user_data)
{
    XlightPortalCall *call = (XlightPortalCall *)user_data;
    GVariant *results = NULL;
    GVariant *uris = NULL;
    GVariantIter iter;
    const gchar *uri = NULL;

    (void)connection;
    (void)sender_name;
    (void)object_path;
    (void)interface_name;
    (void)signal_name;

    g_variant_get(parameters, "(u@a{sv})", &call->response_code, &results);
    if (call->response_code == 0) {
        uris = g_variant_lookup_value(results, "uris",
                                      G_VARIANT_TYPE_STRING_ARRAY);
        if (uris) {
            g_variant_iter_init(&iter, uris);
            while (g_variant_iter_next(&iter, "&s", &uri)) {
                GError *uri_error = NULL;
                gchar *filename = g_filename_from_uri(uri, NULL, &uri_error);
                if (filename)
                    g_ptr_array_add(call->paths, filename);
                else
                    g_clear_error(&uri_error);
            }
            g_variant_unref(uris);
        }
        if (call->paths->len == 0)
            call->response_code = 2;
    }

    call->response_done = TRUE;
    if (call->method_done && call->loop)
        g_main_loop_quit(call->loop);

    g_variant_unref(results);
}

static void xlight_method_reply(GObject *source_object,
                                GAsyncResult *result,
                                gpointer user_data)
{
    XlightPortalCall *call = (XlightPortalCall *)user_data;
    GVariant *reply;
    const gchar *returned_path = NULL;

    reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source_object),
                                          result, &call->error);
    call->method_done = TRUE;
    if (!reply) {
        call->method_failed = TRUE;
        if (call->loop)
            g_main_loop_quit(call->loop);
        return;
    }

    g_variant_get(reply, "(&o)", &returned_path);
    if (returned_path && g_strcmp0(returned_path, call->request_path) != 0) {
        /* Older portal frontends may return a generated path even when a
         * handle_token was supplied. Rebind to the path actually returned. */
        if (call->subscription_id)
            g_dbus_connection_signal_unsubscribe(call->bus,
                                                 call->subscription_id);
        g_free(call->request_path);
        call->request_path = g_strdup(returned_path);
        call->subscription_id = g_dbus_connection_signal_subscribe(
            call->bus, XLIGHT_PORTAL_NAME, XLIGHT_REQUEST_IFACE, "Response",
            call->request_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
            xlight_response_signal, call, NULL);
        if (!call->subscription_id) {
            call->method_failed = TRUE;
            if (call->loop)
                g_main_loop_quit(call->loop);
        }
    }

    g_variant_unref(reply);
    if (call->response_done && call->loop)
        g_main_loop_quit(call->loop);
}

static XlightPickerOutcome xlight_call_portal(GtkWidget *dialog,
                                              GPtrArray **out_paths)
{
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
    GtkFileChooserAction action = gtk_file_chooser_get_action(chooser);
    XlightPortalCall call = {0};
    GVariantBuilder options;
    GVariant *parameters;
    gchar *parent_id = NULL;
    gchar *title = NULL;
    gchar *token = NULL;
    gchar *folder = NULL;
    gchar *current_name = NULL;
    gchar *current_file = NULL;
    gchar *accept_label = NULL;
    const gchar *method_name = NULL;
    gint serial;
    XlightPickerOutcome outcome = XLIGHT_PICKER_FAILED;

    if (action == GTK_FILE_CHOOSER_ACTION_CREATE_FOLDER)
        return XLIGHT_PICKER_FAILED;
    if (action != GTK_FILE_CHOOSER_ACTION_OPEN &&
        action != GTK_FILE_CHOOSER_ACTION_SAVE &&
        action != GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER)
        return XLIGHT_PICKER_FAILED;

    call.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &call.error);
    if (!call.bus) {
        g_clear_error(&call.error);
        return XLIGHT_PICKER_FAILED;
    }

    call.paths = g_ptr_array_new_with_free_func(g_free);
    call.loop = g_main_loop_new(NULL, FALSE);

    serial = g_atomic_int_add(&token_counter, 1);
    token = g_strdup_printf("xlightgtk_%ld_%d", (long)getpid(), serial);
    call.request_path = xlight_request_path(call.bus, token);
    if (!call.request_path)
        goto cleanup;

    call.subscription_id = g_dbus_connection_signal_subscribe(
        call.bus, XLIGHT_PORTAL_NAME, XLIGHT_REQUEST_IFACE, "Response",
        call.request_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        xlight_response_signal, &call, NULL);
    if (!call.subscription_id)
        goto cleanup;

    parent_id = xlight_parent_identifier(dialog);
    title = g_strdup(gtk_window_get_title(GTK_WINDOW(dialog)));
    if (!title || !*title) {
        g_free(title);
        title = g_strdup("Select a file");
    }

    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token",
                          g_variant_new_string(token));
    g_variant_builder_add(&options, "{sv}", "modal",
                          g_variant_new_boolean(
                              GTK_IS_WINDOW(dialog) &&
                              gtk_window_get_modal(GTK_WINDOW(dialog))));

    if (action == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER) {
        g_variant_builder_add(&options, "{sv}", "directory",
                              g_variant_new_boolean(TRUE));
        g_variant_builder_add(&options, "{sv}", "multiple",
                              g_variant_new_boolean(
                                  gtk_file_chooser_get_select_multiple(chooser)));
    } else if (action == GTK_FILE_CHOOSER_ACTION_OPEN) {
        g_variant_builder_add(&options, "{sv}", "multiple",
                              g_variant_new_boolean(
                                  gtk_file_chooser_get_select_multiple(chooser)));
    }

    folder = gtk_file_chooser_get_current_folder(chooser);
    if (folder && *folder)
        g_variant_builder_add(&options, "{sv}", "current_folder",
                              g_variant_new_bytestring(folder));

    if (action == GTK_FILE_CHOOSER_ACTION_SAVE) {
        current_name = gtk_file_chooser_get_current_name(chooser);
        if (current_name && *current_name)
            g_variant_builder_add(&options, "{sv}", "current_name",
                                  g_variant_new_string(current_name));

        current_file = gtk_file_chooser_get_filename(chooser);
        if (current_file && *current_file && g_file_test(current_file, G_FILE_TEST_EXISTS))
            g_variant_builder_add(&options, "{sv}", "current_file",
                                  g_variant_new_bytestring(current_file));

        accept_label = xlight_accept_label(dialog);
        if (accept_label && *accept_label)
            g_variant_builder_add(&options, "{sv}", "accept_label",
                                  g_variant_new_string(accept_label));
        method_name = "SaveFile";
    } else {
        accept_label = xlight_accept_label(dialog);
        if (accept_label && *accept_label)
            g_variant_builder_add(&options, "{sv}", "accept_label",
                                  g_variant_new_string(accept_label));
        method_name = "OpenFile";
    }

    parameters = g_variant_new("(ss@a{sv})", parent_id, title,
                               g_variant_builder_end(&options));
    g_dbus_connection_call(call.bus, XLIGHT_PORTAL_NAME, XLIGHT_PORTAL_PATH,
                           XLIGHT_PORTAL_IFACE, method_name, parameters,
                           G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 60000,
                           NULL, xlight_method_reply, &call);

    /* The method returns a Request object promptly; the separate Response
     * signal may arrive much later after the user finishes interacting. */
    g_main_loop_run(call.loop);

    if (!call.method_failed && call.method_done && call.response_done) {
        if (call.response_code == 0) {
            outcome = XLIGHT_PICKER_ACCEPTED;
            *out_paths = call.paths;
            call.paths = NULL;
        } else if (call.response_code == 1) {
            outcome = XLIGHT_PICKER_CANCELLED;
        }
    }

cleanup:
    if (call.subscription_id && call.bus)
        g_dbus_connection_signal_unsubscribe(call.bus, call.subscription_id);
    if (call.loop)
        g_main_loop_unref(call.loop);
    if (call.bus)
        g_object_unref(call.bus);
    if (call.paths)
        g_ptr_array_unref(call.paths);
    g_clear_error(&call.error);
    g_free(call.request_path);
    g_free(parent_id);
    g_free(title);
    g_free(token);
    g_free(folder);
    g_free(current_name);
    g_free(current_file);
    g_free(accept_label);
    return outcome;
}

static gboolean xlight_redirect_idle(gpointer user_data)
{
    GtkWidget *dialog = GTK_WIDGET(user_data);
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(dialog);
    GtkFileChooserAction action = gtk_file_chooser_get_action(chooser);
    GPtrArray *paths = NULL;
    XlightPickerOutcome outcome;
    gboolean applied = TRUE;
    guint i;

    /* Let the application's normal GtkWidget::show handlers run first. The
     * show hook schedules this idle callback but does not stop the original
     * emission, so app code that configures the chooser from a show handler
     * still gets a chance to run. Hide it here before opening the portal. */
    gtk_widget_hide(dialog);
    outcome = xlight_call_portal(dialog, &paths);
    g_object_set_qdata(G_OBJECT(dialog), busy_quark, NULL);

    if (outcome == XLIGHT_PICKER_ACCEPTED && paths && paths->len > 0) {
        gtk_file_chooser_unselect_all(chooser);
        if (action == GTK_FILE_CHOOSER_ACTION_OPEN &&
            gtk_file_chooser_get_select_multiple(chooser)) {
            for (i = 0; i < paths->len; ++i) {
                if (!gtk_file_chooser_select_filename(chooser,
                        (const gchar *)g_ptr_array_index(paths, i))) {
                    applied = FALSE;
                    break;
                }
            }
        } else if (action == GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER) {
            applied = gtk_file_chooser_select_filename(chooser,
                (const gchar *)g_ptr_array_index(paths, 0));
        } else {
            applied = gtk_file_chooser_set_filename(chooser,
                (const gchar *)g_ptr_array_index(paths, 0));
        }

        if (applied) {
            gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
        } else {
            g_debug("Xlight GTK picker: could not apply returned path; showing GTK fallback");
            g_object_set_qdata(G_OBJECT(dialog), skip_quark, GINT_TO_POINTER(1));
            gtk_widget_show(dialog);
        }
    } else if (outcome == XLIGHT_PICKER_CANCELLED) {
        gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    } else {
        g_debug("Xlight GTK picker: portal unavailable or request failed; showing GTK fallback");
        g_object_set_qdata(G_OBJECT(dialog), skip_quark, GINT_TO_POINTER(1));
        gtk_widget_show(dialog);
    }

    if (paths)
        g_ptr_array_unref(paths);
    g_object_unref(dialog);
    return G_SOURCE_REMOVE;
}

static gboolean xlight_widget_show_hook(GSignalInvocationHint *hint,
                                        guint n_param_values,
                                        const GValue *param_values,
                                        gpointer user_data)
{
    GObject *object;
    GtkWidget *widget;
    GtkFileChooserAction action;

    (void)hint;
    (void)user_data;

    if (n_param_values < 1)
        return TRUE;

    object = g_value_get_object(&param_values[0]);
    if (!object || !GTK_IS_FILE_CHOOSER_DIALOG(object))
        return TRUE;

    widget = GTK_WIDGET(object);

    if (g_object_get_qdata(object, skip_quark)) {
        g_object_set_qdata(object, skip_quark, NULL);
        return TRUE;
    }

    /* A dialog may be shown more than once (gtk_dialog_run can show a dialog
     * after the application has already called gtk_widget_show). Suppress
     * these subsequent emissions while the portal request is pending. */
    if (g_object_get_qdata(object, busy_quark)) {
        g_signal_stop_emission_by_name(object, "show");
        gtk_widget_hide(widget);
        return TRUE;
    }

    action = gtk_file_chooser_get_action(GTK_FILE_CHOOSER(widget));
    if (action == GTK_FILE_CHOOSER_ACTION_CREATE_FOLDER)
        return TRUE;
    if (action != GTK_FILE_CHOOSER_ACTION_OPEN &&
        action != GTK_FILE_CHOOSER_ACTION_SAVE &&
        action != GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER)
        return TRUE;

    g_object_set_qdata(object, busy_quark, GINT_TO_POINTER(1));

    /* Do not stop this first show emission: applications sometimes finish
     * configuring their chooser from a ::show handler. The high-priority idle
     * callback hides the original dialog immediately after that emission. */
    g_idle_add_full(G_PRIORITY_HIGH_IDLE, xlight_redirect_idle,
                    g_object_ref(widget), NULL);
    return TRUE;
}

G_MODULE_EXPORT void gtk_module_init(gint *argc, gchar ***argv)
{
    guint show_signal;
    const gchar *disabled = g_getenv("XLIGHT_GTK3_PICKER_REDIRECT");

    (void)argc;
    (void)argv;

    if (disabled && g_strcmp0(disabled, "0") == 0)
        return;
    if (process_is_portal_backend())
        return;
    if (g_strcmp0(g_getenv("XLIGHT_GTK3_PICKER_BYPASS"), "1") == 0)
        return;

    busy_quark = g_quark_from_static_string(XLIGHT_BUSY_KEY);
    skip_quark = g_quark_from_static_string(XLIGHT_SKIP_KEY);

    /* Ensure the GtkWidget class is initialized so its "show" signal is
     * registered before attaching the instance-independent show hook. */
    gpointer widget_class = g_type_class_ref(GTK_TYPE_WIDGET);
    (void)gtk_file_chooser_dialog_get_type();
    show_signal = g_signal_lookup("show", GTK_TYPE_WIDGET);
    if (widget_class)
        g_type_class_unref(widget_class);
    if (show_signal != 0) {
        show_hook_id = g_signal_add_emission_hook(
            show_signal, 0, xlight_widget_show_hook, NULL, NULL);
        if (show_hook_id != 0)
            g_debug("Xlight GTK picker module loaded");
        else
            g_warning("Xlight GTK picker: could not install GtkWidget::show hook");
    } else {
        g_warning("Xlight GTK picker: GtkWidget::show signal was not found");
    }
}
