# Xlight (xlive) | Project Handout

## Purpose & Maintenance Rules

This handout gives AI assistants sufficient project context to modify Xlight without reading the entire codebase.

**Mandatory:** Any change to architecture, public interfaces, widgets, configuration, or documented behavior must update this handout. Keep the main sections authoritative and avoid redundant changelog or session-log entries.

### Output Rules
- Return only changed files.
- Never use conventional `+`/`-` unified diffs because `+` and `-` are valid C/C++ operators/tokens and cannot be safely stripped via Find & Replace All.
- Prefer unprefixed `<<<SEARCH / ===REPLACE / >>>END` blocks or complete files when concise.
- For explicitly requested inline comparisons, use `§+ ` for additions and `§- ` for deletions (non-ASCII `§` U+00A7 never appears in valid C/C++ syntax and can be removed in one Find & Replace All).
- Use language-specific fenced blocks for source files.
- In `.md` files, avoid nested triple-backtick fences; use 4-space indentation or quadruple fences.
- Never invent cross-chat resume tokens; reconstruct state from saved files.

### Chunking Limits (only for gemini llm)
- Target ≤750 lines or ≤30,000 characters per response.
- Absolute maximum: 1,100 lines or 50,000 characters.
- Stop at file boundaries first; if a single file exceeds the budget, stop only after a complete top-level unit (function, method, class, CSS block, SQL statement, closing section tag).
- Never split functions, statements, strings, or classes.
- On reaching the limit, close the code fence and emit:

    STOP_AT_BOUNDARY | file=<path> | last_completed=<function/class/block_name> | status=<COMPLETE|PARTIAL> | remaining=<files_or_sections>

- When instructed to "continue", resume strictly from the line immediately after `last_completed` without duplication or preamble.

---

## 1. Project Overview & Architecture

**Xlight (xlive)** is a lightweight, single-threaded X11 reparenting window manager written in C++17.

### Primary Components
- X11 window manager with EWMH support, snapping, tiling, fullscreen handling, and per-instance placement persistence
- Retained-mode Cairo UI with dirty-rectangle rendering
- Interruptible animation scheduler with a global reduced-motion preference
- Runtime semantic theme registry with Dark, Light, Automatic, High-Contrast, Neutral/Cool/Warm palettes, and custom accent support
- Shared retained control library for settings rows, toggles, sliders, segmented selectors, pickers, checkboxes/radios, device rows, and capability/error states
- Centered Windows-style taskbar with stable application identity labels (desktop-entry name/executable identity, independent of the focused window title), one app-group entry per application, persistent per-app left/right placement, expanded/collapsed indicators, system controls, a flat headerless 360px-max scrollable group picker with focused/hover row states and dividers, and context actions including batched close-all and fullscreen-aware wording
- MRU Alt+Tab window switcher
- Configurable global keyboard, media, modifier-tap, and mouse shortcut engine
- Native standalone, single-instance, multi-tab File Explorer (`xlight-files`) with 7-Zip integration and XDND v5 drag-and-drop
- SQLite-backed multilingual UI system
- Settings interface for Appearance, taskbar, Time, Region & Language, shortcuts, devices/drivers, and WM reload
- Phase B service modules for RandR display discovery/preview rollback, NetworkManager Wi-Fi with a D-Bus SecretAgent, and conservative polkit-agent handoff
- Native Linux graphics-management integration: PCI/DRM inventory, per-session GLX/Vulkan/VA-API validation, switcheroo-control discovery, and per-application GPU launch preferences

### Architectural Constraints
- C++17 + Xlib + Cairo + PangoCairo; optional `librsvg-2.0`, `dbus-1`, and `xrandr`; SQLite required
- The core window manager does not depend on GTK, Qt, or Electron; host networking, Bluetooth, audio, compositor, portal, and graphics integrations use OS-managed services where available
- Graphics management integrates Linux DRM/KMS, Mesa/vendor drivers, PRIME, and switcheroo-control; it is not a replacement driver stack and adds no mandatory GPU-driver dependency. `procps`/`pgrep` is installed as a small runtime utility dependency for process/display-scoped Picom and network-provider detection; GLX/Vulkan/VA-API probe tools remain optional.
- PCI display-connector ownership is not treated as proof of the active OpenGL renderer; GLX, Vulkan, and VA-API probes are reported as active-session capabilities unless a reliable per-device mapping exists
- GPU offload is selected per application at launch: use an explicit switcherooctl GPU index when PCI mapping is available, Mesa DRI_PRIME for supported Mesa drivers, or NVIDIA PRIME Render Offload only for a verified modern proprietary driver and unambiguous target
- Never install or switch GPU drivers automatically, mutate render-node ACLs/groups, alter Xorg/Picom compositor GPU selection, or claim arbitrary JavaScript/DOM/layout work can be offloaded to the GPU
- VPN credentials and other secrets must not be placed in command-line arguments; NetworkManager SecretAgent prompting remains pending, and Xlight must not persist VPN secrets.
- Single-threaded event loops using `poll()`
- Idle CPU target: 0%; `poll(-1)` when no work is scheduled
- Animation cadence: approximately 60 FPS (16.6 ms) only while active
- Clock/battery updates: 5-second intervals
- Rendering uses X11 backing Pixmaps; only dirty rectangles are repainted and transferred via `XCopyArea`
- Expose events re-blit existing Pixmap contents without Cairo re-rendering
- Slow external commands and file operations must execute asynchronously (`AsyncRunner` is defined in `wm_types.hpp`; Phase B providers use `service_process.hpp`, with shell-free `fork()`/`execv()`, non-blocking pipes and deadlines)
- Each popup or major feature should remain in its own header
- All editable single-line UI controls use `fw::InputBox`; mouse activation explicitly assigns X11 keyboard focus to the owning client window, rather than relying only on the widget's logical focus flag
- The WM-owned Settings client (`WM_CLASS` resource name `xlight-settings`) is excluded from the synchronous passive `XGrabButton` policy used for external clients. Settings dispatches its own button events; applying the passive grab to it can leave the synchronous pointer frozen when its handler consumes a press without replaying it. External application clients retain synchronous `ReplayPointer` click handling and the Alt-drag active-grab transition.
- All Cairo text, arc, circle, and rounded-rectangle drawing uses `fw::Cairo`
- Taskbar group labels represent the application identity (desktop-entry display name when available, otherwise executable/WM_CLASS identity); individual window titles remain inside the group picker and never replace the app label when focus changes.
- The taskbar's application icon follows the app identity: a desktop-entry icon is preferred, with the first/main group member as fallback; it does not switch to whichever window is focused.
- The task-group popup is headerless and flat: 420px wide, 360px maximum height, 48px rows, wheel scrolling, a focused-row selection fill/accent, a separate hover fill, and bottom dividers except after the final group member. It displays only each member's icon and window title.
- Group Close All queues graceful `WM_DELETE_WINDOW` requests for every distinct member client and flushes the X connection as one batch; clients without the protocol are terminated through the WM's fallback path.
- `fw::Cairo` renders text with PangoCairo for UTF-8, complex-script shaping, bidirectional layout, glyph-aware measurement/ellipsis, and system font fallback
- The generic `Sans` family remains the renderer's requested family; Fontconfig/Pango select installed fallback faces per missing script or emoji glyph
- `ensure-fonts` installs a compact Noto set (core/script coverage, including Arabic/Persian, plus Noto Color Emoji), refreshes the font cache, and verifies the fonts are discoverable; it does not install the large CJK collections
- Normal UI phrases pass through SQLite localization; dynamic titles, filenames, and tooltip content use raw shaped text and are never translated
- Theme changes invalidate every registered `ui::Canvas` and refresh its X11 background/border immediately
- Runtime semantic theme colors are read from `theme::active_tokens()` (for example, `text_primary`, `text_secondary`, and `text_muted`); only explicitly declared legacy compatibility names may be accessed directly from the `theme` namespace.
- Reduced motion is centralized in `anim::reduced_motion()` and is honored by `anim::Animated::go()`

---

## 2. Build, Dependencies & Configuration

### Compiler
C++17: `-O2 -std=c++17 -Wall -Wextra`

### Dependencies
| Library | Requirement | Purpose |
|---|---|---|
| X11 / `libx11-dev` | Required | Window management |
| Cairo / `libcairo2-dev` | Required | UI surfaces and vector drawing |
| PangoCairo / `libpango1.0-dev` | Required; Makefile verifies `pkg-config pangocairo` and installs the development package for supported distributions | UTF-8 text shaping, bidirectional/complex-script layout, glyph metrics, and system font fallback |
| Fontconfig + Noto core/script fonts + Noto Color Emoji | Required runtime font coverage; Makefile ensures availability (`ensure-fonts`) and refreshes the font cache | Preserves the existing generic `Sans` selection while supplying missing glyphs for Arabic/Persian and other scripts plus color emoji; large CJK collections are intentionally excluded |
| SQLite3 / `libsqlite3-dev` | Required; Makefile ensures availability (`ensure-sqlite`) | Localization database |
| `librsvg-2.0` / `librsvg2-dev` | Optional; auto-detected | SVG icons (`HAVE_RSVG`) |
| `dbus-1` / `libdbus-1-dev` | Optional; Makefile checks/ensures availability (`ensure-dbus`) | Explorer FileManager1 and NetworkManager SecretAgent (`HAVE_DBUS`) |
| XRandR / `libxrandr-dev` | Optional; detected with `pkg-config` | Monitor discovery, modes, layout preview/rollback and software gamma (`HAVE_XRANDR`) |
| `picom` | Makefile-managed | Compositor/animations |
| Graphics management | Header-only GCM; `procps` (`pgrep`) is a required runtime utility installed by `ensure-build-deps` | Reads kernel sysfs/DRM inventory; `switcherooctl`, `glxinfo`, `vulkaninfo`, `vainfo`, and `timeout` are optional diagnostics/integrations. Missing timeout leaves probes inconclusive rather than running unbounded commands |
| `7zip` (provides `7z`) | Required runtime utility; Makefile ensures availability (`ensure-7zip`) | Explorer archive listing, testing, compression and extraction |
| `scrot`, `maim`, ImageMagick (`import`), Flameshot, Spectacle, GNOME Screenshot or Xfce Screenshooter | Required screenshot runtime; `ensure-screenshot` accepts any available backend and attempts to install `scrot`, then `maim`, then ImageMagick when none is present | Full-screen Print Screen capture; `scrot`, `maim` and Flameshot also support the area-capture fallback |
| BlueZ (`bluez`; Arch also `bluez-utils`; Alpine also `bluez-openrc`) | Required runtime stack for the Bluetooth popup; Makefile ensures `bluetoothctl` and `bluetoothd` (`ensure-bluetooth`) and configures the service | Bluetooth discovery, pairing, connection and controller access |
| Wired/IP provider (`NetworkManager`, `ConnMan`, `systemd-networkd`, Wicked, or configured `ifupdown`) and independent Wi-Fi provider (`NetworkManager`, `iwd`, `ConnMan`, or active `wpa_supplicant`) | Existing wired and Wi-Fi providers are preserved, including installed but inactive NetworkManager/ConnMan. When Wi-Fi hardware is present with no provider, `ensure-networking` installs and starts iwd; it does not start iwd alongside an active `wpa_supplicant`. NetworkManager with Wi-Fi support remains the fallback when no wired manager exists. | Wired/IP control and Wi-Fi scanning/authentication |
| `iproute2` (`iproute` on Fedora) | Required runtime utility; Makefile ensures the `ip` command (`ensure-networking`) | Interface discovery, status, IP display and generic wired-link controls |
| NetworkManager (`network-manager` / `NetworkManager` / `networkmanager`, including `nmcli`) | Required runtime dependency installed and verified before optional plugins by `ensure-connectivity`; Ubuntu Universe is enabled when needed for plugin package discovery; the target does not explicitly enable/disable services or remove another provider | VPN UI profile listing, creation, activation and removal use the NetworkManager CLI/API; standalone VPN engines alone are insufficient |
| NetworkManager VPN plugins (L2TP, OpenVPN, OpenConnect, strongSwan/IKEv2) | Installed by `ensure-connectivity` with distribution-specific package names; on apt systems each plugin is attempted separately so one unavailable optional plugin cannot prevent NetworkManager itself from installing | Native profile integration for the VPN protocols exposed by Settings |
| OpenVPN, WireGuard tools, strongSwan, xl2tpd, PPP and OpenConnect | Runtime engines/tools installed by `ensure-connectivity`; WireGuard support is native in modern NetworkManager and `wireguard-tools` supplies `wg`/`wg-quick` | OpenVPN, WireGuard, L2TP/IPsec and OpenConnect protocol backends; L2TP requires the L2TP plugin, xl2tpd and PPP support |
| Remmina, RDP/VNC/SPICE plugins and TigerVNC Viewer | Runtime clients and available protocol plugins installed by `ensure-connectivity`; package names vary by distribution | RDP/VNC/SPICE remote desktop through Remmina and standalone VNC through TigerVNC |
| PipeWire (`pipewire`, `pipewire-pulse`/`pipewire-pulseaudio`, `wireplumber`, `pipewire-alsa`) or PulseAudio (`pulseaudio`) | Required desktop audio runtime; `ensure-audio` preserves active PipeWire/PulseAudio packages or an active JACK server, otherwise installs PipeWire first and falls back to PulseAudio. ALSA-only hardware support is not considered a desktop audio server. | Taskbar volume/mute and application audio routing |
| PipeWire CLI utilities (`wpctl`, `pw-cli`) and optional PulseAudio client utilities (`pactl`; `pulseaudio-utils` on Debian/Fedora/openSUSE/Alpine, `libpulse` on Arch) | Native PipeWire controls are preferred and do not require the PulseAudio bridge; `pactl` is installed only for PulseAudio or compatibility fallback paths | Taskbar output-device selector, card profiles, default-sink selection, and persistent output preference |
| WPA supplicant / Wi-Fi backend | Installed with the fallback NetworkManager stack where needed (`wpasupplicant`, `wpa_supplicant`, or distro Wi-Fi plugin) | WPA/WPA2 Wi-Fi authentication |

