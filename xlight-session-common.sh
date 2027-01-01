#!/bin/sh
# Shared session setup for the installed and source-tree Xlight launchers.
# This file is sourced by xlight-session and xlight-session-dev.

# Start Picom before the window manager. Picom's --daemon option returns only
# after compositor initialization, so Xlight's first frame is composited.
_xlight_start_picom() {
    [ "${XLIGHT_PICOM_AUTOSTART:-1}" = "0" ] && return 0
    if ! command -v picom >/dev/null 2>&1; then
        printf '%s\n' "Picom is not installed; continuing without a compositor." >&2
        return 0
    fi

    _xlight_picom_uid=$(id -u 2>/dev/null || printf 0)
    _xlight_picom_state_home=${XDG_STATE_HOME:-"${HOME:-/tmp}/.local/state"}
    _xlight_picom_dir="$_xlight_picom_state_home/xlight"
    if mkdir -p "$_xlight_picom_dir" 2>/dev/null; then
        _xlight_picom_log="$_xlight_picom_dir/picom-startup.log"
    else
        _xlight_picom_log=/dev/null
    fi

    # Reuse a compositor already started by the display manager/session.
    if command -v pgrep >/dev/null 2>&1 &&
       pgrep -u "$_xlight_picom_uid" -x picom >/dev/null 2>&1; then
        printf '%s\n' "Picom is already running; reusing the existing compositor." >> "$_xlight_picom_log" 2>&1
        return 0
    fi

    _xlight_picom_config=""
    for _xlight_candidate in \
        "${XDG_CONFIG_HOME:-${HOME:-/tmp}/.config}/picom/picom.conf" \
        "/etc/xdg/picom.conf" \
        "/usr/local/share/xlight/picom.conf"; do
        if [ -r "$_xlight_candidate" ]; then
            _xlight_picom_config=$_xlight_candidate
            break
        fi
    done

    printf '%s\n' "Starting Picom before Xlight." >> "$_xlight_picom_log" 2>&1
    if [ -n "$_xlight_picom_config" ]; then
        if picom --config "$_xlight_picom_config" --daemon >> "$_xlight_picom_log" 2>&1; then
            printf 'Picom initialized with config: %s\n' "$_xlight_picom_config" >> "$_xlight_picom_log" 2>&1
        else
            _xlight_picom_status=$?
            printf 'WARNING: Picom failed to initialize (status %s); continuing with Xlight.\n' \
                "$_xlight_picom_status" >> "$_xlight_picom_log" 2>&1
            printf 'xlight-session: Picom failed to initialize (status %s); see %s\n' \
                "$_xlight_picom_status" "$_xlight_picom_log" >&2
        fi
    else
        if picom --daemon >> "$_xlight_picom_log" 2>&1; then
            printf '%s\n' "Picom initialized with its default configuration." >> "$_xlight_picom_log" 2>&1
        else
            _xlight_picom_status=$?
            printf 'WARNING: Picom failed to initialize (status %s); continuing with Xlight.\n' \
                "$_xlight_picom_status" >> "$_xlight_picom_log" 2>&1
            printf 'xlight-session: Picom failed to initialize (status %s); see %s\n' \
                "$_xlight_picom_status" "$_xlight_picom_log" >&2
        fi
    fi
    return 0
}

_xlight_start_polkit_agent() {
    [ "${XLIGHT_POLKIT_AGENT_AUTOSTART:-1}" = "0" ] && return 0
    [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ] || return 0
    command -v pgrep >/dev/null 2>&1 || return 0

    _xlight_polkit_uid=$(id -u 2>/dev/null || printf 0)
    for _xlight_agent_name in polkit-gnome-authentication-agent-1 lxqt-policykit-agent xfce-polkit polkit-kde-authentication-agent-1; do
        if pgrep -u "$_xlight_polkit_uid" -x "$_xlight_agent_name" >/dev/null 2>&1; then
            return 0
        fi
    done

    for _xlight_agent in \
        /usr/bin/lxqt-policykit-agent \
        /usr/libexec/lxqt-policykit-agent \
        /usr/bin/polkit-gnome-authentication-agent-1 \
        /usr/libexec/polkit-gnome-authentication-agent-1 \
        /usr/bin/xfce-polkit \
        /usr/libexec/xfce-polkit \
        /usr/libexec/polkit-kde-authentication-agent-1; do
        if [ -x "$_xlight_agent" ]; then
            nohup "$_xlight_agent" >/dev/null 2>&1 </dev/null &
            return 0
        fi
    done
    printf '%s\n' "No supported PolicyKit session agent is installed; privileged desktop actions may not show an authentication dialog." >&2
    return 0
}

