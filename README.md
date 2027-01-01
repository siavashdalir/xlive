# Xlight (xlive)

Xlight is a lightweight, single-threaded X11 reparenting window manager and desktop environment written in C++17.

The current source snapshot includes the window manager, retained Cairo UI framework, centered taskbar, Alt+Tab switcher, settings and theme system, native file explorer, native file chooser, XDG Desktop Portal integration, GTK 3 compatibility bridge, device/network interfaces, and SQLite-backed UI localization.

> **Project status:** This repository is an active development snapshot. The project handout is the authoritative implementation and maintenance guide. Features and platform integration should be treated as under active development until validated on a clean system.

## Repository contents

- `xlight.cpp` — main window manager entry point
- `xlight_files.cpp` — standalone file explorer and portal backend entry point
- `xlight_gtk_picker.c` — GTK 3 compatibility module for legacy file chooser dialogs
- `*.hpp` — window manager, UI framework, taskbar, settings, explorer, device and portal components
- `Makefile` — build and installation targets
- `language_seed.sql` — source localization database
- `handout.md` — canonical architecture, behavior, dependency, constraint and development guide
- `FILE_PICKER_INTEGRATION.md` — file chooser and portal integration notes
- `LANGUAGES.md` — localization architecture and database schema
- `tests/` — currently included smoke test sources

## Build environment

The project targets Linux with an X11 session. The primary build uses C++17, Xlib, Cairo, PangoCairo, and SQLite. PangoCairo provides UTF-8 shaping, bidirectional layout, and system font fallback for UI text. D-Bus, GTK 3, XRandR, and librsvg are used by relevant optional or integration components.

On Debian 12/13 and compatible Debian-family systems, install the development dependencies:

```bash
sudo apt update
sudo apt install -y \
  build-essential pkg-config \
  libx11-dev libcairo2-dev libpango1.0-dev \
  sqlite3 libsqlite3-dev \
  libdbus-1-dev libxrandr-dev librsvg2-dev \
  libgtk-3-dev bluez network-manager iproute2 wpasupplicant pipewire-audio \
  openvpn wireguard-tools strongswan xl2tpd ppp openconnect \
  network-manager-l2tp network-manager-openvpn network-manager-openconnect \
  network-manager-strongswan \
  remmina remmina-plugin-rdp remmina-plugin-vnc \
  tigervnc-viewer
```

Build the main binaries and GTK 3 compatibility module:

```bash
make -j"$(nproc)" xlight xlight-files xlight-gtk-picker.so
```

## Starting Xlight with startx

Debian's `startx` passes an explicit client executable to `xinit`. Use a path containing `./` or an absolute path; a bare command such as `startx xlight` or `startx xlight-session-dev` is not a reliable way to select the client.

From the repository root, start the development session (including session setup and Picom):

```bash
startx "$PWD/xlight-session-dev"
```

To run the built window-manager binary directly for debugging (bypasses session setup and Picom):

```bash
startx "$PWD/xlight"
```

After installation, use the installed session launcher:

```bash
startx /usr/local/bin/xlight-session
```


