#!/bin/sh
# Detect and provision a user-session audio stack for Xlight.
# Active PipeWire, PulseAudio and JACK servers are preserved.
set -u
log() { printf 'xlight-audio: %s\n' "$*"; }
if [ "${XLIVE_SKIP_AUDIO_BOOTSTRAP:-0}" = "1" ]; then
    log "host audio bootstrap skipped by XLIVE_SKIP_AUDIO_BOOTSTRAP=1."
    exit 0
fi

target_user=${XLIVE_TARGET_USER:-${SUDO_USER:-$(id -un 2>/dev/null || printf root)}}
target_uid=$(id -u "$target_user" 2>/dev/null || id -u)
target_home=$(getent passwd "$target_user" 2>/dev/null | cut -d: -f6)
[ -n "$target_home" ] || target_home=${HOME:-/root}
target_runtime=${XDG_RUNTIME_DIR:-/run/user/$target_uid}

run_root() {
    if [ "$(id -u)" -eq 0 ]; then "$@"
    elif command -v sudo >/dev/null 2>&1; then sudo "$@"
    else log "ERROR: root privileges are required to install audio packages."; return 127
    fi
}
run_as_target() {
    current_uid=$(id -u)
    if [ "$current_uid" = "$target_uid" ]; then "$@"
    elif [ "$current_uid" -eq 0 ] && [ -S "$target_runtime/bus" ] && command -v runuser >/dev/null 2>&1; then
        runuser -u "$target_user" -- env HOME="$target_home" XDG_RUNTIME_DIR="$target_runtime" \
            DBUS_SESSION_BUS_ADDRESS="unix:path=$target_runtime/bus" "$@"
    else return 127
    fi
}
package_installed() {
    package=$1
    if command -v dpkg-query >/dev/null 2>&1; then
        dpkg-query -W -f='${db:Status-Status}' "$package" 2>/dev/null | grep -qx installed
    elif command -v pacman >/dev/null 2>&1; then pacman -Q "$package" >/dev/null 2>&1
    elif command -v rpm >/dev/null 2>&1; then rpm -q "$package" >/dev/null 2>&1
    elif command -v apk >/dev/null 2>&1; then apk info -e "$package" >/dev/null 2>&1
    else return 1
    fi
}
package_installed_any() {
    for package in "$@"; do package_installed "$package" && return 0; done
    return 1
}
active_audio_stack() {
    if command -v wpctl >/dev/null 2>&1 && run_as_target wpctl status >/dev/null 2>&1; then
        printf '%s\n' "PipeWire"; return 0
    fi
    if command -v pactl >/dev/null 2>&1; then
        pulse_info=$(run_as_target pactl info 2>/dev/null || true)
        if [ -n "$pulse_info" ]; then
            if printf '%s\n' "$pulse_info" | grep -qi 'server name:.*pipewire'; then
                printf '%s\n' "PipeWire (PulseAudio compatibility)"
            else printf '%s\n' "PulseAudio"; fi
            return 0
        fi
    fi
    if command -v pulseaudio >/dev/null 2>&1 && run_as_target pulseaudio --check >/dev/null 2>&1; then
        printf '%s\n' "PulseAudio"; return 0
    fi
    if command -v jack_lsp >/dev/null 2>&1 && run_as_target jack_lsp >/dev/null 2>&1; then
        printf '%s\n' "JACK"; return 0
    fi
    return 1
}
enable_pipewire_user_units() {
    command -v systemctl >/dev/null 2>&1 || return 0
    [ -d /run/systemd/system ] || return 0
    run_root systemctl --global enable pipewire.socket pipewire-pulse.socket >/dev/null 2>&1 || \
        log "WARNING: could not globally enable PipeWire user sockets; session fallback remains available."
    run_root systemctl --global enable wireplumber.service >/dev/null 2>&1 || true
    if [ "$(id -u)" -eq "$target_uid" ]; then
        systemctl --user enable --now pipewire.socket pipewire-pulse.socket wireplumber.service >/dev/null 2>&1 || \
            log "NOTE: PipeWire user units will start at next login if no user manager is active."
    elif [ -S "$target_runtime/bus" ] && command -v runuser >/dev/null 2>&1; then
        run_as_target systemctl --user enable --now pipewire.socket pipewire-pulse.socket wireplumber.service >/dev/null 2>&1 || \
            log "NOTE: PipeWire user units will start at next login."
    fi
}
install_pipewire_stack() {
    if command -v apt-get >/dev/null 2>&1; then
        run_root apt-get update || return 1
        if command -v apt-cache >/dev/null 2>&1 && apt-cache show pipewire-audio >/dev/null 2>&1; then
            run_root apt-get install -y pipewire-audio || return 1
        else
            run_root apt-get install -y pipewire pipewire-pulse wireplumber pipewire-alsa || return 1
        fi
    elif command -v pacman >/dev/null 2>&1; then
        run_root pacman -S --needed --noconfirm pipewire pipewire-pulse wireplumber pipewire-alsa || return 1
    elif command -v dnf >/dev/null 2>&1; then
        run_root dnf install -y pipewire pipewire-pulseaudio wireplumber pipewire-alsa || return 1
    elif command -v zypper >/dev/null 2>&1; then
        run_root zypper install -y pipewire pipewire-pulseaudio wireplumber pipewire-alsa || return 1
    elif command -v apk >/dev/null 2>&1; then
        run_root apk add pipewire pipewire-pulse wireplumber pipewire-alsa || return 1
    else
        log "ERROR: no supported package manager found; install PipeWire, WirePlumber and PulseAudio compatibility manually."
        return 1
    fi
    command -v pipewire >/dev/null 2>&1 && \
        { command -v wpctl >/dev/null 2>&1 || command -v pactl >/dev/null 2>&1; }
}
install_pulseaudio_fallback() {
    log "PipeWire could not be installed; attempting PulseAudio fallback."
    if command -v apt-get >/dev/null 2>&1; then run_root apt-get install -y pulseaudio pulseaudio-utils
    elif command -v pacman >/dev/null 2>&1; then run_root pacman -S --needed --noconfirm pulseaudio
    elif command -v dnf >/dev/null 2>&1; then run_root dnf install -y pulseaudio pulseaudio-utils
    elif command -v zypper >/dev/null 2>&1; then run_root zypper install -y pulseaudio pulseaudio-utils
    elif command -v apk >/dev/null 2>&1; then run_root apk add pulseaudio pulseaudio-utils
    else return 1
    fi
}