Without `librsvg`, PNG loading and Cairo vector icon fallbacks remain available. `XLIVE_SKIP_AUDIO_BOOTSTRAP=1` skips audio package/service changes in CI or containers; `XLIGHT_DISABLE_AUDIO_AUTOSTART=1` disables Xlight session audio autostart.

### Build Commands
- `make`: builds `./xlight`, `./xlight-gpu-launch`, and `./xlight-files`; ensures X11/Cairo/PangoCairo build dependencies, Unicode fallback fonts (`ensure-fonts`), SQLite, 7-Zip (`7z`), a screenshot backend (`ensure-screenshot`; accepts scrot, maim, ImageMagick import, Flameshot, Spectacle, GNOME Screenshot or Xfce Screenshooter and tries multiple package candidates), BlueZ (`bluetoothctl` and `bluetoothd`), wired/IP and Wi-Fi providers, `iproute2` (`ip`), VPN engines and remote desktop clients (`ensure-connectivity`), desktop audio (`ensure-audio`), D-Bus, and picom; preserves an existing wired manager and independently detects Wi-Fi support; when a Wi-Fi adapter is present without NetworkManager, iwd, or ConnMan, installs and starts iwd without replacing systemd-networkd/Wicked/ifupdown; installs/configures NetworkManager with Wi-Fi support only when no wired manager exists; enables/starts required services when the host init system supports it; detects optional XRandR; generates `languages.sqlite3`; installs user configuration, desktop/MIME defaults, and FileManager1 service registration
- Install `libxrandr-dev` (or the distribution equivalent) to enable display controls; without it the display provider returns `Unsupported` rather than presenting working controls
- `sudo make install`: installs binaries under `/usr/local/bin`, desktop entry under `/usr/local/share/applications`, D-Bus service, and picom configuration under `/etc/xdg/picom.conf`
- make graphics-status: runs the read-only PCI/DRM, switcheroo-control, optional diagnostic-tool, and compositor status script; it never installs packages or changes drivers/permissions
- `make test-graphics`: compiles and runs the isolated graphics-management regression tests plus Python routing/GCM checks when `python3` is available
- `xlight-gpu-launch --explain <app|xdg-open URL>`: prints the resolved GPU policy decision, matched `.desktop` ID, target PCI device, method, preview env vars, and single-instance running warning without launching
- `make clean`: cleans build outputs

### Dependency Change Detection & Maintenance (Mandatory)

For every implementation change, inspect newly added or changed source files, headers, tests, scripts, build targets, and external integrations for new system/build/runtime dependencies. Do not wait for a user to report a missing package.

When a dependency is introduced:
1. Classify it as required or optional, and build-time or runtime. Preserve optionality when the feature can degrade safely.
2. Update the Makefile in the same change: package-manager detection/installation for required dependencies; `pkg-config` or equivalent feature detection and compile/link flags for optional libraries; runtime-tool checks/install targets where appropriate.
3. Cover every supported package manager already handled by the Makefile, and keep package names distribution-correct.
4. Ensure bootstrap happens before Makefile feature/flag detection, using a recursive Make invocation when installation can change `pkg-config` results.
5. Check both the normal build and direct component targets so no supported entry point silently skips required dependency setup.
6. Add or update tests/static checks for dependency detection and document fallbacks when optional packages are absent.
7. Update this dependency table and installation instructions in the same commit. Never leave a newly introduced dependency as an undocumented manual prerequisite.
8. Verify the Makefile parses, inspect the resulting commands with a dry run where practical, and run a real build/test on an available supported environment. Clearly record anything not verified.

Before declaring a change complete, compare source-level includes, linker references, invoked external executables, generated tools, and CI/test requirements against the Makefile's dependency declarations. A dependency audit is part of every code review, not a one-time setup task.

### Observed legacy hybrid-GPU baseline (2026-12-31)

- Chrome reports Canvas, compositing, OpenGL, rasterization, video decode, WebGL, and WebGPU hardware accelerated, with multiple raster threads enabled. Video encode is software-only; Vulkan is software-only/disabled in the reported browser configuration.
- The active OpenGL renderer is Intel Mesa on Intel HD Graphics 3000 (Sandy Bridge, `i915`). The discrete GPU is NVIDIA GeForce GT 540M (GF108/Fermi) bound to `nouveau`.
- Keep Intel as the default desktop/browser renderer: the observed browser path is already hardware accelerated. Do not force the legacy NVIDIA GPU globally or treat browser Vulkan/video encode flags as a reason to install/switch drivers.
- The GT 540M must not be offered as modern proprietary NVIDIA PRIME Render Offload. Nouveau may expose Mesa DRI_PRIME for compatible OpenGL workloads, but availability/performance must be verified on the active machine; Fermi reclocking and Vulkan support are constrained. Use per-app offload only when a measured workload benefits.
- These browser observations are a user-provided baseline, not a runtime validation result from Xlive GCM. GCM must continue to report active-session GLX/Vulkan/VA-API probes independently and avoid claiming per-device browser acceleration without a reliable mapping.

### Picom
`scripts/select-picom-backend.sh` is the single device-agnostic selector shared by `Makefile` (build time) and `xlight-session` / `xlight-session-dev` (session startup, before `xlight_session_run`). It requires a real character-device `/dev/dri/renderD*`, active `DISPLAY`, `glxinfo -B`, `timeout`, explicit `direct rendering: Yes`, and a non-software renderer before selecting `glx`; otherwise it selects `xrender`. In `--apply` mode it refuses symlinks/non-regular files, honors `XLIGHT_PICOM_KEEP_CONFIG=1`, and atomically updates only the `backend = \"...\";` line while preserving all other user rules. Explicit `XLIGHT_PICOM_BACKEND=xrender|glx|egl` remains an operator override; EGL is accepted only when the installed Picom advertises it. The shared `xlight-session-common.sh` starts Picom before launching Xlight, reuses an already-running instance, reads the user config before system defaults, and records startup diagnostics in `~/.local/state/xlight/picom-startup.log`. Set `XLIGHT_PICOM_AUTOSTART=0` to disable session-managed Picom startup.

- Version ≥12: retain minimize/restore/hide/show scale and fade animation rules
- Version <12: strip the `#@ANIM_BEGIN` to `#@ANIM_END` configuration block
- The Picom show/hide animation exclusion matches `window_type != 'normal'`. Every Xlight override-redirect UI surface must set `_NET_WM_WINDOW_TYPE` before mapping: taskbar dock, popup/dropdown menus, tooltips, and the Alt-Tab dialog. EWMH treats an override-redirect window with no type as `normal`, so it would otherwise receive the normal-window show/hide animation. Regression coverage: `tests/test_popup_window_types.py`.

### Persistent Configuration

Base directory: `$XDG_CONFIG_HOME/xlight/` or `~/.config/xlight/`.

| File | Contents |
|---|---|
| `taskbar.json` | Taskbar side, heights, keyboard layouts, pinned left/right applications, and stable per-app left/right placement preferences (`app_side_preferences`) |
| `placements.json` | Per-app/per-instance window geometry |
| `shortcuts.json` | Keyboard/media/mouse bindings and custom commands |
| `explorer_views.json` | Per-directory display preferences, sidebar state/pins |
| `languages.sqlite3` | Locales, translations, selected language |
| `appearance.json` | Versioned theme mode, palette, optional accent/token overrides, reduced motion, translucency, and text scale |
| `appearance.json.bak` | Last-known-good appearance configuration backup |
| `audio-output` | Selected PulseAudio/PipeWire sink name, restored when that output is available at the next Xlight login |
| `display-layout.json` | Last user-confirmed RandR display layout (written only after Keep) |
| `file-dialog-bookmarks.txt` | Native file chooser bookmarks |
| `file-dialog-recent.txt` | Recent folders; written only when the caller opts in |
| `file-dialog-recent-files.txt` | Recent file paths; written only when the caller opts in |
| `autostart` | Executable startup script; skipped during hot reload |
| `icons/*.svg` | Custom close/minimize/maximize/restore icons |

### Audio Output Configuration
- The taskbar volume popup enumerates PipeWire sinks from the human-readable `wpctl status` view and uses node descriptions for display. PulseAudio/PipeWire-Pulse sinks use the `Description:` field from `pactl list sinks`; backend node/sink names remain internal routing identifiers.
- Native PipeWire card profiles are enumerated with `pw-cli enum-params DEVICE EnumProfile`, including on older WirePlumber versions where `wpctl` does not provide `get-profile`. The UI reads the profile index, name, description and availability, filters to output-capable profiles, and activates a choice with `pw-cli set-param DEVICE Profile '{ index: N, save: true }'`. It uses the stable `device.name` for preference persistence and resolves the current PipeWire device ID when restoring at login. This path does not require `pactl` or the PipeWire PulseAudio bridge.
- The `pactl list cards` / `pactl set-card-profile` path remains as a compatibility fallback for PulseAudio and PipeWire systems without native `pw-cli` profile control. It exposes available inactive output profiles, such as HDMI, while skipping profiles marked unavailable or with zero output sinks.
- Connected Bluetooth playback devices appear as regular PipeWire/PulseAudio sinks, with their device descriptions as visible labels. Bluetooth cards also expose their available output profiles; the UI labels those options as Bluetooth devices instead of exposing BlueZ object IDs. A paired but disconnected Bluetooth device is not yet an active audio output and will not be offered until connected.
- Selecting a PipeWire sink uses `wpctl set-default`; selecting a native PipeWire card profile uses `pw-cli set-param`, then polls for the new sink by its owning `device.id` and verifies `wpctl set-default` before saving the preference. This handles profile activation that takes longer than a fixed delay and avoids marking a failed switch as successful. PulseAudio-compatible sink selection uses `pactl set-default-sink` and moves existing sink-input streams. The chosen sink/profile is saved in `$XDG_CONFIG_HOME/xlight/audio-output` (normally `~/.config/xlight/audio-output`) and restored after the audio server starts; the login restore path also retries until the new profile sink appears and becomes the default.
- The audio bootstrap installs PipeWire's native command-line tools when missing (`pipewire-bin` on Debian/Ubuntu, `pipewire` on Arch, `pipewire-utils` on Fedora, `pipewire-tools` on openSUSE/Alpine), plus `alsa-utils` diagnostics (`aplay`). It installs `pactl` / PipeWire Pulse compatibility only where native PipeWire control is unavailable or the active server is PulseAudio. For PipeWire Bluetooth audio it installs the BlueZ SPA plugin (`libspa-0.2-bluetooth` on Debian/Ubuntu; distribution-specific PipeWire plugin packages elsewhere). Native PulseAudio receives its Bluetooth module package where available. Newly installed PipeWire Bluetooth plugins require WirePlumber to restart or the user to log out and back in.
- ALSA-only and JACK-only sessions do not expose a portable session-wide output-routing API equivalent to PipeWire/PulseAudio. Xlight does not present raw ALSA cards or JACK ports as if they were routable desktop outputs.
- Set `XLIVE_SKIP_AUDIO_OPTIONAL_TOOLS=1` to skip optional client, diagnostic and Bluetooth plugin package installation in tests/containers; `XLIVE_SKIP_AUDIO_BOOTSTRAP=1` skips all audio bootstrap actions.

### Taskbar Configuration
- Side: `top` or `bottom`.
- `full_height`: 26–80; default 44.
- `mini_height`: 6–36; default 18.
- Pinned applications store title, `wm_class`, and executable command.
- `app_side_preferences` stores a stable app identity and its preferred `left` or `right` side. A first-time app is placed on the less-populated side and that choice becomes its saved default; a completed cross-side drag replaces the preference and overrides future balancing.
- Settings provides -/+/mouse-wheel height controls and Reset Defaults.

### Window Decorations and Resizing

- The WM detects client-side decorations using the GTK `_GTK_FRAME_EXTENTS` property and explicit Motif `_MOTIF_WM_HINTS` requests with decorations disabled. Such clients retain their own titlebar, controls, and in-client drag behavior; Xlight does not draw a second titlebar or button row.
- Other clients receive the normal Xlight titlebar. The titlebar spans the complete client/frame width. In-process top-level UI clients created on the WM's own X connection must explicitly call `wm().manage_client_window(window)`; their own `XMapWindow` request is not redirected back to the same connection as `MapRequest`.
- Managed frames and native X borders have zero visible border width. Eight separate, override-redirect `InputOnly` resize targets provide an 8-pixel invisible hit area immediately outside the frame edge (four edges and four corners); none overlap the frame or its client content. These targets are raised with their owning frame and hidden for maximized, fullscreen, and minimized windows.
- Resize drags from frame edges use an explicit pointer grab, so motion and release continue to reach the WM after the pointer leaves the initial hit target. Client click-to-focus uses a synchronous passive button grab so ordinary left/right clicks can be replayed to the application with `XAllowEvents(ReplayPointer)`. Alt+left/right drag converts the already-active passive grab with `XChangeActivePointerGrab`, then thaws it with `XAllowEvents(AsyncPointer)` so motion/release reach the WM. This avoids both swallowed application clicks and a second `XGrabPointer` failure. Client titlebar dragging and toolkit-initiated resizing use the EWMH `_NET_WM_MOVERESIZE` protocol (including all eight edge/corner directions, move, and cancel); Xlight advertises that capability in `_NET_SUPPORTED`.
- CSD detection uses X11 decoration hints rather than application-name lists. A client that supplies custom controls but publishes neither supported hint cannot be identified reliably and may need Alt+drag until it advertises a standard hint.

### Window Placement
`placements.json` keys entries by lowercased `wm_class`, falling back to window title.

Stored geometry: `x`, `y`, `w`, `h`, and `s` (has-size flag), including per-instance positions.

---

## 3. Runtime, Events & Window Management

### Startup
`xlight.cpp`:
1. Initializes X11 root with `SubstructureRedirectMask | SubstructureNotifyMask`.
2. Initializes `ui::ctx()` and EWMH atoms. `ui::Context::init()` initializes the semantic theme engine and loads `appearance.json` (or a valid `.bak` fallback).
3. Loads placements and shortcuts; grabs configured bindings.
4. Initializes `WmApi` and Taskbar.
5. Loads active language database/locale before creating localized UI (copy `languages.sqlite3` to the user config directory on first launch).
6. Scans existing windows and restores hot-reload state if present.