The Makefile also provisions a compact Unicode font fallback set: Noto core/script fonts (including Arabic/Persian coverage) and Noto Color Emoji. It refreshes Fontconfig's cache and verifies the families are discoverable; the UI keeps using its existing generic `Sans` family, so no new global UI font selection is hard-coded. Large CJK font collections are intentionally not installed. The Makefile also provisions a Print Screen backend: it accepts Flameshot, Spectacle, GNOME Screenshot, Xfce Screenshooter, `scrot`, `maim`, or ImageMagick `import`; if none is installed, it tries multiple package candidates instead of treating `scrot` as mandatory. The Makefile checks BlueZ (`bluetoothctl` and `bluetoothd`), networking, desktop audio, and VPN/remote-desktop runtime clients. The `ensure-connectivity` bootstrap installs NetworkManager (including `nmcli`) and the L2TP, OpenVPN, OpenConnect and strongSwan VPN plugins unconditionally, together with OpenVPN, WireGuard tools, strongSwan, xl2tpd, PPP, OpenConnect, Remmina's RDP/VNC plugins and TigerVNC. The SPICE plugin is installed opportunistically when the distribution provides it; Debian 12 Bookworm does not provide it in the configured repositories. The target does not explicitly enable/disable NetworkManager or remove another network provider. The Start Menu Settings view now exposes Network & Internet and Remote Desktop cards: the VPN panel lists/activates/removes NetworkManager profiles, creates L2TP/IPsec, IKEv2/strongSwan and OpenConnect profiles, and imports OpenVPN/WireGuard configurations; the Remote Desktop panel saves RDP/VNC profiles and launches Remmina or TigerVNC. VPN profile management requires the NetworkManager service to be running and the relevant plugin to be installed. Credentials are not stored in Xlight's profiles or passed in command arguments; VPN authentication depends on an active NetworkManager secret agent, while remote desktop credentials are entered in the client. Set `XLIVE_SKIP_CONNECTIVITY_BOOTSTRAP=1` to skip these host package changes in CI/containers. The `ensure-audio` bootstrap detects active PipeWire, PulseAudio and JACK sessions and preserves an existing setup. When no desktop audio server is configured, it installs PipeWire with WirePlumber, ALSA support and PulseAudio compatibility; PulseAudio is the fallback if PipeWire cannot be installed. The volume popup displays human-readable output descriptions (PipeWire `node.description` or PulseAudio sink `Description:`), uses backend identifiers only internally, and lists selectable HDMI/Bluetooth output profiles. PipeWire profiles are enumerated natively through `pw-cli` (also on older WirePlumber releases without `wpctl get-profile`); PulseAudio card profiles are the compatibility fallback. The selected output/profile is saved in `~/.config/xlight/audio-output` and restored after login. The audio bootstrap installs `alsa-utils` diagnostics and the PipeWire BlueZ plugin or PulseAudio Bluetooth module where needed; it uses the PulseAudio-compatible bridge only when native PipeWire control is unavailable. The session launcher starts the selected audio services, including a non-systemd fallback. It preserves the existing wired/IP manager and detects Wi-Fi separately. If a wireless adapter is present but no Wi-Fi provider is available, it installs and starts iwd without replacing systemd-networkd, Wicked, or ifupdown. NetworkManager with Wi-Fi support remains the fallback when no wired manager is detected. It also ensures the `ip` utility and enables/starts the selected services when the host init system supports them. The Network popup detects wired/IP and Wi-Fi providers independently: systemd-networkd uses `networkctl`, Wicked uses `wicked ifup`/`wicked ifdown`, ifupdown uses `ifup`/`ifdown`, NetworkManager uses `nmcli`, and iwd/ConnMan provide their own Wi-Fi scan and connection paths. A missing physical Bluetooth adapter or network interface is reported separately and does not by itself fail the build. `XLIVE_SKIP_NETWORK_BOOTSTRAP=1` skips host network installation/service changes in CI or containers. The Makefile also contains broader `all`, install, and cleanup targets. Review those targets before running them: some install system/session files or adjust the current user's desktop configuration.

## Development notes

1. Read `handout.md` before changing architecture or shared interfaces.
2. Keep changes scoped and build/test the affected targets.
3. Update the relevant `handout.md` sections in place whenever architecture, public interfaces, widgets, dependencies, configuration, or documented behavior changes; avoid redundant changelogs and session logs.
4. Add or update tests when changing behavior.
5. Do not commit generated binaries, local installation logs, or generated databases. The Makefile regenerates the excluded build outputs from tracked source files.

## Current generated files (not tracked)

The `.gitignore` excludes:
- `xlight` and `xlight-files`
- `xlight-gtk-picker.so`
- `languages.sqlite3` (generated from `language_seed.sql`)
- `picom.conf.gen`
- local install/build logs and common editor/build artifacts

## Project handout

See [`handout.md`](handout.md) for the component map, architectural constraints, build behavior, runtime notes, dependency bootstrap rules and development gotchas.

## License

No license file was present in the supplied project snapshot. Until the project owner chooses and adds a license, assume that the source is **not licensed for redistribution or reuse**. Do not add a license automatically.


### VPN and remote-desktop dependencies

The `ensure-connectivity` Make target installs NetworkManager (`network-manager`, which provides `nmcli`), all VPN plugins used by the current UI (L2TP, OpenVPN, WireGuard, IKEv2/strongSwan and OpenConnect), and Remmina RDP/VNC/SPICE plugins plus TigerVNC. These are required dependencies, not best-effort optional installs. Debian/Ubuntu package names are centralized in `CONNECTIVITY_DEB_DEPENDS` for reuse when Debian package metadata (`debian/control`) is introduced.