# PipeWire's native profile enumeration uses pw-cli. On minimal installs
# the server and wpctl can be present while the PipeWire command-line tools
# are not, so provision the correct tools package before using the pactl fallback.
ensure_pipewire_tools() {
    [ "${XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS:-0}" = "1" ] && return 0
    command -v wpctl >/dev/null 2>&1 || return 0
    run_as_target wpctl status >/dev/null 2>&1 || return 0
    command -v pw-cli >/dev/null 2>&1 && return 0
    log "pw-cli is missing; installing native PipeWire profile tools."
    if command -v apt-get >/dev/null 2>&1; then
        run_root apt-get update || return 1
        run_root apt-get install -y pipewire-bin || return 1
    elif command -v pacman >/dev/null 2>&1; then run_root pacman -S --needed --noconfirm pipewire
    elif command -v dnf >/dev/null 2>&1; then run_root dnf install -y pipewire-utils
    elif command -v zypper >/dev/null 2>&1; then run_root zypper install -y pipewire-tools
    elif command -v apk >/dev/null 2>&1; then run_root apk add pipewire-tools
    else log "WARNING: install the PipeWire tools package manually to enable native profile selection."; return 0
    fi
    command -v pw-cli >/dev/null 2>&1
}
ensure_pipewire_tools || log "WARNING: native PipeWire profile tools could not be installed."