### Main Event Loop
1. Drain `XPending(dpy)` and dispatch events:
   - Active Alt+Tab takes keyboard/mouse priority.
   - Global shortcuts intercept input unless shortcut recording is active.
   - Taskbar handles owned X11 selections, active popups, and tooltips. Its Settings event handler accepts only events whose target/owner/requestor is the Settings client window; unrelated application events continue to WM dispatch.
   - Active popups own their pointer grab and receive keyboard focus; replacing an open popup must close it through `wm().close_popup()` first so the old pointer grab is released before the new window is mapped.
   - Remaining events reach WM handlers.
2. Run `ui::ctx().sched.run(now_ms)`.
3. Flush dirty Canvas regions.
4. `poll()` on X11 socket and asynchronous pipe FDs using scheduler timeout.
5. Dispatch completed asynchronous operations and callbacks via `wm().async.handle_poll()` in WM contexts.

WM handles mapping, configuration, unmapping, destruction, properties, keyboard/mouse, focus, and exposure.

### Stage 2 — Phase B: Critical Infrastructure

Phase B adds provider modules and a poll-loop adapter. The current XDG FileChooser integration is served by `xlight-files --portal` and uses the shared Explorer picker mode; `org.freedesktop.FileManager1` remains a separate folder-opening API.

#### `service_process.hpp`
- `services::AsyncProcessRunner` executes fixed executable paths with an argument vector (`execv`, never a shell command string).
- Captures combined stdout/stderr through non-blocking pipes, applies a deadline, caps retained output, and supports cancellation/reaping.
- It is intended for the owning event loop; callers append its `pollfd`s, dispatch readiness, and call `tick()` on normal loop wakeups.

#### Shared Explorer picker mode (`file_explorer.hpp`)

- `files::PickerRequest` describes the portal chooser operation, including Open, Open Multiple, Save, and Select Folder behavior, initial location/name, filters, and parent window.
- `ExplorerWindow::open_picker(request, callback)` creates a normally managed Explorer window in one-request picker mode. It reuses the Files application's navigation, sidebar, breadcrumbs, search, views, sorting, file model, and theme rather than maintaining a second file-browser implementation.
- Picker mode hides the multi-tab strip and uses an action-specific footer and selection rules. The window remains independently managed and can be moved, resized, minimized, and restored like other Explorer windows.
- The D-Bus portal adapter in `xlight_files.cpp` calls `explorer_mgr().open_picker()`. It serializes concurrent requests through a pending queue and supports cancellation of active or queued requests through the portal Request interface.
- Completion returns selected local paths and the active filter index to the adapter; the adapter converts selected paths to `file://` URIs for the XDG FileChooser response.

#### `display_manager.hpp`
- `display::DisplayManager` discovers connected outputs, EDID-derived identities, available modes/refresh rates, current primary/active state, and supported rotations when compiled with XRandR.
- `begin_preview(layout, timeout_seconds)` applies output/CRTC changes, including primary selection and enabling/disabling by omission; it snapshots the prior layout and screen geometry first. `keep_preview()` writes `display-layout.json`; `revert_preview()` and the event-loop timeout restore the snapshot.
- A layout must retain at least one active output and exactly one primary output. Unsupported XRandR builds/servers return an explicit capability result.
- `detect_brightness_capabilities()` reports kernel backlight entries and whether a usable RandR gamma ramp is exposed. `ddcutil_installed` means only that the executable is installed; it does not prove a monitor supports DDC/CI. Software gamma is explicitly not panel backlight control and is restored on teardown/layout changes.

#### `popup_network.hpp` and host network bootstrap
- `NetworkPopup` detects the wired/IP provider and Wi-Fi provider independently. Supported wired providers are NetworkManager, ConnMan, systemd-networkd, Wicked, ifupdown, and a raw Linux-link fallback. This permits combinations such as systemd-networkd for Ethernet/IP configuration with iwd for Wi-Fi authentication.
- Wired actions are routed through each provider's own control tool: NetworkManager uses `nmcli`, systemd-networkd uses `networkctl` status/up/down, Wicked uses `wicked ifup`/`wicked ifdown`, and ifupdown uses `ifup`/`ifdown`. Raw `ip link` changes are only the fallback when no supported manager owns the link. ConnMan manages Ethernet automatically, so the popup does not offer a misleading per-interface Ethernet toggle for it.
- Wi-Fi providers are detected separately: NetworkManager scans/connects via `network::NetworkManagerProvider`, iwd scans with `iwctl`, and ConnMan scans and connects to open/saved services with `connmanctl`. The popup displays the detected combination in its header rather than implying one daemon manages every device.
- NetworkManager connections are routed through `network::NetworkManagerProvider`; the popup starts a session SecretAgent, waits for its registration before offering secured networks, and displays a masked `fw::InputBox` when NetworkManager sends `GetSecrets`. Submit/cancel completes the outstanding D-Bus request directly. The password is never appended to `nmcli` arguments, passed through a shell, or written to a temporary file.
- The popup's NetworkManager process and SecretAgent descriptors are included in the X11 main loop's `poll()` set; readiness, process deadlines and asynchronous completion callbacks are dispatched by the taskbar bridge. Closing the popup cancels any open credential request and stops the provider cleanly.
- iwd and ConnMan secured networks are not yet connected through Xlive's native secure credential-agent paths. iwd and ConnMan open/saved connections are supported; protected networks are explicitly declined rather than passing a passphrase in command-line arguments or pretending the connection succeeded.
- `ensure-networking` checks existing managers before installing anything. It preserves installed NetworkManager/ConnMan even when inactive, recognizes active `wpa_supplicant` and iwd before deciding whether another Wi-Fi backend is needed, and only adds iwd when Wi-Fi hardware has no provider. If no wired/IP manager exists, it installs NetworkManager plus the distribution's Wi-Fi backend and `iproute2` using apt, pacman, dnf, zypper or apk.
- When a provider is present but inactive, the Makefile enables/starts its service where the host init system is supported. It does not start a second provider when an existing manager is already active. A missing non-loopback interface is reported as a hardware/driver/firmware warning rather than a package-install failure.
- `XLIVE_SKIP_NETWORK_BOOTSTRAP=1` is a CI/container escape hatch for builds where host networking must not be installed, enabled or started; normal user builds leave it unset.

#### Audio stack detection and session startup

- `scripts/ensure-audio.sh` runs through the `ensure-audio` Makefile target for both the normal build and direct `xlight` target. It checks the target user's session for a responding PipeWire server (`wpctl`), PulseAudio-compatible server (`pactl`), native PulseAudio daemon, or active JACK server before considering package installation.
- When no server is active, package detection preserves an already configured PipeWire stack (PulseAudio bridge or PipeWire plus WirePlumber) or native PulseAudio installation. ALSA utilities alone are not a complete desktop sound server.
- When no desktop sound server exists, PipeWire is preferred. Debian/Ubuntu use `pipewire-audio` when available (otherwise `pipewire`, `pipewire-pulse`, `wireplumber`, and `pipewire-alsa`); Arch, Fedora, openSUSE and Alpine use their distribution package names. If PipeWire installation fails, the script attempts native PulseAudio packages.
- On systemd systems, bootstrap enables PipeWire user sockets and WirePlumber globally and attempts to enable/start them for the target user. `xlight-session-common.sh` checks the user's session at login, asks a systemd user manager to start PipeWire units, and otherwise launches PipeWire/WirePlumber/PipeWire-Pulse or starts PulseAudio directly. It does not start a competing server when audio is already available.
- `XLIVE_SKIP_AUDIO_BOOTSTRAP=1` prevents package installation/system service changes during CI or container builds. `XLIGHT_DISABLE_AUDIO_AUTOSTART=1` disables session autostart for administrators managing audio themselves.

#### VPN and remote desktop integration

- The Start Menu Settings view exposes **Network & Internet** and **Remote Desktop** cards. The standalone SettingsApp sidebar also exposes these sections.
- SettingsApp explicitly adopts its in-process X11 window through `wm().manage_client_window(win_)`, so it is reparented into a normal WM frame with the same titlebar controls and resize affordances as other applications. It has no duplicate in-client top-right close control; the standard WM titlebar close button sends `WM_DELETE_WINDOW`. Its global event handler first verifies that pointer, keyboard, and selection events belong to the Settings client; clicks on other applications are left for normal WM handling and do not dismiss Settings.
- The VPN and Remote Desktop pages use a selectable protocol dropdown, responsive form geometry, and separate caption/input spacing. Inputs have 36px height; captions use their own baseline 12px above each input. The opt-in **Remember these settings** checkbox stores only the selected protocol and non-secret form values in separate per-page files under `~/.config/xlight/` (or `$XDG_CONFIG_HOME/xlight/`), with owner-only `0600` permissions. VPN passwords and IPsec pre-shared keys are never included in remembered form data.
- The VPN panel continues to read saved VPN connections from NetworkManager, activate/deactivate/remove profiles, create L2TP/IPsec, IKEv2/strongSwan and OpenConnect profiles, and import OpenVPN and WireGuard configuration files.
- Before activating a saved NetworkManager VPN, Xlight now inspects `nmcli connection show --active` and records the active profile types. It also captures `nmcli device status` when no physical NetworkManager base profile exists. If there is no active Ethernet/Wi-Fi/WWAN base profile, Xlight reads only the selected profile's VPN service type and non-secret `vpn.data`. For an L2TP profile it restores the saved gateway and username into the form and automatically starts the standalone backend when both secret fields are already filled. If the PPP password or IPsec PSK is not present in the form, it asks the user to enter them; clicking the saved profile's Connect action again then retries through the standalone backend. It never exports secrets from NetworkManager. Other VPN types stop with a precise explanation instead of making a doomed activation attempt.
- NetworkManager VPN activation uses NetworkManager's default route selection rather than forcing an interface inferred from device status. The Xlight NetworkManager SecretAgent advertises `NM_SECRET_AGENT_CAPABILITY_VPN_HINTS`, handles VPN `GetSecrets` requests, presents masked password and IPsec pre-shared-key prompts in the Network popup, returns all requested secret keys over D-Bus, and keeps accepted values in session memory only. L2TP profiles explicitly select password-based user authentication and PSK-based machine authentication, and mark both secrets as not saved.
- **Standalone L2TP/IPsec is available through the Settings page's Connect direct / Disconnect direct action.** It is intended for hosts where Wi-Fi/IP connectivity is managed outside NetworkManager (for example iwd plus systemd-networkd), so it does not activate, reconfigure, or replace the existing Wi-Fi provider. The direct form requests gateway, username, PPP password and IPsec PSK. The two secret fields are masked and are cleared immediately after submission.
- Standalone execution uses `/usr/local/libexec/xlight-vpn-helper` through `pkexec` and the narrowly scoped `org.xlight.vpn.manage` PolicyKit action. The fixed helper accepts a bounded JSON request on stdin; credentials are never placed in argv, shell command text, environment variables, or Xlight preferences. The asynchronous WM runner's bounded stdin overload writes the payload into a pipe in the child before exec and wipes that child-side buffer.
- The standalone backend uses Debian's `charon-systemd` service and the VICI protocol directly for IKEv1 PSK and transport-mode IPsec, plus `xl2tpd` and `pppd` for L2TP/PPP. It loads only the Xlight connection and a uniquely named per-session shared key, with key owners restricted to the supplied gateway identity (FQDN when provided) and resolved IPv4 address; it does not run `swanctl --load-creds` against the shared daemon. Servers that identify themselves with a different IKE identity (for example, a distinct certificate DN) are not yet configurable in this UI and will fail PSK authentication rather than receiving a wildcard secret. It requires the `strongswan.service` unit to run `charon-systemd`; an active legacy strongSwan starter is detected and rejected rather than stopped or reconfigured. The helper resolves an IPv4 gateway, snapshots and pins the existing route to that gateway before establishing the tunnel, and configures PPP to replace the default route. A successful disconnect or failed start tears down the L2TP process and IKE SA and restores the prior gateway route. If VICI cleanup itself fails, the helper keeps its root-only state and active marker so Disconnect direct can retry rather than silently discarding the credential identifiers.
- Standalone runtime files are stored under root-only `/run/xlight-vpn/` with `0600` permissions. The IKE PSK is sent over the root-only local VICI socket and is never written to a file; the PPP options file (which contains the PPP password) remains root-only in `/run` until a successful disconnect; if strongSwan cleanup fails, the helper retains it and its state for a retry. A non-secret `/run/xlight-vpn-active` marker allows the Settings UI to recover the connected/disconnect state after reopening. Runtime files disappear on reboot.
- On disconnect, the helper terminates the Xlight IKE SA and uses VICI `unload-shared` and `unload-conn` for only the unique Xlight IDs, removing that session's PSK and connection from charon's memory without clearing unrelated credentials or connections. The gateway identity scoping also prevents the temporary PSK from acting as a wildcard secret for other peers.
- The VPN connection log records active NetworkManager profile types, device states, the saved profile's service type, fallback decisions, and the standalone helper's secret-safe stages (gateway resolution, route pinning, strongSwan readiness, IKE negotiation, xl2tpd control startup, PPP authentication, and full-tunnel route verification). The helper never logs credential values. The log retains up to 256 recent entries (rather than discarding most entries after 32), and its title explicitly tells the user to right-click inside the log box to copy the complete retained log to the clipboard. The visible area is only a scrollable viewport; the copied text includes entries outside the currently visible portion. Standalone helper stdout/stderr is streamed into the log as it arrives, so a slow or stuck stage remains visible without waiting for the privileged helper to exit. Credential values must never be included.
- The direct helper verifies that a new PPP interface appears and that the system default route is installed through that PPP interface before reporting connected (full-tunnel behavior). It reports errors from the helper and does not claim a successful connection based only on launching xl2tpd. The implementation is covered by source-level Python tests; real VPN interoperability, server-specific proposals/authentication and route behavior still require manual validation against a reachable L2TP/IPsec server.
- Manual validation after installing the commit: run `sudo make install`, log out and back into the Xlight session so the PolicyKit agent is started, then open Settings → Network & Internet → VPN. Select L2TP/IPsec, enter the IPv4/hostname gateway, username, PPP password and IPsec PSK, then choose **Connect direct**. Alternatively, selecting **Connect** on a saved L2TP profile now performs a base-connection preflight and automatically uses the standalone backend when NetworkManager has no active physical base profile. Verify that a new PPP interface exists and `ip -4 route show default` includes that PPP interface. Choose **Disconnect direct** and verify that the original default route returns and the PPP interface disappears. If the helper reports an already-running `xl2tpd` daemon, it deliberately refuses to stop or share it; only stop that service after confirming no other L2TP session depends on it. If negotiation fails, capture the exact UI error and `journalctl -u strongswan.service`; do not send credentials in logs or chat.
- The Remote Desktop panel saves RDP/VNC connection profiles under `$XDG_CONFIG_HOME/xlight/remote-desktop/` (or `~/.config/xlight/remote-desktop/`) with user-only directory/file permissions. It launches RDP through Remmina and VNC through TigerVNC Viewer, falling back to Remmina when the VNC viewer is unavailable. Passwords are not written to these files; the upstream client handles credential entry/storage.
- The Makefile installs `charon-systemd`, `strongswan-swanctl`, `xl2tpd`, `ppp`, `pkexec`, `polkitd` and `lxqt-policykit` on Debian-family systems, and installs the helper plus policy file under `/usr/local/libexec` and `/usr/share/polkit-1/actions`. `xlight-session-common.sh` reuses an existing session authentication agent or starts a supported one; private D-Bus sessions start their own agent inside the private bus. Set `XLIGHT_POLKIT_AGENT_AUTOSTART=0` to disable Xlight's agent autostart. `XLIVE_SKIP_CONNECTIVITY_BOOTSTRAP=1` skips package installation for CI/container builds.


