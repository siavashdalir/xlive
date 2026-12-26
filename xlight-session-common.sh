#!/bin/sh
# Shared session setup for the installed and source-tree Xlight launchers.
# This file is sourced by xlight-session and xlight-session-dev.

xlight_session_run() {
    _xlight_binary=$1
    shift

    export XDG_CURRENT_DESKTOP=xlight
    export XDG_SESSION_DESKTOP=xlight
    export DESKTOP_SESSION=xlight
    export XDG_SESSION_TYPE=x11

    : "${XDG_CONFIG_HOME:=$HOME/.config}"
    : "${XDG_DATA_HOME:=$HOME/.local/share}"
    : "${XDG_CONFIG_DIRS:=/etc/xdg}"
    : "${XDG_DATA_DIRS:=/usr/local/share:/usr/share}"
    export XDG_CONFIG_HOME XDG_DATA_HOME XDG_CONFIG_DIRS XDG_DATA_DIRS

    # GTK 3 GtkFileChooserNative uses the standard XDG FileChooser portal
    # when this opt-in is enabled. GTK 4 has its own portal policy.
    export GTK_USE_PORTAL=1
    unset GIO_USE_PORTALS

    # The GTK 3 compatibility module is deliberately scoped to GTK 3 only.
    # Do NOT use GTK_MODULES: GTK 2 applications also read that variable.
    # Propagate GTK3_MODULES to D-Bus/systemd activated GTK 3 applications as
    # well. The module checks the process identity and skips portal daemons,
    # preventing recursive interception of the portal's own GTK fallback UI.
    if [ "${XLIGHT_GTK3_PICKER_REDIRECT:-1}" != "0" ]; then
        _xlight_gtk_module=${XLIGHT_GTK3_MODULE:-/usr/local/lib/gtk-3.0/modules/libxlight-gtk-picker.so}
        if [ -r "$_xlight_gtk_module" ]; then
            case ":${GTK3_MODULES:-}:" in
                *":$_xlight_gtk_module:"*) ;;
                *)
                    if [ -n "${GTK3_MODULES:-}" ]; then
                        GTK3_MODULES="$_xlight_gtk_module:$GTK3_MODULES"
                    else
                        GTK3_MODULES=$_xlight_gtk_module
                    fi
                    export GTK3_MODULES
                    ;;
            esac
        fi
    fi

    # Enable the Qt portal platform theme only if one of the packaged plugins
    # is installed. It can be disabled with XLIGHT_QT_PORTAL_THEME=0.
    _xlight_qt_portal_theme=
    if [ "${XLIGHT_QT_PORTAL_THEME:-0}" = "1" ]; then
        if find /usr/lib /usr/local/lib -type f \
             -name 'libqxdgdesktopportal.so' -print -quit 2>/dev/null | grep -q .; then
            _xlight_qt_portal_theme=xdgdesktopportal
            export QT_QPA_PLATFORMTHEME=$_xlight_qt_portal_theme
        else
            echo "xlight-session: Qt XDG portal platform theme was requested but its plugin is not installed" >&2
        fi
    fi

    # xinit launched from a console login may not export the session-bus
    # address even though systemd-logind created the per-user bus socket.
    if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
        _xlight_runtime_dir=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
        if [ -S "$_xlight_runtime_dir/bus" ]; then
            XDG_RUNTIME_DIR=$_xlight_runtime_dir
            DBUS_SESSION_BUS_ADDRESS="unix:path=$_xlight_runtime_dir/bus"
            export XDG_RUNTIME_DIR DBUS_SESSION_BUS_ADDRESS
        elif command -v dbus-run-session >/dev/null 2>&1; then
            # No shared user bus exists (common in minimal startx setups).
            # Re-enter this launcher under a private session bus so portal
            # D-Bus activation is still available for this X session.
            exec dbus-run-session -- "$0" "$@"
        else
            echo "xlight-session: no D-Bus session bus; portal integration may be unavailable" >&2
        fi
    fi

    if command -v dbus-update-activation-environment >/dev/null 2>&1; then
        if [ -n "$_xlight_qt_portal_theme" ]; then
            dbus-update-activation-environment --systemd \
                XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP DESKTOP_SESSION \
                XDG_SESSION_TYPE XDG_CONFIG_HOME XDG_DATA_HOME XDG_CONFIG_DIRS \
                XDG_DATA_DIRS PATH DISPLAY XAUTHORITY XDG_RUNTIME_DIR \
                GTK_USE_PORTAL=1 \
                GTK3_MODULES="${GTK3_MODULES:-}" \
                QT_QPA_PLATFORMTHEME=xdgdesktopportal >/dev/null 2>&1 || true
        else
            dbus-update-activation-environment --systemd \
                XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP DESKTOP_SESSION \
                XDG_SESSION_TYPE XDG_CONFIG_HOME XDG_DATA_HOME XDG_CONFIG_DIRS \
                XDG_DATA_DIRS PATH DISPLAY XAUTHORITY XDG_RUNTIME_DIR \
                GTK_USE_PORTAL=1 \
                GTK3_MODULES="${GTK3_MODULES:-}" >/dev/null 2>&1 || true
        fi
    fi

    if command -v systemctl >/dev/null 2>&1; then
        # GIO_USE_PORTALS is a GLib testing/debug override, not a production
        # desktop policy. Remove stale systemd-user overrides and do not set it.
        systemctl --user unset-environment GIO_USE_PORTALS >/dev/null 2>&1 || true
        # This is harmless if the user manager or the portal unit is absent.
        systemctl --user try-restart xdg-desktop-portal.service >/dev/null 2>&1 || true
    fi

    # Keep a durable log even when the display manager does not preserve stderr.
    # A nonzero WM exit is treated as a crash and restarted up to three times.
    _xlight_state_home=${XDG_STATE_HOME:-"$HOME/.local/state"}
    _xlight_log_dir="$_xlight_state_home/xlight"
    _xlight_log="$_xlight_log_dir/session.log"
    if mkdir -p "$_xlight_log_dir" 2>/dev/null; then
        _xlight_restart_count=0
        while :; do
            printf '\n[%s] starting %s\n' "$(date '+%Y-%m-%dT%H:%M:%S%z')" "$_xlight_binary" >> "$_xlight_log"
            if "$_xlight_binary" "$@" >> "$_xlight_log" 2>&1; then
                _xlight_status=0
            else
                _xlight_status=$?
            fi
            printf '[%s] %s exited with status %s\n' "$(date '+%Y-%m-%dT%H:%M:%S%z')" "$_xlight_binary" "$_xlight_status" >> "$_xlight_log"

            # A normal Exit/Quit action returns zero and should end the session.
            [ "$_xlight_status" -ne 0 ] || return 0

            _xlight_restart_count=$((_xlight_restart_count + 1))
            if [ "$_xlight_restart_count" -ge 3 ]; then
                printf '[%s] restart limit reached; leaving the session stopped\n' "$(date '+%Y-%m-%dT%H:%M:%S%z')" >> "$_xlight_log"
                return "$_xlight_status"
            fi
            sleep 1
        done
    fi

    # Last-resort path if the state directory is not writable.
    exec "$_xlight_binary" "$@"
}