# Keep pactl as a compatibility path for native PulseAudio and PipeWire
# sessions where native wpctl + pw-cli controls are unavailable. Install only
# client utilities; never replace or enable a PulseAudio server on PipeWire hosts.
ensure_pactl_client() {
    [ "${XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS:-0}" = "1" ] && return 0
    # Native PipeWire profile and sink control uses wpctl + pw-cli. Do not
    # install a PulseAudio client merely to duplicate those capabilities.
    if command -v wpctl >/dev/null 2>&1 && command -v pw-cli >/dev/null 2>&1 &&
       run_as_target wpctl status >/dev/null 2>&1; then
        log "native PipeWire controls are available; pactl is not required."
        return 0
    fi
    command -v pactl >/dev/null 2>&1 && return 0
    log "pactl client is missing; installing audio output selection utilities."
    if command -v apt-get >/dev/null 2>&1; then run_root apt-get update && run_root apt-get install -y pulseaudio-utils
    elif command -v pacman >/dev/null 2>&1; then run_root pacman -S --needed --noconfirm libpulse
    elif command -v dnf >/dev/null 2>&1; then run_root dnf install -y pulseaudio-utils
    elif command -v zypper >/dev/null 2>&1; then run_root zypper install -y pulseaudio-utils
    elif command -v apk >/dev/null 2>&1; then run_root apk add pulseaudio-utils
    else log "WARNING: install pactl client utilities manually to enable output selection."; return 0
    fi
}
ensure_pactl_client || log "WARNING: pactl client installation failed; output selection may be unavailable."

# aplay is useful for diagnosing hardware/HDMI endpoints beneath PipeWire and
# PulseAudio. It is not used for desktop routing, so keep it as a runtime tool.
ensure_alsa_utils() {
    [ "${XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS:-0}" = "1" ] && return 0
    command -v aplay >/dev/null 2>&1 && return 0
    log "ALSA diagnostic utilities are missing; installing alsa-utils."
    if command -v apt-get >/dev/null 2>&1; then run_root apt-get install -y alsa-utils
    elif command -v pacman >/dev/null 2>&1; then run_root pacman -S --needed --noconfirm alsa-utils
    elif command -v dnf >/dev/null 2>&1; then run_root dnf install -y alsa-utils
    elif command -v zypper >/dev/null 2>&1; then run_root zypper install -y alsa-utils
    elif command -v apk >/dev/null 2>&1; then run_root apk add alsa-utils
    else log "WARNING: install alsa-utils manually to use aplay for hardware diagnostics."; return 0
    fi
}
ensure_alsa_utils || log "WARNING: alsa-utils installation failed."

ensure_pipewire_pulse_bridge() {
    [ "${XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS:-0}" = "1" ] && return 0
    if command -v wpctl >/dev/null 2>&1 && command -v pw-cli >/dev/null 2>&1 &&
       run_as_target wpctl status >/dev/null 2>&1; then
        log "native PipeWire controls are available; PulseAudio compatibility bridge is optional."
        return 0
    fi
    command -v pactl >/dev/null 2>&1 && run_as_target pactl info >/dev/null 2>&1 && return 0
    log "PipeWire is active but its PulseAudio-compatible control bridge is unavailable; installing it."
    if command -v apt-get >/dev/null 2>&1; then run_root apt-get install -y pipewire-pulse || return 1
    elif command -v pacman >/dev/null 2>&1; then run_root pacman -S --needed --noconfirm pipewire-pulse || return 1
    elif command -v dnf >/dev/null 2>&1; then run_root dnf install -y pipewire-pulseaudio || return 1
    elif command -v zypper >/dev/null 2>&1; then run_root zypper install -y pipewire-pulseaudio || return 1
    elif command -v apk >/dev/null 2>&1; then run_root apk add pipewire-pulse || return 1
    else log "WARNING: install the PipeWire PulseAudio compatibility service manually."; return 0
    fi
    enable_pipewire_user_units
}