#### `network_manager.hpp`
- `network::NetworkManagerProvider` detects `nmcli`, asynchronously scans access points, connects/disconnects, and returns typed status messages. It passes SSIDs/BSSIDs as argv elements and never sends a Wi-Fi password through argv, a shell, a temporary file, or ordinary Xlight preferences.
- When built with `HAVE_DBUS`, `NetworkManagerSecretAgent` exports `org.freedesktop.NetworkManager.SecretAgent` on the system bus and registers with NetworkManager's AgentManager. It handles `GetSecrets`, `CancelGetSecrets`, `SaveSecrets`, and `DeleteSecrets`; current session secrets are keyed by connection path/setting, held only in memory, and cleared when stopped/deleted.
- The UI supplies a `SecretPrompt` callback. Its completion returns accepted/cancelled status and the secret to NetworkManager over D-Bus; the popup uses a masked InputBox and clears the prompt buffer on every exit. The provider distinguishes unavailable/no-agent/authorization/credential/IP-configuration failures when NetworkManager reports a recognizable cause; a generic supplicant failure cannot be proven to mean an incorrect password.
- Without `libdbus-1`, scanning and open-network operations may still be available, but Xlight's SecretAgent reports `Unsupported`; secured Wi-Fi must display an explicit unavailable state and must not attempt a password-bearing command-line fallback.

#### `privilege.hpp`
- `xlight::services::AuthModal` provides Xlive's native in-window sudo/su password prompt modal using `fw::InputBox` (masked password mode with reveal toggle and buffer zeroization), matching Explorer's `AuthPrompt` elevation pattern.
- `run_privileged_with_password()` executes privileged shell commands asynchronously via `sudo -S -k -p '' /bin/sh -c` (or `su` via `python3` PTY when the user is not in `sudo`/`wheel`/`admin`).
- When `AuthModal::run_privileged()` is invoked, it checks `geteuid() == 0` and `sudo -n true` first; if interactive authentication is required, it opens the in-window `AuthModal` overlay inside `SettingsView` without dismissing `SettingsApp` or `StartMenu`, keeping Settings open while authenticating and after the command resolves.
- `SettingsView` supplies the actual host X11 window to `AuthModal`; when the asynchronous authorization probe opens the prompt, the modal explicitly restores keyboard focus to that host before accepting the password.
- PolicyKit (`pkexec`, `ensure-polkit`, external session authentication agents) is not used or required by Settings / Devices & Drivers.

#### `phase_b_runtime.hpp`
- `xlight::phase_b::Runtime` is an adapter for the existing single-threaded X11/`poll()` loop. It contributes provider poll descriptors and timeout, routes chooser/RandR X events, dispatches scans/D-Bus/process readiness, and ticks preview/child lifetimes.
- The full settings/popup headers and main-loop source are not present in the supplied Stage 2 archive. Consequently this adapter is delivered as the integration boundary; the current ZIP snapshot does **not** yet call it from `xlight.cpp` or expose finished Settings pages. The missing shell integration must initialize it, supply the masked secret-prompt UI, add its poll descriptors, route events, call `tick()`, and invoke `shutdown()` before closing the X display.

The XDG FileChooser backend is provided by `xlight-files --portal` and opens the shared `ExplorerWindow` implementation in picker mode through `explorer_mgr().open_picker()`. The Settings wallpaper chooser also uses the shared Explorer picker implementation. `FileManager1` remains a separate file-manager activation API and is not used as a chooser substitute.

### Global Shortcuts
`shortcuts::manager()` supports:
- Standard modifier/key combinations.
- Modifier-only taps resolved on release when no intervening key was pressed.
- `Super_L`/`Super_R` Start Menu.
- Default keyboard-layout switching with `Alt+Right Shift`, accepted in either modifier press order. Ctrl+Shift is not a language-switch binding; previously saved Ctrl+Shift assignments in either the primary or secondary language shortcut slot are migrated to Alt+Right Shift / Super+Space.
- `XF86*` media/hardware keys.
- Extra mouse buttons.
- User-editable launcher, screenshot, lock, and custom commands.
- `Super+E` File Explorer launch, resolving the binary beside `/proc/self/exe`, then `$PATH` / local fallback.

Keyboard shortcuts are grabbed and matched by physical X11 `KeyCode`, not the active layout's printable character. Symbolic built-in defaults are resolved across all XKB groups and shift levels; when a single-layout map (such as Persian) has no Latin symbol for a letter key, standard physical XKB key names provide the QWERTY-position fallback. This keeps built-in shortcuts on the same physical keys across language layouts. Settings-recorded bindings are persisted as `KeycodeNN` triggers in `shortcuts.json`; these numeric codes belong to the active X server keyboard map, so review/rebind recorded shortcuts when moving the configuration to different keyboard hardware or a different keycode map.

The language-switch binding does not grab Ctrl while Shift is held. This preserves ordinary Ctrl+Shift application shortcuts such as text selection. Shortcut recording must call `wm().set_shortcut_recording(true)` to release conflicting root grabs.

### Popups
All WM popups extend `PopupBase` with `override_redirect=True`. Before mapping, each surface sets its EWMH `_NET_WM_WINDOW_TYPE` through `set_ewmh_window_type()`: context menus use `POPUP_MENU`, taskbar controls and the app-group list use `DROPDOWN_MENU`, tooltips use `TOOLTIP`, the taskbar uses `DOCK`, and the Alt-Tab switcher uses `DIALOG`. This is required for compositors such as Picom to apply menu/tooltip-specific rules and avoid treating these override-redirect surfaces as normal windows.

`wm().open_popup(popup, take_kbd_focus)`:
- Closes existing popup
- Raises replacement
- Grabs pointer using `OwnerEvents=False` so pointer events are routed to the popup, including outside clicks with out-of-bounds coordinates for dismissal
- Optionally assigns keyboard focus
- Routes recording and selection events as required

### Taskbar
`taskbar.hpp`, `popup_task_group.hpp`, and `popup_task_actions.hpp`:
- Each application has one taskbar entry; all managed windows with a matching application identity are members of that group. Transient/dialog windows join their owner's group (including when their `WM_CLASS` differs) and do not consume separate taskbar slots.
- A group keeps one stable left/right placement preference. First-time applications use the side with fewer items; dragging an item across the center saves the destination side and this preference takes priority over later balancing.
- Full-height app/control hit regions (`y=0`, `h=full_h`); active-indicator thickness and edge position are unchanged while icons reserve only half the indicator thickness for vertical centering.
- Dynamic icon sizing and pinned-item width. No permanent background boxes on app items; subtle hover overlay and active indicator.
- Unpinned application labels are shaped and ellipsized using PangoCairo glyph metrics, preventing byte-based truncation and missing complex-script forms.
- Tooltips measure and render with the same UTF-8/bidirectional text path.
- Left-clicking a live app entry opens its group popup, including when only one window is open. Selecting a child closes the popup and applies normal taskbar click behavior to that window: restore it when minimized, raise it when inactive, or minimize it when already focused. Outside clicks and Escape dismiss the popup.
- Right-click opens the context menu with minimize, maximize/restore, fullscreen, close, force quit, pin/unpin, and additional app options. Group context actions apply to every member; the group popup provides minimize all, maximize/restore all, fullscreen all, close all, and force quit all.
- In collapsed mode, app-group indicator bars are vertically centered within their item regions and remain hoverable/clickable.
- Icon surfaces reload when taskbar height changes; WM work-area calculations use configured collapsed height (`mini_height`) as appropriate; fullscreen handling supports automatic taskbar collapse.

### Window Management
- Reparenting frames and EWMH state
- Per-instance placement restoration
- Snap/tile and Show Desktop
- Minimize/restore/maximize/fullscreen handling
- MRU focus ordering
- `Alt+Tab` / `Alt+Shift+Tab` navigation

### In-Place Hot Reload
Triggered by `SIGUSR1`, `Super+Shift+R`, or Settings Reload.

1. Save geometry to `placements.json`
2. Save focused client, MRU, instance indices, iconic/maximized/fullscreen states, and saved rectangles to `/tmp/xlight-reload-<uid>.state`
3. Disable root event interception:

    XSelectInput(dpy, root, NoEventMask);
    XSync(dpy, False);

4. Unmanage/reparent frames, preserving mapped non-iconic clients
5. Close X display
6. Set `XLIGHT_RELOADING=1` to suppress autostart
7. Resolve current executable via `/proc/self/exe`, removing the `" (deleted)"` suffix if necessary; fall back to `argv`/`PATH`
8. Execute replacement process using `execv()` and restore state

---

## 4. Shared Framework & Rendering

### `anim.hpp`
Zero-dependency animation primitives:
- `anim::Ease`
- `anim::Animated`
- `anim::Tickable`
- `anim::Scheduler`
- `anim::reduced_motion()`, `anim::set_reduced_motion(bool)`

The scheduler controls animation ticks and `poll()` timeouts. With reduced motion enabled, `Animated::go()` snaps directly to its target and does not leave animation work queued. With it disabled, animations retain their interruptible current-value reversal behavior. The scheduler remains event-driven and sleeps when its queue is empty.

### `ui.hpp` and `theme.hpp`
Retained-mode Xlib/Cairo UI:
- `ui::Rect`, `ui::Color`, `ui::Context`, `ui::Widget`, `ui::Canvas`, `ui::load_svg_icon()`
- `ui::Context` tracks live canvases so theme invalidation can repaint them together.
- `theme::Tokens` is the semantic color/geometry model. It covers window/base/elevated/sunken/card/taskbar/popup/modal/menu/tooltip/input/overlay surfaces; primary/secondary/muted/disabled/inverse/link text; accent states; hover/pressed/selected/focus states; borders/dividers; success/warning/error/info foreground and soft backgrounds; radii, spacing/density, text scale, reduced motion, and translucency.
- `theme::ColorMode`: `Dark`, `Light`, `Automatic`, `HighContrast`.
- `theme::Palette`: `Neutral`, `Cool`, `Warm`.
- `theme::Preferences`, `theme::active_tokens()`, `theme::set_mode()`, `set_palette()`, `set_accent()`, `set_reduced_motion()`, `set_token_override()`, and live listener registration.
- `theme::contrast_text()` computes readable foreground contrast for custom accents; the resulting token is `on_accent`.
- Existing `theme::frame_bg`, `title_active`, `text_active`, `border_inactive`, `btn_*`, and `accent` names remain as mutable compatibility tokens, refreshed whenever the active theme changes.

Canvas dirty regions use Pixmap-backed rendering. A theme change also updates registered Canvas X11 background/border pixels and invalidates all registered canvases. `ui::Context::init()` loads the appearance preferences before UI construction. `Automatic` currently uses the stored `automatic_dark` choice as its resolved-mode hook; scheduled sunrise/sunset switching is reserved for a later stage.

### `framework.hpp` (`fw`)

#### `fw::Cairo`
Non-owning wrapper around `cairo_t*`.

Required for all project Cairo arc, circle, rounded-rectangle, and text operations. Visible text uses PangoCairo rather than Cairo's toy text API.

Path-safe primitives:
- `arc`, `arc_negative`, `circle`
- `fill_circle`, `stroke_circle`, `stroke_arc`
- `rounded_rect`, `fill_rounded_rect`, `stroke_rounded_rect`, `fill_stroke_rounded_rect`
- `fill_rect`, `stroke_rect`, `line`
- `begin_path`, `clear_path`, `sub_path`, `set_color`
- `show_text`, `text`, `text_centered`
- `measure_text_raw`, `text_centered_raw`, and `text_ellipsized_raw` for raw Unicode content and shaped glyph metrics

Shape construction resets paths as appropriate; shaped text rendering clears the current path afterward to prevent stray connecting lines. PangoCairo supplies script shaping, bidi ordering, and system font fallback. Window/application titles, filenames, and tooltips must use the raw (untranslated) methods; normal UI phrases use the translation dictionary. Installed font coverage still determines which glyphs can be displayed.

#### `fw::Clipboard`
X11 `CLIPBOARD`/`PRIMARY` helper with cached fallback.

- `copy(display, owner, text, also_primary)`
- `set_primary(display, owner, text)`
- `handle_selection_request(...)`
- `read_selection_property(...)`
- `cached_text()`, `cached_primary()`

Handles `TARGETS`, `UTF8_STRING`, `XA_STRING`, `TEXT`, `text/plain;charset=utf-8`, and `text/plain`.

Clipboard persistence uses asynchronous double-fork execution of `xclip`/`xsel` when available.

#### `fw::InputBox`
Mandatory shared UTF-8 single-line text input.