_xlight_run_private_session() {
    dbus-run-session -- sh -c '
        _xlight_binary=$1
        shift
        if [ "${XLIGHT_POLKIT_AGENT_AUTOSTART:-1}" != "0" ] && [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
            for _xlight_agent in \
                /usr/bin/lxqt-policykit-agent \
                /usr/libexec/lxqt-policykit-agent \
                /usr/bin/polkit-gnome-authentication-agent-1 \
                /usr/libexec/polkit-gnome-authentication-agent-1 \
                /usr/bin/xfce-polkit \
                /usr/libexec/xfce-polkit \
                /usr/libexec/polkit-kde-authentication-agent-1; do
                if [ -x "$_xlight_agent" ]; then
                    "$_xlight_agent" >/dev/null 2>&1 </dev/null &
                    break
                fi
            done
        fi
        exec "$_xlight_binary" "$@"
    ' xlight-private-session "$_xlight_binary" "$@"
}

_xlight_start_audio_session() {
    [ "${XLIGHT_DISABLE_AUDIO_AUTOSTART:-0}" = "1" ] && return 0
    _xlight_audio_uid=$(id -u 2>/dev/null || printf 0)
    _xlight_audio_state_home=${XDG_STATE_HOME:-"${HOME:-/tmp}/.local/state"}
    _xlight_audio_dir="$_xlight_audio_state_home/xlight"
    if mkdir -p "$_xlight_audio_dir" 2>/dev/null; then
        _xlight_audio_log="$_xlight_audio_dir/audio-startup.log"
    else _xlight_audio_log=/dev/null; fi

    # Do not start a competing server when the user's current session works.
    if command -v wpctl >/dev/null 2>&1 && wpctl status >/dev/null 2>&1; then
        printf '%s\n' "Existing PipeWire session detected." >> "$_xlight_audio_log" 2>&1; return 0
    fi
    if command -v pactl >/dev/null 2>&1 && pactl info >/dev/null 2>&1; then
        printf '%s\n' "Existing PulseAudio-compatible session detected." >> "$_xlight_audio_log" 2>&1; return 0
    fi
    if command -v pulseaudio >/dev/null 2>&1 && pulseaudio --check >/dev/null 2>&1; then
        printf '%s\n' "Existing PulseAudio daemon detected." >> "$_xlight_audio_log" 2>&1; return 0
    fi
    if command -v jack_lsp >/dev/null 2>&1 && jack_lsp >/dev/null 2>&1; then
        printf '%s\n' "Existing JACK session detected." >> "$_xlight_audio_log" 2>&1; return 0
    fi

    # Prefer service/socket activation when a systemd user manager exists.
    if command -v systemctl >/dev/null 2>&1 && \
       systemctl --user start pipewire.socket pipewire-pulse.socket wireplumber.service >/dev/null 2>&1; then
        printf '%s\n' "Started PipeWire through the systemd user manager." >> "$_xlight_audio_log" 2>&1; return 0
    fi
    # Preserve a native PulseAudio install on systems without PipeWire user units.
    if command -v pulseaudio >/dev/null 2>&1 && pulseaudio --start >> "$_xlight_audio_log" 2>&1; then
        printf '%s\n' "Started PulseAudio." >> "$_xlight_audio_log" 2>&1; return 0
    fi

    # startx/lightweight display managers may not provide a user systemd manager.
    if command -v pipewire >/dev/null 2>&1 && command -v wireplumber >/dev/null 2>&1; then
        if [ -z "${XDG_RUNTIME_DIR:-}" ] || [ ! -d "$XDG_RUNTIME_DIR" ]; then
            printf '%s\n' "Cannot start PipeWire: XDG_RUNTIME_DIR is not available." >> "$_xlight_audio_log" 2>&1
            return 0
        fi
        if ! command -v pgrep >/dev/null 2>&1 || ! pgrep -u "$_xlight_audio_uid" -x pipewire >/dev/null 2>&1; then
            nohup pipewire >> "$_xlight_audio_log" 2>&1 </dev/null &
        fi
        sleep 1
        if ! command -v pgrep >/dev/null 2>&1 || ! pgrep -u "$_xlight_audio_uid" -x wireplumber >/dev/null 2>&1; then
            nohup wireplumber >> "$_xlight_audio_log" 2>&1 </dev/null &
        fi
        if command -v pipewire-pulse >/dev/null 2>&1 && \
           { ! command -v pgrep >/dev/null 2>&1 || ! pgrep -u "$_xlight_audio_uid" -x pipewire-pulse >/dev/null 2>&1; }; then
            nohup pipewire-pulse >> "$_xlight_audio_log" 2>&1 </dev/null &
        fi
        printf '%s\n' "Started PipeWire components without a systemd user manager." >> "$_xlight_audio_log" 2>&1
        return 0
    fi
    printf '%s\n' "No usable audio server executable was found; volume controls will report unavailable." >> "$_xlight_audio_log" 2>&1
    return 0
}

# Restore the user's saved sink after the audio server and hardware have appeared.
# A short retry window handles PipeWire/PulseAudio startup races at login.
_xlight_restore_audio_output() {
    [ -r "${XDG_CONFIG_HOME:-${HOME:-/tmp}/.config}/xlight/audio-output" ] || return 0
    _xlight_saved_sink=$(sed -n '1p' "${XDG_CONFIG_HOME:-${HOME:-/tmp}/.config}/xlight/audio-output" 2>/dev/null)
    [ -n "$_xlight_saved_sink" ] || return 0
    (
        _xlight_audio_try=0
        while [ "$_xlight_audio_try" -lt 30 ]; do
            case "$_xlight_saved_sink" in
                pwprofile\|*)
                    _xlight_profile_target=${_xlight_saved_sink#pwprofile|}
                    _xlight_profile_device=${_xlight_profile_target%%|*}
                    _xlight_profile_index=${_xlight_profile_target#*|}
                    case "$_xlight_profile_index" in
                        ""|*[!0-9]*) _xlight_profile_index= ;;
                    esac
                    if [ -n "$_xlight_profile_device" ] && [ -n "$_xlight_profile_index" ] &&
                       command -v wpctl >/dev/null 2>&1 && command -v pw-cli >/dev/null 2>&1; then
                        _xlight_profile_id=$(
                            wpctl status 2>/dev/null |
                            awk '
                                /Devices:/ { in_devices=1; next }
                                /Sinks:/ { in_devices=0 }
                                in_devices {
                                    line=$0
                                    sub(/^[^0-9]*/, "", line)
                                    if (match(line, /^[0-9]+\./))
                                        print substr(line, 1, RLENGTH-1)
                                }' |
                            while IFS= read -r _xlight_candidate_id; do
                                _xlight_candidate_name=$(wpctl inspect "$_xlight_candidate_id" 2>/dev/null |
                                    sed -n 's/^[[:space:]\*]*device.name = "\(.*\)"[[:space:]]*$/\1/p' | sed -n '1p')
                                if [ "$_xlight_candidate_name" = "$_xlight_profile_device" ]; then
                                    printf '%s\n' "$_xlight_candidate_id"
                                    break
                                fi
                            done
                        )
                        if [ -n "$_xlight_profile_id" ] &&
                           pw-cli set-param "$_xlight_profile_id" Profile \
                               "{ index: $_xlight_profile_index, save: true }" >/dev/null 2>&1; then
                            _xlight_sink_try=0
                            while [ "$_xlight_sink_try" -lt 24 ]; do
                                _xlight_sink_found=0
                                for _xlight_sink_id in $(wpctl status 2>/dev/null | awk '
                                    /Sinks:/ { in_sinks=1; next }
                                    /Sink endpoints:/ { in_sinks=0 }
                                    in_sinks {
                                        line=$0
                                        sub(/^[^0-9]*/, "", line)
                                        if (match(line, /^[0-9]+\./))
                                            print substr(line, 1, RLENGTH-1)
                                    }'); do
                                    _xlight_sink_device_id=$(wpctl inspect "$_xlight_sink_id" 2>/dev/null |
                                        sed -n 's/^[[:space:]\*]*device.id = "\(.*\)"[[:space:]]*$/\1/p' | sed -n '1p')
                                    if [ "$_xlight_sink_device_id" = "$_xlight_profile_id" ] &&
                                       wpctl set-default "$_xlight_sink_id" >/dev/null 2>&1; then
                                        _xlight_sink_found=1
                                        break
                                    fi
                                done
                                [ "$_xlight_sink_found" -eq 1 ] && exit 0
                                _xlight_sink_try=$((_xlight_sink_try + 1))
                                sleep 0.25
                            done
                        fi
                    fi
                    ;;
                profile\|*)
                    _xlight_profile_target=${_xlight_saved_sink#profile|}
                    _xlight_profile_card=${_xlight_profile_target%%|*}
                    _xlight_profile_name=${_xlight_profile_target#*|}
                    if [ -n "$_xlight_profile_card" ] &&
                       [ -n "$_xlight_profile_name" ] &&
                       command -v pactl >/dev/null 2>&1 &&
                       pactl info >/dev/null 2>&1 &&
                       pactl set-card-profile "$_xlight_profile_card" "$_xlight_profile_name" >/dev/null 2>&1; then
                        exit 0
                    fi
                    ;;
                wpctl:*)
                    _xlight_saved_name=${_xlight_saved_sink#wpctl:}
                    if command -v wpctl >/dev/null 2>&1; then
                        _xlight_saved_id=$(wpctl status -n 2>/dev/null | awk -v wanted="$_xlight_saved_name" '
                            /Sinks:/ { in_sinks=1; next }
                            in_sinks {
                                line=$0
                                if (match(line, /[0-9]+\./)) {
                                    id=substr(line, RSTART, RLENGTH-1)
                                    name=substr(line, RSTART+RLENGTH)
                                    sub(/^[[:space:]]*/, "", name)
                                    sub(/[[:space:]]+\[vol:.*/, "", name)
                                    sub(/^\*+[[:space:]]*/, "", name)
                                    if (name == wanted) { print id; exit }
                                }
                            }')
                        if [ -n "$_xlight_saved_id" ] &&
                           wpctl set-default "$_xlight_saved_id" >/dev/null 2>&1; then
                            exit 0
                        fi
                    fi
                    ;;
                *)
                    if command -v pactl >/dev/null 2>&1 && pactl info >/dev/null 2>&1; then
                        if pactl list short sinks 2>/dev/null |
                            awk -v wanted="$_xlight_saved_sink" '$2 == wanted { found=1 } END { exit !found }'; then
                            pactl set-default-sink "$_xlight_saved_sink" >/dev/null 2>&1 && exit 0
                        fi
                    fi
                    ;;
            esac
            _xlight_audio_try=$((_xlight_audio_try + 1))
            sleep 0.5
        done
        printf '%s\\n' "Saved audio output is not currently available: $_xlight_saved_sink" >> "${XDG_STATE_HOME:-${HOME:-/tmp}/.local/state}/xlight/audio-startup.log" 2>/dev/null || true
    ) </dev/null >/dev/null 2>&1 &
}

xlight_session_run() {
    _xlight_binary=$1
    shift

    export XDG_CURRENT_DESKTOP=xlight
    export XDG_SESSION_DESKTOP=xlight
    export DESKTOP_SESSION=xlight
    export XDG_SESSION_TYPE=x11

    : "${XDG_CONFIG_HOME:=${HOME:-/tmp}/.config}"
    : "${XDG_DATA_HOME:=${HOME:-/tmp}/.local/share}"
    : "${XDG_CONFIG_DIRS:=/etc/xdg}"
    : "${XDG_DATA_DIRS:=/usr/local/share:/usr/share}"
    export XDG_CONFIG_HOME XDG_DATA_HOME XDG_CONFIG_DIRS XDG_DATA_DIRS

    # GTK 3 GtkFileChooserNative uses the standard XDG FileChooser portal
    # when this opt-in is enabled. GTK 4 has its own portal policy.
    export GTK_USE_PORTAL=1
    unset GIO_USE_PORTALS

    # Preset Qt 5 / Qt 6 to use the XDG Desktop Portal platform theme when the
    # plugin is installed, only when explicitly requested; this optional integration must not affect WM startup.
    if [ "${XLIGHT_QT_PORTAL_THEME:-0}" = "1" ] &&
       [ -z "${QT_QPA_PLATFORMTHEME:-}" ]; then
        for _qt_plugin in \
            /usr/lib/*/qt5/plugins/platformthemes/libqxdgdesktopportal.so \
            /usr/lib/*/qt6/plugins/platformthemes/libqxdgdesktopportal.so \
            /usr/lib/qt/plugins/platformthemes/libqxdgdesktopportal.so \
            /usr/lib/qt6/plugins/platformthemes/libqxdgdesktopportal.so; do
            if [ -r "$_qt_plugin" ]; then
                QT_QPA_PLATFORMTHEME=xdgdesktopportal
                export QT_QPA_PLATFORMTHEME
                break
            fi
        done
    fi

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

    # xinit may be started from a login shell that has a session bus address
    # but no XDG_RUNTIME_DIR. Set the conventional per-user runtime directory
    # whenever it exists; private D-Bus remains an explicit opt-in.
    _xlight_runtime_dir=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
    if [ -d "$_xlight_runtime_dir" ]; then
        XDG_RUNTIME_DIR=$_xlight_runtime_dir
        export XDG_RUNTIME_DIR
    fi

    _xlight_private_bus=0
    if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ] && [ -S "$_xlight_runtime_dir/bus" ]; then
        DBUS_SESSION_BUS_ADDRESS="unix:path=$_xlight_runtime_dir/bus"
        export DBUS_SESSION_BUS_ADDRESS
    fi

    # Xlight itself must remain launchable exactly like the xlight binary.
    # A private bus changes the process environment and is optional for a
    # normal WM session; enable it explicitly only when developing/testing
    # D-Bus-dependent integrations without a display-manager session bus.
    if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]; then
        if [ "${XLIGHT_PRIVATE_DBUS:-0}" = "1" ] &&
           command -v dbus-run-session >/dev/null 2>&1; then
            _xlight_private_bus=1
            printf '%s\n' "xlight-session: explicitly using a private D-Bus session." >&2
        else
            printf '%s\n' "xlight-session: no session bus; starting Xlight directly (D-Bus integrations may be unavailable)." >&2
        fi
    fi

    # Import the desktop environment for D-Bus/systemd-activated applications
    # only when a shared session bus exists. A private dbus-run-session is
    # inherited directly by Xlight and all applications it launches.
    if [ "$_xlight_private_bus" -eq 0 ] &&
       [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ] &&
       command -v dbus-update-activation-environment >/dev/null 2>&1; then
        dbus-update-activation-environment --systemd \
            XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP DESKTOP_SESSION \
            XDG_SESSION_TYPE XDG_CONFIG_HOME XDG_DATA_HOME XDG_CONFIG_DIRS \
            XDG_DATA_DIRS PATH DISPLAY XAUTHORITY XDG_RUNTIME_DIR \
            GTK_USE_PORTAL=1 \
            GTK3_MODULES="${GTK3_MODULES:-}" >/dev/null 2>&1 || true
        if [ -n "${XDG_DESKTOP_PORTAL_DIR:-}" ]; then
            dbus-update-activation-environment --systemd \
                XDG_DESKTOP_PORTAL_DIR="$XDG_DESKTOP_PORTAL_DIR" >/dev/null 2>&1 || true
        fi
        if [ -n "${QT_QPA_PLATFORMTHEME:-}" ]; then
            dbus-update-activation-environment --systemd \
                QT_QPA_PLATFORMTHEME="$QT_QPA_PLATFORMTHEME" >/dev/null 2>&1 || true
        fi
    fi

    if [ "$_xlight_private_bus" -eq 0 ] &&
       [ -n "${DBUS_SESSION_BUS_ADDRESS:-}" ] &&
       command -v systemctl >/dev/null 2>&1; then
        # GIO_USE_PORTALS is a GLib testing/debug override, not a production
        # desktop policy. Remove stale systemd-user overrides and do not set it.
        systemctl --user unset-environment GIO_USE_PORTALS >/dev/null 2>&1 || true
        if [ -z "${XDG_DESKTOP_PORTAL_DIR:-}" ]; then
            systemctl --user unset-environment XDG_DESKTOP_PORTAL_DIR >/dev/null 2>&1 || true
        fi
        # Do not restart the portal daemon on every desktop login. It is
        # D-Bus activated on demand; an unconditional restart can interrupt
        # other applications during session startup.
        if [ "${XLIGHT_RESTART_PORTAL_ON_LOGIN:-0}" = "1" ]; then
            systemctl --user try-restart xdg-desktop-portal.service >/dev/null 2>&1 || true
        fi
    fi

    # Initialize the compositor before Xlight creates its first window.
    _xlight_start_picom

    _xlight_start_audio_session
    _xlight_start_polkit_agent
    _xlight_restore_audio_output

    # Synchronize the user's global session GPU policy into environment.d,
    # D-Bus activation, and systemd --user without altering Xorg/Picom.
    _xlight_gpu_launcher=""
    _xlight_bin_dir=$(dirname -- "$_xlight_binary")
    if [ -x "$_xlight_bin_dir/xlight-gpu-launch" ]; then
        _xlight_gpu_launcher="$_xlight_bin_dir/xlight-gpu-launch"
    elif command -v xlight-gpu-launch >/dev/null 2>&1; then
        _xlight_gpu_launcher=$(command -v xlight-gpu-launch)
    fi
    if [ -n "$_xlight_gpu_launcher" ]; then
        "$_xlight_gpu_launcher" --sync-session >/dev/null 2>&1 || true
    fi

    # Keep a durable log even when the display manager does not preserve stderr.
    # Also report the result to xinit's stderr: otherwise an early WM exit is
    # indistinguishable from xinit silently returning to the console.
    _xlight_state_home=${XDG_STATE_HOME:-"${HOME:-/tmp}/.local/state"}
    _xlight_log_dir="$_xlight_state_home/xlight"
    _xlight_log="$_xlight_log_dir/session.log"
    if mkdir -p "$_xlight_log_dir" 2>/dev/null &&
       ( : >> "$_xlight_log" ) 2>/dev/null; then
        # Logging is diagnostic only. Later permission or disk failures
        # must never prevent the window manager from starting.
        _xlight_session_log() {
            printf '%s\n' "$*" >> "$_xlight_log" 2>/dev/null || true
        }
        _xlight_attempt=0
        printf 'xlight-session: launching %s (DISPLAY=%s, log=%s)\n' \
            "$_xlight_binary" "${DISPLAY:-unset}" "$_xlight_log" >&2

        while :; do
            _xlight_attempt=$((_xlight_attempt + 1))
            _xlight_session_log "[$(date '+%Y-%m-%dT%H:%M:%S%z')] attempt $_xlight_attempt: starting $_xlight_binary (DISPLAY=${DISPLAY:-unset}, private_dbus=$_xlight_private_bus)"

            if [ "$_xlight_private_bus" -eq 1 ]; then
                if _xlight_run_private_session "$@" >> "$_xlight_log" 2>&1; then
                    _xlight_status=0
                else
                    _xlight_status=$?
                fi
            else
                if "$_xlight_binary" "$@" >> "$_xlight_log" 2>&1; then
                    _xlight_status=0
                else
                    _xlight_status=$?
                fi
            fi

            _xlight_session_log "[$(date '+%Y-%m-%dT%H:%M:%S%z')] $_xlight_binary exited with status $_xlight_status"

            # A normal Exit/Quit action returns zero and should end the session.
            if [ "$_xlight_status" -eq 0 ]; then
                printf 'xlight-session: Xlight exited normally; ending the X session. Log: %s\n' \
                    "$_xlight_log" >&2
                return 0
            fi

            if [ "$_xlight_attempt" -ge 3 ]; then
                _xlight_session_log "[$(date '+%Y-%m-%dT%H:%M:%S%z')] restart limit reached; leaving the session stopped"
                printf 'xlight-session: Xlight failed with status %s after %s attempts.\n' \
                    "$_xlight_status" "$_xlight_attempt" >&2
                printf 'xlight-session: last output from %s:\n' "$_xlight_log" >&2
                if command -v tail >/dev/null 2>&1; then
                    tail -n 80 "$_xlight_log" >&2 || true
                else
                    cat "$_xlight_log" >&2 || true
                fi
                return "$_xlight_status"
            fi

            printf 'xlight-session: Xlight exited with status %s; retrying (%s/3). Log: %s\n' \
                "$_xlight_status" "$_xlight_attempt" "$_xlight_log" >&2
            sleep 1
        done
    fi

    # Logging is optional. A missing, root-owned, or unwritable log must
    # never abort the desktop session; start the WM directly instead.
    printf 'xlight-session: session log is not writable under %s; launching without a log.\n' \
        "$_xlight_log_dir" >&2
    if [ "$_xlight_private_bus" -eq 1 ]; then
        _xlight_run_private_session "$@"
        return $?
    fi
    exec "$_xlight_binary" "$@"
}