pipewire_bluetooth_plugin_present() {
    for plugin in \
        /usr/lib/spa-0.2/bluez5/libspa-bluez5.so \
        /usr/lib64/spa-0.2/bluez5/libspa-bluez5.so \
        /usr/lib/*-linux-gnu/spa-0.2/bluez5/libspa-bluez5.so; do
        [ -r "$plugin" ] && return 0
    done
    return 1
}

ensure_pipewire_bluetooth_plugin() {
    [ "${XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS:-0}" = "1" ] && return 0
    pipewire_bluetooth_plugin_present && return 0
    log "PipeWire Bluetooth audio plugin is missing; installing it."
    if command -v apt-get >/dev/null 2>&1; then
        run_root apt-get update && run_root apt-get install -y libspa-0.2-bluetooth
    elif command -v pacman >/dev/null 2>&1; then
        run_root pacman -S --needed --noconfirm pipewire-audio
    elif command -v dnf >/dev/null 2>&1; then
        run_root dnf install -y pipewire-libs
    elif command -v zypper >/dev/null 2>&1; then
        run_root zypper install -y pipewire-spa-plugins-0_2
    elif command -v apk >/dev/null 2>&1; then
        run_root apk add pipewire-spa-bluez
    else
        log "WARNING: install the PipeWire BlueZ SPA plugin manually."
        return 0
    fi
    if pipewire_bluetooth_plugin_present; then
        log "PipeWire Bluetooth audio plugin installed; restart WirePlumber or log out and back in to load it."
    else
        log "WARNING: PipeWire Bluetooth audio plugin is still unavailable."
    fi
}

ensure_pulseaudio_bluetooth_plugin() {
    [ "${XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS:-0}" = "1" ] && return 0
    if command -v apt-get >/dev/null 2>&1; then
        package_installed pulseaudio-module-bluetooth && return 0
        run_root apt-get install -y pulseaudio-module-bluetooth
    elif command -v pacman >/dev/null 2>&1; then
        package_installed pulseaudio-bluetooth && return 0
        run_root pacman -S --needed --noconfirm pulseaudio-bluetooth
    elif command -v dnf >/dev/null 2>&1; then
        package_installed pulseaudio-module-bluetooth && return 0
        run_root dnf install -y pulseaudio-module-bluetooth
    elif command -v zypper >/dev/null 2>&1; then
        package_installed pulseaudio-module-bluetooth && return 0
        run_root zypper install -y pulseaudio-module-bluetooth
    elif command -v apk >/dev/null 2>&1; then
        package_installed pulseaudio-bluez && return 0
        run_root apk add pulseaudio-bluez
    fi
}

# Preserve a server that actually answers in the target user's session.
if detected=$(active_audio_stack); then
    case "$detected" in
        *PipeWire*)
            ensure_pipewire_pulse_bridge || log "WARNING: PipeWire PulseAudio compatibility setup failed."
            ensure_pipewire_bluetooth_plugin || log "WARNING: PipeWire Bluetooth support setup failed."
            ;;
        *PulseAudio*) ensure_pulseaudio_bluetooth_plugin || log "WARNING: PulseAudio Bluetooth support setup failed." ;;
    esac
    log "detected active $detected audio stack; leaving host configuration unchanged."
    exit 0
fi
# A PipeWire Pulse bridge, or PipeWire plus WirePlumber, means PipeWire is
# intentionally configured. ALSA alone is a device layer, not a sound server.
if package_installed_any pipewire-pulse pipewire-pulseaudio || \
   { package_installed pipewire && package_installed wireplumber; }; then
    ensure_pipewire_pulse_bridge || log "WARNING: PipeWire PulseAudio compatibility setup failed."
    ensure_pipewire_bluetooth_plugin || log "WARNING: PipeWire Bluetooth support setup failed."
    log "PipeWire audio packages are already installed; configuring user-session startup."
    enable_pipewire_user_units
    exit 0
fi
if package_installed pulseaudio; then
    ensure_pulseaudio_bluetooth_plugin || log "WARNING: PulseAudio Bluetooth support setup failed."
    log "PulseAudio is already installed; preserving the existing audio stack."
    exit 0
fi

log "no active or configured desktop audio server found; installing PipeWire (preferred)."
if install_pipewire_stack; then
    log "PipeWire, WirePlumber and ALSA/PulseAudio compatibility are installed."
    enable_pipewire_user_units
    exit 0
fi
if install_pulseaudio_fallback && command -v pulseaudio >/dev/null 2>&1; then
    log "PulseAudio fallback installed; the Xlight session launcher will start it."
    exit 0
fi
log "ERROR: no working audio stack could be installed. Check repositories and install PipeWire or PulseAudio manually."
exit 1