Features:
- Configurable rectangle, placeholder, font, radius, padding, validation state, and custom colors
- Dynamic semantic theme binding by default; `set_custom_colors()` opts into explicit overrides
- `on_change`, `on_submit`, `on_redraw`, and optional `on_reveal_toggle`
- Click placement, drag selection, double-click word, triple-click all, Shift+navigation, Ctrl+navigation/deletion
- Editable, disabled, and read-only modes; normal/warning/error validation borders
- Password mode with one bullet per UTF-8 code point; caret, selection, click placement, and horizontal-scroll geometry use masked glyph widths
- Optional reveal-eye toggle. Copy, Cut, Ctrl+Insert, and PRIMARY-selection publication are blocked while password mode is enabled; Paste and editing remain available
- `zeroize_buffer()` / `clear()` overwrite live bytes; destructor also zeroizes the buffer. This is best-effort within the widget's current `std::string` storage and cannot erase copies retained by callers, allocators, the X server, or external clipboard providers.
- Ctrl+C/X/V, Ctrl+Insert, Shift+Insert/Delete for ordinary fields
- Primary selection and middle-click paste for ordinary fields
- Horizontal scrolling through mouse buttons 4–7
- `draw(cairo_t*)`
- `handle_xevent(Display*, Window, XEvent&)` for pointer, keyboard, drag/release, and X11 selection events
- On Button1/Button2 activation, explicitly call `XSetInputFocus()` for the owning client window before treating the control as focused; the widget's internal focus flag alone does not redirect X11 `KeyPress` events.

Compatibility contract used by current consumers:
- `set_validation(fw::InputValidation::{Normal, Warning, Error})` controls the visual validation state.
- `clear(bool notify = true)` clears the value and optionally emits the normal change notification; callers that reset a field as part of popup teardown should use `clear(false)`.
- `set_password_mode(bool)` enables/disables masked rendering and secure-field clipboard restrictions.
- `enable_reveal_toggle(bool)` enables the eye control; reveal-state changes are reported through `on_reveal_toggle`.
- These methods are shared framework APIs, not popup-specific helpers. Keep their declarations and behavior in sync with Settings, language search, Start Menu search, and Wi-Fi password prompt call sites.

### `widgets.hpp`
Reusable widgets:
- `ui::IconButton`
- `ui::Label`
- `ui::AnalogClock`

Use `fw::Cairo` for drawing.

### `widgets_controls.hpp`
Shared reusable retained-mode controls in `ui::controls`:
- `SectionHeader`, `SettingsRow`
- `ToggleSwitch` (animated, keyboard-operable, reduced-motion aware)
- `Slider` (pointer/keyboard/wheel input, immediate preview, scheduler-based debounced apply)
- `SegmentedControl` and `DropdownListPicker` (keyboard navigation; optional `fw::InputBox` filter)
- `Checkbox`, `RadioButton`, and `RadioGroup`
- `ActionDeviceRow` with semantic status badge and action slots
- `StateView` for Loading, Discovering, Empty, Unsupported, Service Unavailable/Stopped, Permission Required, Authentication Canceled, Invalid Input, Operation Failed, and Recovery Countdown states
- `tooltip_rect()`, `clamp_to_monitor()`, and `ModalLayout` helpers

All labels use `fw::Cairo::text*` localization. State views expose retry/revert/detail hooks; feature-specific backends remain outside this shared control library.

### `sys_utils.hpp`
Shared utilities:
- `_NET_WM_ICON` extraction and high-quality area-averaging scaling
- Integer-aligned application icon drawing
- `WM_CLASS` lookup
- `.desktop` application scanning
- Minimal JSON parser/escaper including numeric `JsonVal::Num` and `as_int()`
- `rounded_rect()` delegation to `fw::Cairo`
- No text-entry widget is defined here; all single-line editable fields use `fw::InputBox`

---

## 5. Modules & File Ownership

### WM & Shared Core

| File | Responsibility |
|---|---|
| `xlight.cpp` | WM, startup, EWMH, event loop, window states, layout, placements, reload |
| `wm_types.hpp` | `Frame`, `instance_idx`, `PopupBase`, `AsyncRunner`, `WmApi` |
| `shortcuts.hpp` | Global shortcut registry, grabs, actions, persistence |
| `alt_tab.hpp` | MRU Alt+Tab switcher |
| `taskbar.hpp` | App-group task items, persistent left/right placement, collapsed mode, indicators, popup/context orchestration |
| `popup_task_item.hpp` | App-specific launch/pinning and legacy item options |
| `popup_task_group.hpp` | Application-group popup, child-window selection, group actions, outside-click dismissal |
| `popup_task_actions.hpp` | Per-app/group context menu: minimize, maximize, fullscreen, close, force quit, pin/unpin |
| `start_menu.hpp` | Searchable installed applications, Settings host |
| `settings_ui.hpp` | Appearance, taskbar/time/region/language, shortcuts/devices, Network & Internet (VPN) and Remote Desktop navigation; cross-distribution locale/timezone application |
| `settings_connectivity.hpp` | NetworkManager VPN profile operations (L2TP/IPsec, IKEv2/strongSwan, OpenConnect, OpenVPN/WireGuard import) and private Remmina/TigerVNC remote desktop profiles |
| `settings_shortcuts.hpp` | Shortcut editor and recording |
| `settings_drivers.hpp` | Device scanning, driver/packages/updates/actions |
| `settings_graphics.hpp` | Graphics & GPU Settings page: default app GPU policy, per-app overrides, session probes |
| `gpu_launcher.hpp` | Shared header-only desktop/app GPU launch resolver and process-wide async cache |
| `xlight_gpu_launch.cpp` | Standalone per-process GPU launch wrapper (`--explain`, `--gpu`, `xdg-open` handler resolution) |
| `popup_volume.hpp` | Volume and mute via `wpctl`/`pactl`/`amixer`; selects the available control backend for the OS audio stack |
| `popup_lang.hpp` | Keyboard layout switcher/picker via `setxkbmap`; search uses `fw::InputBox` |
| `popup_network.hpp` | Independent wired and Wi-Fi provider detection; manager-native link toggles, Wi-Fi scan/connect paths, and masked NetworkManager SecretAgent prompt |
| `popup_bluetooth.hpp` | Bluetooth scan, pairing and connections through BlueZ `bluetoothctl` |
| `theme.hpp` | Runtime semantic theme tokens, palette/mode resolution, validation, listeners, persistence; invalidates all registered canvases on change |
| `widgets_controls.hpp` | Shared themed controls and capability/async state presentations |
| `language.hpp` | SQLite translation service (API/namespace documented in `LANGUAGES.md`) |
| `language_seed.sql` | Initial locale/translation definitions |
| `languages.sqlite3` | Generated language database |
| `LANGUAGES.md` | Localization schema, API contract, and editing workflow |

### Appearance Settings
`Start Menu → Settings → Appearance` is the user-facing interface to the runtime theme engine:
- Theme modes: Dark, Light, Automatic, and High Contrast
- Palettes: Neutral, Cool, and Warm
- Accent color: five presets, a custom `#RRGGBB` value, and palette-default reset
- Automatic mode: select the currently preferred Dark/Light variant; a clock-driven day/night scheduler is still a later-stage feature
- Accessibility: reduced-motion toggle
- Theme changes are saved through `theme.hpp` to `~/.config/xlight/appearance.json` and repaint all registered `ui::Canvas` instances

The taskbar consumes `theme::active_tokens()` at draw time. The shared `theme::notify_changed()` canvas invalidation path refreshes the taskbar, Start Menu, Settings and open taskbar tooltips without restarting Xlight. Run `apply_taskbar_theme.py /path/to/taskbar.hpp` once to migrate remaining taskbar hard-coded dark colors; the script creates a `.before-theme.bak` backup and is idempotent.

### Devices & Drivers
settings_drivers.hpp implements DevicesPanel:
- Asynchronous PCI scanning via lspci -vmm -nn -k
- USB discovery via /sys/bus/usb/devices/*
- System & GPU performance component detection (SYS entries): checks CPU microcode, linux-firmware, thermald, Intel VA-API drivers, Mesa VA-API/VDPAU/DRI, vainfo, gstreamer1.0-vaapi, and switcheroo-control on multi-GPU systems
- Kernel driver analysis via modinfo
- Package ownership via dpkg-query/pacman/rpm
- Recommended drivers via ubuntu-drivers
- Update checks via apt/pacman/dnf/zypper
- All/Issues/PCI/USB/Components filters and fw::InputBox search
- Scan, Check Updates, Install/Update/Load, Install Missing, Update All
- Animated busy indicator
- Privileged actions through Xlive's native AuthModal elevation boundary and asynchronous execution

**Graphics management (`graphics_manager.hpp`, `gpu_launcher.hpp`, `xlight_gpu_launch.cpp`, `settings_graphics.hpp`):**
- PCI GPU inventory is read from `/sys/bus/pci/devices` (including `boot_vga`); DRM card/render nodes and connected connectors are correlated through `/sys/class/drm` by PCI address.
- `GpuRole` (`Integrated` / `Discrete` / `Unknown`) uses explicit `switcheroo-control` `Discrete:` flags when reported (older `switcherooctl` releases omit it). Without that flag, only PCI class `0302*` 3D controllers and NVIDIA PCIe drivers are conservatively marked `Discrete`; Intel/AMD same-vendor pairs stay `Unknown` rather than guessing.
- `parse_switcherooctl_list_output()` preserves an allowlisted `env_vars` map (OpenGL + Vulkan selection keys only; unsafe keys such as `LD_PRELOAD`/`PATH` are rejected).
- Connected display ownership is recorded separately from the active GLX renderer; it is never used to infer the default rendering GPU.
- Per-app offload is advertised only when at least two GPUs have bound drivers and accessible character-device DRM render nodes. Unknown driver bindings are not guessed to be Mesa from PCI vendor IDs.
- Effective GPU routing precedence (global policy propagates to `~/.config/environment.d/90-xlight-gcm.conf`, `dbus-update-activation-environment --systemd`, `systemctl --user`, and every Xlight launch path; `Xorg` and `picom` remain isolated on the primary display GPU):
  1. Explicit per-app override in `gpu-preferences.conf` (including explicit pinned `system_default` entries, which actively `unsetenv` any inherited GCM GPU variables so an app stays on the default GPU even under a non-default global policy or `.desktop` hint).
  2. `.desktop` `PrefersNonDefaultGPU=true` / `X-KDE-RunOnDiscreteGpu=true`, resolved only to an unambiguous `Discrete` GPU (if that GPU is already default, no offload vars are injected — avoiding desktop-tower inversion).
  3. Global session `DefaultGpuPolicy` (`SystemDefault`, `PowerSaving`, `HighPerformance`, or `SpecificGpu` PCI address), exported as flat `KEY=VALUE` pairs (Mesa `DRI_PRIME=pci-...` without trailing `!` so GLX/EGL X11 stay reliable on Mesa 25.x; strict Vulkan restriction uses `MESA_VK_DEVICE_SELECT=<vendor>:<device>!`; `LIBVA_DRIVER_NAME` is intentionally left untouched to avoid breaking codecs when a secondary driver lacks profiles).
  4. Safe fallback to `SystemDefault` (unsetting GCM-managed GPU variables and removing `90-xlight-gcm.conf`).
- Desktop-entry matching in `gpu_launcher.hpp` resolves direct basenames, canonical symlinks/`PATH` aliases, small `#!` wrapper-script `exec` targets (e.g., `/usr/bin/*` wrappers pointing at `/opt/*` binaries), desktop-file stems, and `WM_CLASS` hints generically without per-app hardcoding.
- Every Xlight launch path routes through this shared policy: `start_menu.hpp` (using `build_effective_launch_plan()` with generation-guarded cached `switcherooctl` state and `env -u` clearing), `taskbar.hpp` pinned launches, `shortcuts.hpp` (`LaunchBrowser`, `LaunchTerminal`, `LaunchCalculator`, `CustomCommand`), and `explorer_ops.hpp` (`open_with_command`, `open_default`, `open_terminal_in`). The standalone `xlight-gpu-launch` CLI adds `--sync-session` and `--print-session-env`, wraps commands, and resolves `xdg-open` URL/file targets to their default `.desktop` handler in the child process without blocking Xlight's X11 loop.
- **Settings → Graphics & GPU** (`settings_graphics.hpp`) displays detected GPUs, roles, session probe states, the global session GPU policy (immediately syncing `environment.d` + D-Bus/systemd on change), and all per-app overrides with Cycle/Reset controls and single-instance restart warnings.
- `xlight-session-common.sh` invokes `xlight-gpu-launch --sync-session` at login and `xlight.cpp` re-syncs after async `switcheroo` cache warm (without calling `setenv("DRI_PRIME", ...)` on the WM process itself). When `gpu-preferences.conf` has no explicit `default_policy=` yet, `ensure_auto_gpu_preferences()` automatically selects `high_performance` on multi-GPU hosts with an unambiguous, offload-capable discrete GPU (leaving single-GPU/ambiguous/unsupported-legacy hosts un-persisted at `system_default`), while explicit choices including `default_policy=system_default` are always persisted and respected.
- `settings_drivers.hpp` selects Intel VA-API (`i965` vs `iHD`) dynamically from installed packages and bounded `vainfo` output without a hardcoded PCI device-ID list.
- Active-session GLX, Vulkan, VA-API, and `switcherooctl` checks run asynchronously through `wm().async` with explicit `__XL_EXIT__` status markers (`127` tool missing, `125` timeout utility missing / inconclusive, `124`/`137` timeout). GLX hardware validation requires explicit `direct rendering: Yes`.
- Preferences live in `$XDG_CONFIG_HOME/xlight/gpu-preferences.conf` (or `~/.config/xlight/gpu-preferences.conf`) with mode `0600`, no-follow owner-checked reads, and atomic replacement; managed session defaults live in `$XDG_CONFIG_HOME/environment.d/90-xlight-gcm.conf` with the same `0600` atomic/symlink-safe handling.
- Picom status inspects the current user's/display's running `picom` process separately from application rendering. Both `Makefile` and `xlight-session`/`xlight-session-dev` reuse `scripts/select-picom-backend.sh` (so sessions started after a headless/TTY build still re-evaluate active-display GLX vs. `xrender` safely at login).
- No driver installation, module switching, or ACL/group mutation is performed.
- `make graphics-status` is read-only; `make test-graphics` runs the hardware-independent C++ and Python GPU regression tests.
### Native File Explorer

**Binary:** `xlight-files`

Architecture:
- Standalone X11 application with its own event loop
- Single instance per user/display using UNIX socket: `/tmp/xlight-files-<uid>-<disp>.sock`
- New file-manager open requests route into tabs of the existing Explorer window
- D-Bus `org.freedesktop.FileManager1` implements `ShowFolders`, `ShowItems`, and `ShowItemProperties`
- `--dbus-service` supports FileManager1 D-Bus activation
- `--portal` starts the XDG FileChooser backend service and serves chooser requests through `explorer_mgr().open_picker()`; the portal process routes X events and directory-scan poll descriptors to the active Explorer picker window
- Integrates with `xdg-open`, Start Menu, and `Super+E`; chooser integration is configured separately from the directory MIME association
- Existing Explorer is raised using `_NET_ACTIVE_WINDOW`
- `WM_CLASS` is `Files`, not `xlight`
- `xlight-files.desktop` registers `MimeType=inode/directory;` and `StartupWMClass=Files`


#### XDG FileChooser portal integration

The intended system integration is based on the XDG FileChooser portal, not on replacing GTK libraries or intercepting FileManager1:

- `/usr/share/xdg-desktop-portal/portals/xlight.portal` advertises `org.freedesktop.impl.portal.FileChooser`.
- `/usr/share/dbus-1/services/org.freedesktop.impl.portal.desktop.xlight.service` activates `/usr/local/bin/xlight-files --portal`.
- `/usr/share/xdg-desktop-portal/xlight-portals.conf` selects `xlight` for `org.freedesktop.impl.portal.FileChooser` with `gtk` as fallback: `org.freedesktop.impl.portal.FileChooser=xlight;gtk;`.
- For a native Firefox/Firefox ESR installation, `make install` merges `widget.use-xdg-desktop-portal.file-picker=1` as a user-overridable default into `/etc/firefox/policies/policies.json`. The configurator preserves unrelated policies, backs up an existing file, and does not override an already-explicit value for that preference.
- The current GitHub launchers (`xlight-session` and `xlight-session-dev`) source `xlight-session-common.sh`, which exports `XDG_CURRENT_DESKTOP=xlight`, sets `GTK_USE_PORTAL=1`, and exports the built GTK3 bridge through `GTK3_MODULES` when the module is present. It imports the same environment into D-Bus/systemd activation and clears stale `GIO_USE_PORTALS` overrides. The launchers start the WM directly when no session bus is present; a private `dbus-run-session` is opt-in via `XLIGHT_PRIVATE_DBUS=1` and must not be required for core WM startup. Session logging is best-effort: an absent, root-owned, or unwritable `$XDG_STATE_HOME/xlight/session.log` must never prevent Xlight from starting. The dev launcher treats source-tree portal registration as optional and continues with a warning if the user's data directory cannot be updated. The Qt portal platform theme is also opt-in via `XLIGHT_QT_PORTAL_THEME=1`; the launcher does not restart the portal daemon on every login unless `XLIGHT_RESTART_PORTAL_ON_LOGIN=1` is explicitly set. The 2026-12-26 live-system diagnostic showed an older installed launcher still running with these portal variables unset; reinstall the current launcher and restart the whole X session to pick up the corrected environment.
- The portal frontend (`xdg-desktop-portal`) and GTK fallback backend (`xdg-desktop-portal-gtk`) have been observed running. The Xlight backend is D-Bus activated as `/usr/local/bin/xlight-files --portal`; it does not require a separately named `xdg-desktop-portal-xlight.service` systemd unit.
- At the time of the 2026-12-26 diagnostic, `GTK3_MODULES` was unset and no GTK3 compatibility module was confirmed loaded. The current `main` branch now contains the GTK3 module, build target, and session integration; the separately generated `xlight-gtk3-portal-repair-bundle.zip` and patch remain unapplied and should not be layered over the repository.
- `GTK_USE_PORTAL=1` can enable portal use for GTK 3 APIs that support portal selection (notably `GtkFileChooserNative`), but it does not by itself convert every legacy `GtkFileChooserDialog` into a portal request. A GTK3 module bridge is a separate, optional compatibility approach and remains unverified.
- Observed routing is application-dependent. Chrome and Geany were initially reported working, but Geany subsequently stopped using the Xlight picker when launched from the older session environment; Ctrl+O and Ctrl+S then generated no `org.freedesktop.portal.FileChooser` method call. Firefox was also reported not working. The installer now configures the native Firefox portal preference as a system-wide default; Flatpak Firefox is outside this host policy. A successful D-Bus `NameHasOwner` check proves that a bus name is owned, not that a particular application sends requests to it or that every request completes successfully.
- The Xlight portal backend in `xlight_files.cpp` uses the shared `ExplorerWindow` picker mode, with Open/Save/SaveFiles/SelectFolder request mapping and a queued-request lifecycle. Keep the handout aligned with the actual D-Bus adapter and `PickerRequest` implementation.

For `xinit` development from a checkout, invoke the launcher by path, e.g. `startx "$PWD/xlight-session-dev"`; it resolves its own source directory even when launched by a bare command through `PATH`. To test the binary without session setup, use `startx "$PWD/xlight"`. After installation, use `startx /usr/local/bin/xlight-session`. Debian `startx` forwards its client command to `xinit`; use `./...` or an absolute path rather than a bare `startx xlight` / `startx xlight-session-dev` command. The shared session launcher starts Picom before Xlight, unless `XLIGHT_PICOM_AUTOSTART=0` is set. The installed session entry is `/usr/local/bin/xlight-session`. FileManager1 and `inode/directory` MIME association are separate APIs and do not intercept app-owned Open/Save dialogs. Portal-aware applications can use the Xlight backend; applications that create in-process toolkit dialogs may bypass the portal unless their toolkit/API configuration or a tested compatibility bridge redirects them.

#### Explorer Files

| File | Responsibility |
|---|---|
| `xlight_files.cpp` | Explorer process, socket, D-Bus and event loop |
| `xlight-files.desktop` | Desktop/MIME integration |
| `explorer_types.hpp` | Models, views, sorting, preferences, mounts, directory reading |
| `explorer_ops.hpp` | Clipboard, file actions, trash, archives, thumbnails, privileged operations and async orchestration |
| `explorer_dnd.hpp` | XDND v5 source/target |
| `popup_explorer_ctx.hpp` | Context menu and multi-level submenus |
| `popup_explorer_props.hpp` | Properties dialog and permission controls |
| `file_explorer.hpp` | Tabs, navigation, views, selection, drag/drop, modals, input, vector iconography and drive-capacity display |

#### Explorer Features
- Multiple tabs; drag-to-reorder and `Ctrl+Shift+T` reopen
- Clickable breadcrumbs; editable `fw::InputBox` path bar via `Ctrl+L`/`F4`
- `fw::InputBox` live filter via `Ctrl+F`
- List/Grid/Thumbnails/Compact views
- Per-directory saved sorting, icon size, hidden files, folders-first, and view mode
- Collapsible sidebar with places, pinned folders, mounts, Trash
- Toolbar, sidebar, picker dropdown, and sort-direction controls use consistent Cairo-drawn vector icons rather than text glyphs; disabled navigation icons are visibly muted
- Drive rows show used/total capacity as text (for example, `13 GB / 100 GB`) alongside the proportional usage bar, with taller rows to keep the label legible
- Marquee multi-selection including List-view right gutter
- Internal/external file drag-and-drop onto folders, sidebar, Trash, tabs, and applications
- Context menus with Open With, 7-Zip, View, Sort By, shortcut hints, checkmarks, and keyboard navigation
- New File/Folder, Rename, Copy/Move/Duplicate, Delete/Trash
- Archive browsing and 7z compression/extraction/testing/listing
- Image/video/SVG thumbnail caching in memory and `~/.cache/xlight/thumbs`
- Properties dialog with location, Copy Path, ownership, timestamps, symlink target, async folder size, and `rwxrwxrwx` permission pills

#### Explorer Permissions & Elevation
`ExplorerOps` provides:
- `current_username()`
- `user_in_sudo_group()`
- `is_perm_error()`
- `detect_sudo_access()`
- `build_list_dir_cmd()`
- `parse_privileged_dir_listing()`
- `on_perm_denied`
- `run_privileged_raw()`
- `run_privileged()`

Permission failures trigger an adaptive `AuthPrompt`:
- With detected sudo access: password-only prompt for current user, using `sudo -S`
- Otherwise: `su` elevation as `root` internally (with account/password handling as implemented)
- Handles protected directory browsing and permission failures during create/rename/delete/copy/move/archive operations
- Privileged command output captures stderr (`2>&1`)
- Detection uses POSIX groups and asynchronous `sudo -n -v/-l`
- Protected directory navigation uses `open_privileged_dir()`

#### XDND v5
`ExplorerDnd` supports:
- Source and target
- Multi-file selection
- XDND cursor/status feedback
- `text/uri-list`
- `x-special/gnome-copied-files`

Do not advertise `UTF8_STRING` or `text/plain` in XDND file drag negotiations; these can cause applications to interpret drops as text rather than files.

### Standalone UI Popups
- `popup_volume.hpp`: audio
- `popup_lang.hpp`: keyboard layouts
- `popup_network.hpp`: networking
- `popup_bluetooth.hpp`: Bluetooth
- `popup_task_item.hpp`: app-specific controls
- `popup_explorer_ctx.hpp`: Explorer context menu
- `popup_explorer_props.hpp`: Explorer properties dialog

#### Live Network & Bluetooth Status
- The shared `AsyncRunner` supports an optional incremental output callback (`on_chunk`) in addition to its completion callback. Existing two-argument callers retain their original behavior.
- Network popup status distinguishes active wired/Wi-Fi connections from an idle or refreshing state. Provider output is parsed as it arrives so interface state can appear before Wi-Fi discovery finishes.
- NetworkManager and iwd Wi-Fi scans request a scan, then emit repeated result snapshots during an eight-second discovery window. The popup re-parses accumulated output and refreshes the visible list as each snapshot arrives; repeated SSIDs are merged by the existing parser.
- Bluetooth discovery consumes `bluetoothctl scan` output incrementally and appends newly reported devices immediately. A final refresh fills in paired state, aliases, device type/vendor metadata and connection state.
- Bluetooth header shows powered/discovering/off state and the current connected-device count. Each paired-device row explicitly labels Connected or Paired · Disconnected and retains its connect/disconnect action; newly discovered devices appear in Available Devices.
- This is asynchronous UI streaming, not a guarantee that every adapter/provider emits discovery events continuously. Runtime behavior still depends on BlueZ, NetworkManager/iwd, driver/firmware and provider output behavior. Validate on a real Bluetooth adapter and both NetworkManager and iwd Wi-Fi setups.

---

## 6. Localization

### Architecture
`language.hpp` implements shared SQLite-backed UI localization (see `LANGUAGES.md` for exact C++ namespace/API and both-binary initialization).

`languages.sqlite3` contains:
- `languages`: configured locales
- `language_data`: locale-specific translations indexed by language code and exact source phrase
- `app_settings`: persisted application preferences, including selected locale

### Runtime
- Load the selected locale before constructing UI components
- Preload its translation dictionary
- Resolve normal UI phrases through the dictionary
- Render visible UTF-8 through PangoCairo, including Persian/Arabic joining and bidi text
- Keep dynamic titles, filenames, and tooltip text raw and untranslated
- Font fallback uses installed Pango/Fontconfig fonts; add script-specific fonts when the host lacks glyph coverage
- Missing translations fall back to `en_US`
- Preserve untranslated raw text where appropriate, including typed input and dynamic window titles
- All locales share the `language_data` table

### Settings Integration
Settings → Time, Region & Language → Language:
- Lists available database locales
- Persists language selection
- Reloads Xlight so UI canvases are recreated in the selected language

### Build Integration
- `make` ensures SQLite dependencies
- Both UI binaries link SQLite
- Seed database is generated from `language_seed.sql`
- On first launch, copy the generated database to the user's Xlight configuration directory

See `LANGUAGES.md` for schema and locale addition procedures.

**Important distinction:** Keyboard layout selection (`popup_lang.hpp`) and application UI locale selection (`language.hpp`) are separate systems.

### Time, Region & Language Settings
- The sidebar entry is named **Time, Region & Language** and opens the shared time/region/language settings page.
- Read the effective timezone from the `/etc/localtime` zoneinfo symlink first; use `/etc/timezone` only as a fallback because it can be stale.
- Ensure `tzdata` exists on minimal Ubuntu images; offer a fallback timezone list when `zone.tab` is absent; prefer `timedatectl set-timezone`, then update `/etc/localtime` and `/etc/timezone` through the root-authorized fallback. Verify `/etc/localtime` matches the requested zone before reporting success, and call `tzset()` so Xlive refreshes its own timezone immediately.
- Read the system `LANG` from both Debian/Ubuntu `/etc/default/locale` and systemd-style `/etc/locale.conf`.
- Canonicalize locale aliases such as `en_US.utf8` to `en_US.UTF-8`, and verify the generated locale appears in `locale -a`. On minimal Ubuntu images, install the `locales` package when `locale-gen` is absent. Enable the selected UTF-8 locale in `/etc/locale.gen` and run `locale-gen`, then persist it with `update-locale`. Verify the persisted `LANG` before reporting success; session-wide locale changes take effect after signing out and back in. On other systemd distributions, use `localectl set-locale`; retain a file-based fallback only when neither tool exists. When both locale configuration files exist, display the value from the most recently modified file.
- All privileged changes continue through the native Xlive authentication modal. Command failures must remain visible in the settings status rather than being reported as successful.

---

## 7. Critical Development Rules & Gotchas

1. **X11 macro collision:** Never use `None` as an enum member or identifier in headers included after Xlib.
2. **X11 icon data:** `_NET_WM_ICON` with Xlib format 32 returns `unsigned long*`, not `uint32_t*`. On 64-bit systems, elements occupy 8 bytes. Cairo ARGB32 requires premultiplied pixels.
3. **Async operations:** Never run blocking external tools on the UI thread. The shared `AsyncRunner` type is documented in `wm_types.hpp`; the WM invokes `wm().async.run(...)`. Explorer async file operations are documented in `explorer_ops.hpp`. Its precise runner instance/ownership and whether it directly reuses `AsyncRunner` require verification against the C++ source.
4. **Input controls:** All single-line editable UI fields use `fw::InputBox`, including keyboard, pointer, drag/release, and X11 selection-event forwarding. `sysutil::SearchBox` is removed. Password mode must block Copy/Cut/PRIMARY selection and clear sensitive buffers on cancel/close/destruction.
5. **Cairo/Pango text and path hygiene:** Use `fw::Cairo` for all visible text and drawing primitives. PangoCairo is the supported renderer for Unicode; do not add direct `cairo_show_text()`, `cairo_text_extents()`, or byte-based UTF-8 truncation for UI labels.
6. **Reload/shutdown:** Disable root input selection and synchronize X before reparenting clients back to root.
7. **WM_CLASS:** Any standalone X11 app meant to be reparented by `xlight` (including `xlight-files`, which uses `Files`) must pass `is_xlight_internal_window()` without `"xlight"` or `"xlive"` in `WM_CLASS`.
8. **XDND negotiation:** Advertise only supported file MIME target atoms; avoid text targets for file drag.
9. **Shortcut recording:** Call `wm().set_shortcut_recording(true)` to release root grabs while recording shortcuts.
10. **Translation:** Localize normal UI strings through `language.hpp`; do not translate arbitrary user content or window titles.
11. **Taskbar sizing:** Use configured `full_height`/`mini_height` rather than assuming fixed dimensions. Recalculate layout, hit regions, icons, and work area when heights change.
12. **Explorer privileges:** Use existing detection, authorization, and asynchronous execution paths; handle protected directory navigation as well as modifying operations.
13. **File boundaries:** Preserve modular ownership. Modify feature-specific headers rather than distributing unrelated logic across modules.
14. **Theme and motion:** Use semantic `theme::active_tokens()` for new controls. Runtime theme changes must invalidate registered canvases. Long-lived components must not copy active theme colors at construction unless the override is intentionally custom. All animations must respect `anim::reduced_motion()` and never introduce busy polling.
15. **Handout maintenance:** Amend relevant main sections when behavior changes and append a changelog entry. Avoid retaining contradictory historical descriptions.

---

## 8. Handout Changelog

Historical changes are incorporated into the main sections. This log retains concise traceability and key files.

| Update | Key Files | Changes |
|---|---|---|
| #1 | `popup_task_item.hpp`, `taskbar.hpp`, `Makefile` | Taskbar item context menus and PID resolution |
| #2 | `framework.hpp`, `popup_task_item.hpp` | Shared framework and InputBox |
| #3 | `popup_task_item.hpp`, `taskbar.hpp` | Custom command pinning |
| #4 | `sys_utils.hpp`, `taskbar.hpp` | High-quality, integer-aligned taskbar icon scaling |
| #5 | `picom.conf`, `Makefile` | Picom animations and version guards |
| #6 | `settings_ui.hpp`, `start_menu.hpp`, `taskbar.hpp` | Settings positioning and animated Time & Region controls |
| #7 | `wm_types.hpp`, `settings_ui.hpp`, `xlight.cpp` | Hot reload and per-instance window placement memory |
| #8 | `framework.hpp`, `ui.hpp`, `widgets.hpp`, `sys_utils.hpp`, popups | Unified `fw::Cairo` and path safety |
| #9 | `shortcuts.hpp`, `settings_shortcuts.hpp`, `settings_ui.hpp`, `xlight.cpp` | Global shortcuts, media/mouse input, shortcut settings |
| #10 | `explorer_*.hpp`, `popup_explorer_ctx.hpp`, `file_explorer.hpp` | Native tabbed Explorer, directory views, context menus, 7-Zip |
| #11 | `xlight_files.cpp`, `xlight-files.desktop`, `shortcuts.hpp`, `xlight.cpp` | Standalone Explorer executable and desktop integration |
| #12 | `xlight_files.cpp`, `xlight-files.desktop`, `file_explorer.hpp` | Single-instance tabs, default file-handler and FileManager1 integration |
| #13 | `popup_explorer_props.hpp`, `popup_explorer_ctx.hpp`, `xlight_files.cpp` | Properties dialog, crisp context menus, D-Bus activation/dependencies |
| #14 | `explorer_dnd.hpp`, `file_explorer.hpp`, `xlight_files.cpp` | XDND file-only negotiation and multi-file drag handling |
| #15 | `settings_drivers.hpp`, `settings_ui.hpp`, `Makefile` | Devices & Drivers settings panel |
| #16 | `explorer_ops.hpp`, `file_explorer.hpp` | Explorer privileged browsing, adaptive auth, prefix-free patch rules, fixed duplicate `duplicate_items()` call |
| #17 | `taskbar.hpp`, `settings_ui.hpp`, `start_menu.hpp`, `sys_utils.hpp`, `xlight.cpp` | Full-height taskbar items, collapsed-mode app bars, configurable heights |
| #18 | `language.hpp`, `language_seed.sql`, `languages.sqlite3`, `settings_ui.hpp`, `framework.hpp`, `Makefile` | SQLite-backed UI translations, locale selector, database build integration |
| #19 | `theme.hpp`, `ui.hpp`, `anim.hpp`, `framework.hpp`, `widgets_controls.hpp`, `sys_utils.hpp`, `popup_lang.hpp`, `popup_network.hpp`, `start_menu.hpp`, `Makefile` | Runtime semantic appearance engine and `appearance.json` persistence; reduced-motion support; dynamic/theme-aware `fw::InputBox` with password masking, reveal, validation and zeroization; migrated all legacy SearchBox users and masked Wi-Fi secrets; added shared controls/state views |
| #20 | `settings_ui.hpp`, `start_menu.hpp`, `taskbar.hpp`, `apply_taskbar_theme.py`, `handout.md` | Added Settings → Appearance page with live mode/palette/accent/accessibility controls; migrated Start Menu surfaces and taskbar controls, indicators, hover states and tooltips to semantic theme tokens; taskbar canvas repaints on runtime changes |
| #21 | `service_process.hpp`, `file_dialog.hpp`, `display_manager.hpp`, `network_manager.hpp`, `polkit_agent.hpp`, `phase_b_runtime.hpp`, `Makefile`, `ui.hpp`, `theme.hpp`, `handout.md` | Added Phase B provider layer: standalone native chooser, RandR preview/rollback and brightness capability reporting, NetworkManager SecretAgent, polkit external-agent handoff, poll-loop adapter and optional dependency detection; resolved Stage 1 theme/Canvas compatibility prerequisite |
| #22 | `framework.hpp`, `settings_ui_theme_api_fix.txt`, `handout.md` | Fixed Stage 1/Stage 2 theme API visibility by including `theme.hpp` after `ui.hpp` in the shared framework; documented the stale singular `active_token()` call in `settings_ui.hpp` and supplied its exact one-line correction. |
| #23 | `framework.hpp`, `handout.md` | Restored the full shared `fw::InputBox` API required by Settings, language search, Start Menu search and Wi-Fi password prompts: `InputValidation` states and `set_validation()`, notifying/silent `clear()`, password masking and reveal toggle callback, UTF-8-aware masked geometry, dynamic semantic theme colors/text scaling, enabled/read-only modes, password-safe copy/cut/PRIMARY handling, and best-effort zeroization on clear/destruction and secure deletion. |
| #24 | `framework.hpp`, `handout.md` | Follow-up compatibility repair based on the Debian `make` diagnostics: explicitly records the `InputBox` public API consumed by `settings_ui.hpp`, `popup_lang.hpp`, `popup_network.hpp`, and `start_menu.hpp` (`set_validation`, `clear(bool)`, `set_password_mode`, and `enable_reveal_toggle`). Documents the validation-state and password-field behavior as a shared framework contract. The replacement header passed a C++17 syntax-only check with local interface stubs; a full Xlight build and runtime password/selection behavior remain to be verified on the target Debian installation. |
| #25 | `file_dialog.hpp`, `xlight_files.cpp`, `portal/*.portal`, `portal/*.service`, `portal/*portals.conf`, `xlight-session`, `scripts/build-and-install-file-portal.sh`, `handout.md` | Refined NativeFileDialog into an Explorer-style themed chooser; routed XDG FileChooser Open/Save/SaveFiles requests through it from `xlight-files --portal`; added FileChooser v3 reporting, async scan/event dispatch, D-Bus activation metadata, per-Xlight portal selection, and a session wrapper to expose the desktop identity and activation environment. FileManager1 remains separate. Full source-tree build and runtime browser routing still require verification on Debian. |

| #26 (proposed; not verified as applied) | `xlight_gtk_picker.c`, `xlight-session`, `xlight-session-dev`, `xlight-session-common.sh`, `xlight.cpp`, `Makefile`, `FILE_PICKER_INTEGRATION.md`, `handout.md` | A proposed GTK3 compatibility design was prepared to route legacy `GtkFileChooserDialog` requests through the XDG FileChooser portal and to enable GTK portal support where applicable. The proposed bridge, launcher changes, and module loading have not been confirmed in the current checkout or installed session. Do not treat this proposal as implemented; GTK3 module compilation, compatibility, and live portal round trips remain unverified. |

| #27 | `handout.md`, installed portal/session configuration (diagnostic record) | Corrected the picker integration status after live Debian testing. Confirmed source and installed `xlight` and `xlight-files` binaries have matching SHA-256 hashes; confirmed the portal frontend, GTK fallback process, and D-Bus-activated Xlight backend are running and both public/backend bus names have owners; confirmed the configured FileChooser preference is `xlight;gtk`. At the time of that diagnostic, the session had `GTK3_MODULES`, `GTK_USE_PORTAL`, and `GIO_USE_PORTALS` unset, and systemd user environment reports only `XDG_CURRENT_DESKTOP=xlight` among checked variables. Geany Ctrl+O/Ctrl+S produced no FileChooser portal call in the observed monitor session; Firefox is reported not working, while Chrome and Geany had earlier been reported working before Geany regressed. The GTK3 repair bundle/patch remain unapplied and unverified. |
| #28 | `Makefile`, `scripts/configure-firefox-portal.py`, `tests/test_firefox_portal_policy.py`, `.github/workflows/linux-build.yml`, `FILE_PICKER_INTEGRATION.md`, `handout.md` | Aligned the handout with the current shared `ExplorerWindow` picker mode used by the XDG portal backend. Added a native Firefox/Firefox ESR system policy default (`widget.use-xdg-desktop-portal.file-picker=1`) that preserves unrelated policies, backs up existing policy files, leaves an already-explicit preference untouched, and remains user-overridable. Added unit tests for merge, backup, idempotence, conflict preservation, and invalid JSON, and wired them into CI. |
| #29 | `Makefile`, `handout.md` | Added mandatory dependency-change auditing: every new source/header/test/integration dependency must be classified, integrated into package-manager bootstrap or optional feature detection, tested, and documented in the same change. |
| #30 | `Makefile`, `handout.md` | Added an `ensure-7zip` bootstrap target to install and verify the `7z` command across supported package managers; wired it into the normal build and documented the Explorer archive runtime dependency. |

| #31 | `settings_drivers.hpp`, `handout.md` | Added Missing Components (`SYS`) scanning to `DevicesPanel` for CPU microcode, firmware, thermal management, Intel/Mesa VA-API & VDPAU hardware video acceleration, OpenGL DRI, `vainfo`, GStreamer VA-API, and `switcheroo-control`, plus `Components` filter chip and `Install Missing (N)` batch action. |
| #32 | `Makefile`, `settings_drivers.hpp`, `handout.md` | Fixed shell variable escaping (`$$agent`, `$$agent_found`) in `Makefile` `ensure-polkit` target and added PolicyKit authentication agent detection (`policykit-1-gnome` / `polkit-gnome`) to `DevicesPanel` Missing Components. |
| #33 | `Makefile`, `polkit_agent.hpp`, `settings_drivers.hpp`, `handout.md` | Added Debian/Ubuntu path `/usr/lib/policykit-1-gnome/polkit-gnome-authentication-agent-1` to `known_executables()` in `polkit_agent.hpp`, `Makefile`, and `settings_drivers.hpp`, and wired `ensure-polkit` as an order prerequisite for the `xlight` target. |
| #34 | `privilege.hpp`, `settings_drivers.hpp`, `settings_ui.hpp`, `settings_app.hpp`, `start_menu.hpp`, `Makefile`, `handout.md` | Replaced PolicyKit (`pkexec` / `ensure-polkit`) in Settings & Drivers with Xlive's native `AuthModal` (`sudo -S` / `su` with masked `fw::InputBox`), removed `ensure-polkit` and PolicyKit agent detection from `Makefile` and `DevicesPanel`, and guarded outside-click/key handling so Settings remains open when the sudo prompt is displayed and resolved. |
| #35 | `settings_app.hpp`, `settings_ui.hpp`, `tests/test_time_region_settings.py`, `.github/workflows/linux-build.yml`, `handout.md` | Restored the Time, Region & Language sidebar identity; made timezone reads prefer the effective `/etc/localtime` zoneinfo link; added a validated zoneinfo fallback when `timedatectl` cannot apply a timezone; added Debian/Ubuntu `locale-gen` + `update-locale` handling and support for reading both `/etc/default/locale` and `/etc/locale.conf`. |
| #36 | `settings_ui.hpp`, `tests/test_time_region_settings.py`, `handout.md` | Fixed the SettingsApp navigation path so opening Time, Region & Language through `SettingsView::open_page(Page::TimeRegion)` invokes `open_time_region()` and initializes timezone/locale providers. Added a regression test for the actual SettingsApp entry path. Build and live Ubuntu verification pending. |
| #38 | `Makefile`, `handout.md` | Made screenshot bootstrap backend-agnostic: it accepts an already-installed screenshot utility, tries multiple package candidates (`scrot`, `maim`, ImageMagick) instead of failing when `scrot` is unavailable, verifies the resulting capture backend, and documents the supported screenshot providers. |
| #37 | `settings_connectivity.hpp`, `settings_ui.hpp`, `settings_app.hpp`, `Makefile`, `tests/test_settings_connectivity.py`, `.github/workflows/linux-build.yml`, `README.md`, `handout.md` | Added Settings → Network & Internet and Remote Desktop pages. VPN UI manages NetworkManager profiles for L2TP/IPsec, IKEv2/strongSwan and OpenConnect, and imports OpenVPN/WireGuard configs; remote desktop UI stores private, password-free Remmina profiles and launches RDP/VNC clients. NetworkManager is never installed or switched solely for VPN. VPN secret-agent prompting and Debian/Ubuntu runtime validation remain pending. |

| #39 | `Makefile`, `README.md`, `handout.md` | Added `ensure-fonts` to install and verify a compact Noto fallback set for broader script coverage (including Arabic/Persian) and color emoji; refreshes Fontconfig's cache while retaining the renderer's existing generic `Sans` family and deliberately omitting large CJK font collections. |
| #40 | `popup_volume.hpp`, `xlight-session-common.sh`, `tests/test_makefile_audio.py`, `handout.md` | Hardened native PipeWire profile selection: wait for the newly created sink, match it to its owning device, check that it becomes the default, and persist only after success. Startup restore now retries sink discovery instead of reporting success after a fixed delay. Corrected the saved output preference newline and documented that native PipeWire selection needs `wpctl` + `pw-cli`, while `pactl` is a compatibility fallback. Target-machine audio behavior and CI remain to be verified. |
| #41 | `settings_connectivity.hpp`, `tests/test_settings_connectivity.py`, `handout.md` | First attempt to improve VPN and Remote Desktop form spacing with responsive two-column forms; subsequent user testing reported that the overlap persisted, so this entry is historical rather than the final layout specification. |
| #42 | `shortcuts.hpp`, `settings_shortcuts.hpp`, `tests/test_shortcut_keycodes.py`, `.github/workflows/linux-build.yml`, `handout.md` | Restored the default language switch to Alt+Right Shift, migrated the temporary Ctrl+Shift binding back, removed the Ctrl-while-Shift passive grabs that intercepted application keyboard input, and changed global shortcut registration/matching and Settings-recorded bindings to use physical X11 keycodes. Built-ins resolve across XKB groups/levels and fall back to standard physical key names when a single-layout map (including Persian) does not expose Latin KeySyms. Added regression tests for layout-independent matching and both Alt/Right-Shift press orders. Runtime testing on the user's Xorg session remains required. |
| #43 | `settings_connectivity.hpp`, `widgets_controls.hpp`, `Makefile`, `tests/test_settings_connectivity.py`, `handout.md` | Reworked VPN and Remote Desktop form spacing after the first fix did not resolve the user's overlap report: captions are placed on a distinct baseline, fields start lower below the protocol selector, and rows use 64px vertical separation. Added a per-page opt-in **Remember these settings** checkbox that securely saves only non-secret form values in owner-only files and removes the file when unchecked. Added the shared checkbox header to Makefile dependency tracking plus geometry and persistence regression assertions. Live rendering and target-system build remain to be verified. |
| #44 | `shortcuts.hpp`, `tests/test_shortcut_keycodes.py`, `handout.md` | Removed Ctrl+Shift from both saved language-switch binding slots. At startup the shortcut manager migrates legacy Ctrl-first and Shift-first Ctrl+Shift bindings from either slot to Alt+Right Shift (primary) / Super+Space (secondary), including old physical-KeyCode encodings, then persists the cleaned settings. |
| #46 | `settings_app.hpp`, `taskbar.hpp`, `xlight.cpp`, `tests/test_settings_window_lifecycle.py`, `handout.md` | Removed outside-click dismissal from Settings. The initial implementation did not explicitly adopt this in-process client into a WM frame and retained an in-client close control; those gaps are corrected in #47. |
| #47 | `settings_app.hpp`, `xlight.cpp`, `.github/workflows/linux-build.yml`, `tests/test_settings_window_lifecycle.py`, `handout.md` | Fixed desktop input capture: Settings now handles only events addressed to its own X11 window, so clicks on other applications reach WM dispatch. Passive client button grabs are synchronous so ordinary clicks can be replayed to applications; Alt-drag reuses the active passive grab with `XChangeActivePointerGrab` and explicitly thaws it with `AsyncPointer`. Focus changes no longer reset grabs mid-dispatch. Settings now calls `wm().manage_client_window()` to receive the standard WM frame/titlebar and resize affordances; the duplicate in-client close button is removed. Added regression checks and wired them into CI. Full build and live-session verification remain pending. |
| #45 | `shortcuts.hpp`, `settings_shortcuts.hpp`, `settings_connectivity.hpp`, `tests/test_shortcut_keycodes.py`, `tests/test_settings_connectivity.py` | Fixed the reported Linux build error by qualifying POSIX file opens as `::open`, avoiding collision with `ConnectivityPanel::open(Mode)`. Changed stored/event physical keycode fields to `unsigned int`, validated the X11 1..255 range, and cast explicitly only at the XKB `KeyCode` boundary and XGrabKey's integer argument, removing the narrowing diagnostics. Added regression assertions. Full target-machine build remains to be verified. |
| #48 | `graphics_manager.hpp`, `settings_drivers.hpp`, `start_menu.hpp`, `Makefile`, `tests/test_graphics_manager.cpp`, `handout.md` | Hardened GCM runtime validation and Picom backend selection: added explicit `__XL_EXIT__` status parsing, Picom CLI/config precedence, and bounded optional probes; GLX+hardware validation reports `available`, not confirmed compositor rendering. Restored the Start Menu GPU hint placeholder. Follow-up review corrected Picom auto-selection to require active-session hardware GLX validation and added shell-syntax regression coverage; compositor session autostart and target-host runtime validation remain open.
| #49 | `tests/test_makefile_connectivity.py`, `tests/test_settings_connectivity.py`, `handout.md` | Fixed `make_target()` to start extraction after the complete target declaration and search only the following Makefile body; the old helper matched the same target again one character in and returned only `e`. Refreshed stale connectivity assertions to match the current POSIX-qualified `::open` calls and NetworkManager secret-flag property strings. Added the observed Intel HD 3000 + NVIDIA GT 540M/Nouveau Chrome acceleration baseline and conservative per-app tuning guidance; GCM compile/runtime validation remains pending.
| #50 | `Makefile`, `picom.conf`, `graphics_manager.hpp`, `settings_drivers.hpp`, `start_menu.hpp`, `.github/workflows/linux-build.yml`, `tests/test_makefile_gcm.py`, `tests/test_start_menu_gcm.py`, `tests/test_settings_graphics.py`, `scripts/graphics_probe_check.sh`, `tests/test_graphics_manager.cpp`, `tests/test_makefile_bluetooth.py`, `tests/test_makefile_networking.py` | Fixed malformed Picom DISPLAY shell quoting; automatic GLX selection now requires active-session direct hardware GLX and falls back to xrender when unvalidated. Added Picom recipe shell-syntax CI coverage and made target extraction tests resilient to comment changes. Added procps/pgrep to required runtime dependencies; classified missing timeout utility as inconclusive rather than tool-missing/failed while preserving confirmed tool presence, and hardened bounded-probe pipe ownership, nonblocking reads, EINTR handling, and child-exit waits; made unknown kernel drivers non-Mesa, required real character-device DRM nodes, and only advertised offload when two GPUs have bound drivers plus accessible render nodes; hardened GPU preference file ownership, nonblocking no-follow reads, 0600 permissions, and atomic writes. Prevented saved switcheroo preferences from racing the asynchronous GPU query at Start Menu launch, invalidated stale GCM probe callbacks after a rescan/reopen, and scoped the read-only Picom status script to the current user/display. Follow-up review requires explicit direct-rendering evidence before GLX is reported as hardware-validated. Networking bootstrap now preserves installed inactive Wi-Fi managers, recognizes active `wpa_supplicant`, avoids starting iwd alongside another provider, and regression-tests Make shell-variable escaping. Full build and live-session validation pending. |
| #51 | `graphics_manager.hpp`, `gpu_launcher.hpp`, `xlight_gpu_launch.cpp`, `sys_utils.hpp`, `start_menu.hpp`, `taskbar.hpp`, `shortcuts.hpp`, `explorer_ops.hpp`, `xlight.cpp`, `settings_graphics.hpp`, `settings_ui.hpp`, `settings_app.hpp`, `settings_drivers.hpp`, `Makefile`, `tests/test_graphics_manager.cpp`, `tests/test_gpu_routing.py`, `handout.md` | Implemented universal, device-agnostic per-app GPU launch orchestration across Start Menu, taskbar pins, shortcuts, File Explorer, and `xlight-gpu-launch` CLI (including `xdg-open` `.desktop` resolution and `--explain`). Added `GpuRole` (`switcheroo-control` `Discrete:` when present, conservative `0302*`/NVIDIA fallback otherwise), `boot_vga` desktop-tower inversion protection, allowlisted `switcherooctl` `Environment:` parsing, backward-compatible `DefaultGpuPolicy` and pinned `system_default` entries in `AppPreferenceStore`, `.desktop` `PrefersNonDefaultGPU`/`X-KDE-RunOnDiscreteGpu` parsing, **Settings → Graphics & GPU** page, startup async `switcheroo` cache warming, and single-instance restart warnings. Removed the hardcoded Intel PCI ID table from `settings_drivers.hpp`. |
| #52 | `scripts/select-picom-backend.sh`, `Makefile`, `xlight-session`, `xlight-session-dev`, `start_menu.hpp`, `tests/test_makefile_gcm.py`, `handout.md` | Extracted device-agnostic Picom backend detection into `scripts/select-picom-backend.sh` (`--print` / `--apply`, atomic `backend =` update, symlink refusal, `XLIGHT_PICOM_KEEP_CONFIG=1`, character-device render node check) and wired it into both `Makefile` and `xlight-session`/`xlight-session-dev` so runtime X11 sessions re-validate `glx` vs `xrender` regardless of build environment. Restored `pref.method == ...::SwitcherooControl` check in `start_menu.hpp` to satisfy `tests/test_start_menu_gcm.py`. `xlight-session-common.sh` remains unedited (absent from snapshot). Local compile/test and live-session verification pending. |
| #53 | `graphics_manager.hpp`, `gpu_launcher.hpp`, `xlight_gpu_launch.cpp`, `start_menu.hpp`, `settings_graphics.hpp`, `xlight.cpp`, `xlight-session-common.sh`, `tests/test_graphics_manager.cpp`, `tests/test_gpu_routing.py`, `.gitignore`, `handout.md` | Implemented Option A global session GPU routing while keeping `Xorg`/`picom`/WM isolated: added `managed_gpu_env_keys()`, `build_direct_env_for_gpu()`, `env_unset` clearing (`env -u` / `unsetenv`), `SessionEnvPlan`, atomic symlink-safe `~/.config/environment.d/90-xlight-gcm.conf` sync, and D-Bus/systemd env sync (`--sync-session` / `--print-session-env`, session startup, WM startup after `switcheroo` cache warm, and immediate sync from Settings → Graphics & GPU). Fixed Mesa 25.x `DRI_PRIME` trailing `!` regression by keeping `DRI_PRIME` clean for GLX/EGL and routing strict Vulkan restriction to `MESA_VK_DEVICE_SELECT`. Made `match_desktop_entry()` resolve symlinks, `PATH` aliases, small `#!` wrapper-script `exec` targets, and desktop-file stems generically (fixing `/opt/google/chrome/chrome` and `google-chrome` matching without app-specific hardcoding). Intentionally leaves `LIBVA_DRIVER_NAME` unset to preserve hardware codecs when secondary VA-API drivers lack profiles. |
| #54 | `graphics_manager.hpp`, `xlight_gpu_launch.cpp`, `xlight.cpp`, `settings_graphics.hpp`, `start_menu.hpp`, `tests/test_graphics_manager.cpp`, `tests/test_gpu_routing.py`, `handout.md` | Added zero-config first-run GPU policy auto-generation (`recommend_default_gpu_policy()` + `ensure_auto_gpu_preferences()`) and tracked `default_policy_explicit_` in `AppPreferenceStore`. On unconfigured sessions, `--sync-session` and WM startup automatically detect and persist `default_policy=high_performance` when ≥2 usable GPUs expose an unambiguous, offload-capable discrete GPU, while keeping single-GPU/ambiguous/unsupported-legacy hosts at un-persisted `system_default`. Explicit choices (including `default_policy=system_default`) are always persisted and never overwritten. |
### Future Updates
For every architectural or documented behavior change:
1. Update the affected main section(s)
2. Resolve obsolete or conflicting descriptions
3. Update file ownership/dependencies when applicable
4. Keep the canonical sections current; avoid redundant changelog and session-log entries
5. Return the updated `handout.md` alongside modified source files

The latest saved handout is authoritative; the changelog provides history, not competing specifications. Distinguish installed/runtime-verified behavior from proposed or unverified patches; a proposal must not be described as implemented until its source, build, installation, and runtime path have been checked.


Connectivity dependencies: NetworkManager (`network-manager`, including `nmcli`), the L2TP/OpenVPN/OpenConnect/strongSwan NetworkManager plugins, OpenVPN, WireGuard tools, xl2tpd, PPP, OpenConnect, Remmina with RDP/VNC/SPICE plugins, and TigerVNC are mandatory for the currently implemented connectivity UI. Their Debian/Ubuntu package names are centralized in `CONNECTIVITY_DEB_DEPENDS` in the Makefile for reuse in future Debian package metadata. The connectivity bootstrap prepends `/usr/sbin` and `/sbin` to its validation PATH because Debian places some networking executables (including OpenVPN) there, and ordinary user PATH values may omit those directories. The Bluetooth bootstrap locates `bluetoothd` through PATH or its standard `/usr/libexec/bluetooth`, `/usr/lib/bluetooth`, `/usr/sbin`, and `/sbin` locations because the daemon is not consistently installed in a user executable PATH. Make recipes must double shell dollar signs (`$$`) for command substitutions and shell variables so GNU Make passes them through to the shell unchanged. On Debian/Ubuntu, an APT index refresh failure is non-fatal to the bootstrap: it still attempts `apt-get install bluez` using available indexes, and reports an explicit installation error if that package installation fails.
