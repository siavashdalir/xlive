CXX      ?= g++
CC       ?= cc
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra
CFLAGS   ?= -O2 -Wall -Wextra
# Avoid nested sudo when the full install is already running as root.
SUDO := $(shell if [ "$$(id -u)" -eq 0 ]; then printf ''; else printf 'sudo'; fi)

PKG_LIBS := x11 cairo
SQLITE_LIBS := -lsqlite3
HAS_RSVG := $(shell pkg-config --exists librsvg-2.0 && echo yes)
HAS_XRANDR := $(shell pkg-config --exists xrandr && echo yes)
HAS_DBUS := $(shell pkg-config --exists dbus-1 && echo yes)
ifeq ($(HAS_RSVG),yes)
  CXXFLAGS += -DHAVE_RSVG
  PKG_LIBS += librsvg-2.0
endif
ifeq ($(HAS_XRANDR),yes)
  CXXFLAGS += -DHAVE_XRANDR
  PKG_LIBS += xrandr
endif
ifeq ($(HAS_DBUS),yes)
  CXXFLAGS += -DHAVE_DBUS
  PKG_LIBS += dbus-1
endif

CFLAGS_EXTRA := $(shell pkg-config --cflags $(PKG_LIBS))
LDFLAGS_EXTRA := $(shell pkg-config --libs $(PKG_LIBS))

HEADERS := anim.hpp ui.hpp widgets.hpp wm_types.hpp sys_utils.hpp \
           language.hpp framework.hpp shortcuts.hpp alt_tab.hpp settings_shortcuts.hpp \
           settings_drivers.hpp settings_ui.hpp start_menu.hpp popup_volume.hpp \
           popup_lang.hpp popup_network.hpp popup_bluetooth.hpp popup_task_item.hpp \
           taskbar.hpp theme.hpp explorer_types.hpp explorer_ops.hpp popup_explorer_ctx.hpp \
           explorer_dnd.hpp file_explorer.hpp service_process.hpp display_manager.hpp \
           network_manager.hpp privilege.hpp phase_b_runtime.hpp

EXPLORER_HEADERS := anim.hpp ui.hpp widgets.hpp wm_types.hpp sys_utils.hpp \
                    language.hpp framework.hpp theme.hpp explorer_types.hpp explorer_ops.hpp \
                    popup_explorer_ctx.hpp popup_explorer_props.hpp explorer_dnd.hpp file_explorer.hpp

PICOM_TEMPLATE  := picom.conf
PICOM_GENERATED := picom.conf.gen
TARGET_USER     := $(if $(SUDO_USER),$(SUDO_USER),$(shell id -un))
TARGET_HOME     := $(shell getent passwd $(TARGET_USER) | cut -d: -f6)
PICOM_USER_CONF := $(TARGET_HOME)/.config/picom/picom.conf
USER_APPS_DIR   := $(TARGET_HOME)/.local/share/applications
USER_DBUS_DIR   := $(TARGET_HOME)/.local/share/dbus-1/services

# XDG FileChooser portal integration. The custom backend is served by the
# already-built xlight-files binary; FileManager1 remains an independent API.
# Qt portal platform themes are optional client adapters; they are installed
# when available but are not forced as the global Qt theme.
PORTAL_METADATA_DIR := /usr/share/xdg-desktop-portal/portals
PORTAL_DBUS_DIR     := /usr/share/dbus-1/services
PORTAL_CONFIG_DIR   := /usr/share/xdg-desktop-portal
PORTAL_SESSION_DIR  := /usr/share/xsessions
PORTAL_SESSION_FILE := $(PORTAL_SESSION_DIR)/xlight.desktop

# Bootstrap dependencies first, then recurse so pkg-config flags are recalculated.
all: ensure-build-deps
	$(MAKE) --no-print-directory all-build

all-build: ensure-build-deps ensure-sqlite ensure-7zip ensure-bluetooth ensure-networking languages.sqlite3 xlight ensure-dbus xlight-files xlight-gtk-picker.so ensure-picom $(PICOM_GENERATED) install-picom-user-conf install-user-desktop

xlight: xlight.cpp $(HEADERS) languages.sqlite3 | ensure-build-deps ensure-sqlite ensure-dbus ensure-bluetooth ensure-networking
	@DBUS_FLAGS=""; DBUS_LIBS=""; \
	if pkg-config --exists dbus-1 2>/dev/null; then \
		case " $(PKG_LIBS) " in *" dbus-1 "*) ;; *) DBUS_FLAGS="-DHAVE_DBUS $$(pkg-config --cflags dbus-1)"; DBUS_LIBS="$$(pkg-config --libs dbus-1)" ;; esac; \
	fi; \
	$(CXX) $(CXXFLAGS) $(CFLAGS_EXTRA) $$DBUS_FLAGS -o $@ xlight.cpp $(LDFLAGS_EXTRA) $$DBUS_LIBS $(SQLITE_LIBS)


# Core compiler and X11/Cairo development dependencies used by Xlive.
# Runtime libraries alone are insufficient: headers and pkg-config metadata
# are required to compile the desktop and window-manager code.
ensure-build-deps:
	@missing=0; \
	command -v $(CXX) >/dev/null 2>&1 || missing=1; \
	command -v $(CC) >/dev/null 2>&1 || missing=1; \
	command -v make >/dev/null 2>&1 || missing=1; \
	command -v pkg-config >/dev/null 2>&1 || missing=1; \
	pkg-config --exists x11 cairo 2>/dev/null || missing=1; \
	if [ "$$missing" -eq 1 ]; then \
	  echo "Missing core Xlive build dependencies; installing..."; \
	  if command -v apt-get >/dev/null 2>&1; then \
	    $(SUDO) apt-get update && $(SUDO) apt-get install -y build-essential pkg-config libcairo2-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxi-dev; \
	  elif command -v pacman >/dev/null 2>&1; then \
	    $(SUDO) pacman -S --needed --noconfirm base-devel pkgconf cairo libx11 libxext libxrandr libxinerama libxi; \
	  elif command -v dnf >/dev/null 2>&1; then \
	    $(SUDO) dnf install -y gcc-c++ make pkgconf-pkg-config cairo-devel libX11-devel libXext-devel libXrandr-devel libXinerama-devel libXi-devel; \
	  elif command -v zypper >/dev/null 2>&1; then \
	    $(SUDO) zypper install -y gcc-c++ make pkg-config cairo-devel libX11-devel libXext-devel libXrandr-devel libXinerama-devel libXi-devel; \
	  elif command -v apk >/dev/null 2>&1; then \
	    $(SUDO) apk add build-base pkgconf cairo-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxi-dev; \
	  else \
	    echo "ERROR: unsupported package manager. Install a C/C++ toolchain, pkg-config, Cairo and X11 development packages manually." >&2; exit 1; \
	  fi; \
	fi; \
	command -v $(CXX) >/dev/null 2>&1 && command -v $(CC) >/dev/null 2>&1 && command -v pkg-config >/dev/null 2>&1 && pkg-config --exists x11 cairo || { echo "ERROR: core build dependencies are still unavailable after installation." >&2; exit 1; }


# 7-Zip powers Explorer archive listing, testing, compression and extraction.
ensure-7zip:
	@if ! command -v 7z >/dev/null 2>&1; then \
		echo "7-Zip command (7z) not found, installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y 7zip; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm 7zip; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y 7zip; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y 7zip; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add 7zip; \
		else \
			echo "ERROR: unsupported package manager. Install the 7-Zip command (7z) manually." >&2; exit 1; \
		fi; \
	fi; \
	command -v 7z >/dev/null 2>&1 || { echo "ERROR: 7-Zip installation did not provide the '7z' command." >&2; exit 1; }


# The taskbar Bluetooth popup uses BlueZ's bluetoothctl client and bluetoothd.
# Check both sides of the stack, install the distro-specific packages if either
# is missing, then enable/start the host service when the init system supports it.
ensure-bluetooth:
	@missing=0; \
	command -v bluetoothctl >/dev/null 2>&1 || missing=1; \
	command -v bluetoothd >/dev/null 2>&1 || missing=1; \
	if [ "$$missing" -eq 1 ]; then \
		echo "BlueZ Bluetooth client/daemon not found; installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y bluez; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm bluez bluez-utils; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y bluez; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y bluez; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add bluez bluez-openrc; \
		else \
			echo "ERROR: unsupported package manager. Install BlueZ (bluetoothctl and bluetoothd) manually." >&2; exit 1; \
		fi; \
	fi; \
	command -v bluetoothctl >/dev/null 2>&1 && command -v bluetoothd >/dev/null 2>&1 || { echo "ERROR: BlueZ client/daemon are still unavailable after installation." >&2; exit 1; }; \
	if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then \
		$(SUDO) systemctl enable bluetooth.service >/dev/null 2>&1 || echo "WARNING: could not enable bluetooth.service for startup."; \
		$(SUDO) systemctl start bluetooth.service >/dev/null 2>&1 || echo "WARNING: could not start bluetooth.service in this session."; \
	elif command -v rc-update >/dev/null 2>&1 && command -v rc-service >/dev/null 2>&1 && [ -x /etc/init.d/bluetooth ]; then \
		$(SUDO) rc-update add bluetooth default >/dev/null 2>&1 || true; \
		$(SUDO) rc-service bluetooth start >/dev/null 2>&1 || echo "WARNING: could not start the OpenRC Bluetooth service."; \
	elif [ -x /etc/init.d/bluetooth ]; then \
		if command -v update-rc.d >/dev/null 2>&1; then $(SUDO) update-rc.d bluetooth defaults >/dev/null 2>&1 || true; fi; \
		if command -v service >/dev/null 2>&1; then \
			$(SUDO) service bluetooth start >/dev/null 2>&1 || echo "WARNING: could not start the SysV Bluetooth service."; \
		else \
			$(SUDO) /etc/init.d/bluetooth start >/dev/null 2>&1 || echo "WARNING: could not start the SysV Bluetooth service."; \
		fi; \
	else \
		echo "WARNING: BlueZ is installed, but no supported Bluetooth service manager/init script was found."; \
	fi; \
	controllers="$$(bluetoothctl list 2>/dev/null || true)"; \
	if echo "$$controllers" | grep -q 'Controller '; then \
		echo "BlueZ is ready; a Bluetooth controller is detected."; \
	else \
		echo "WARNING: BlueZ is installed, but no Bluetooth controller is currently visible. Check adapter hardware, kernel driver/firmware, rfkill, and the system D-Bus."; \
	fi

# The network popup supports NetworkManager, iwd, ConnMan, systemd-networkd,
# and Wicked. Preserve an existing provider; install NetworkManager only when
# none of those managers is present. The popup also uses iproute2's "ip" tool.
ensure-networking:
	@if [ "$${XLIVE_SKIP_NETWORK_BOOTSTRAP:-0}" = "1" ]; then \
		echo "Host network bootstrap skipped by XLIVE_SKIP_NETWORK_BOOTSTRAP=1."; \
	else \
		manager=none; active=0; \
	if command -v nmcli >/dev/null 2>&1 && { pgrep -x NetworkManager >/dev/null 2>&1 || (command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet NetworkManager.service); }; then \
		manager=NetworkManager; active=1; \
	elif command -v iwctl >/dev/null 2>&1 && { pgrep -x iwd >/dev/null 2>&1 || (command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet iwd.service); }; then \
		manager=iwd; active=1; \
	elif command -v connmanctl >/dev/null 2>&1 && { pgrep -x connmand >/dev/null 2>&1 || (command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet connman.service); }; then \
		manager=ConnMan; active=1; \
	elif { pgrep -x wickedd >/dev/null 2>&1 || (command -v systemctl >/dev/null 2>&1 && { systemctl is-active --quiet wicked.service || systemctl is-active --quiet wickedd.service; }); }; then \
		manager=Wicked; active=1; \
	elif command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet systemd-networkd.service; then \
		manager=systemd-networkd; active=1; \
	elif [ -x /etc/init.d/networking ] && command -v ifquery >/dev/null 2>&1 && ifquery --list 2>/dev/null | grep -qv '^lo' ; then \
		manager=ifupdown; active=1; \
	elif command -v nmcli >/dev/null 2>&1; then \
		manager=NetworkManager; \
	elif command -v iwctl >/dev/null 2>&1; then \
		manager=iwd; \
	elif command -v connmanctl >/dev/null 2>&1; then \
		manager=ConnMan; \
	elif command -v wicked >/dev/null 2>&1; then \
		manager=Wicked; \
	elif [ -x /etc/init.d/networking ] && command -v ifquery >/dev/null 2>&1; then \
		manager=ifupdown; \
	fi; \
	need_install=0; \
	[ "$$manager" != "none" ] || need_install=1; \
	command -v ip >/dev/null 2>&1 || need_install=1; \
	if [ "$$need_install" -eq 1 ]; then \
		echo "Network provider: $$manager; installing missing network runtime components..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			packages="iproute2"; [ "$$manager" != "none" ] || packages="network-manager iproute2 wpasupplicant"; \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y $$packages; \
		elif command -v pacman >/dev/null 2>&1; then \
			packages="iproute2"; [ "$$manager" != "none" ] || packages="networkmanager iproute2 wpa_supplicant"; \
			$(SUDO) pacman -S --needed --noconfirm $$packages; \
		elif command -v dnf >/dev/null 2>&1; then \
			packages="iproute"; [ "$$manager" != "none" ] || packages="NetworkManager NetworkManager-wifi iproute wpa_supplicant"; \
			$(SUDO) dnf install -y $$packages; \
		elif command -v zypper >/dev/null 2>&1; then \
			packages="iproute2"; [ "$$manager" != "none" ] || packages="NetworkManager iproute2 wpa_supplicant"; \
			$(SUDO) zypper install -y $$packages; \
		elif command -v apk >/dev/null 2>&1; then \
			packages="iproute2"; [ "$$manager" != "none" ] || packages="networkmanager networkmanager-cli networkmanager-wifi networkmanager-openrc iproute2 wpa_supplicant"; \
			$(SUDO) apk add $$packages; \
		else \
			echo "ERROR: unsupported package manager. Install a supported network manager and iproute2 manually." >&2; exit 1; \
		fi; \
	fi; \
	command -v ip >/dev/null 2>&1 || { echo "ERROR: the 'ip' command is still unavailable; install iproute2." >&2; exit 1; }; \
	if [ "$$manager" = "none" ]; then manager=NetworkManager; active=0; fi; \
	if [ "$$manager" = "NetworkManager" ] && ! command -v nmcli >/dev/null 2>&1; then \
		echo "ERROR: NetworkManager was selected but nmcli is unavailable after installation." >&2; exit 1; \
	fi; \
	service_unit=""; service_rc=""; \
	case "$$manager" in \
		NetworkManager) service_unit="NetworkManager.service"; service_rc="networkmanager" ;; \
		iwd) service_unit="iwd.service"; service_rc="iwd" ;; \
		ConnMan) service_unit="connman.service"; service_rc="connman" ;; \
		Wicked) service_unit="wicked.service"; service_rc="wicked" ;; \
		ifupdown) service_unit="networking.service"; service_rc="networking" ;; \
	esac; \
	if [ "$$active" -eq 0 ] && [ -n "$$service_unit" ]; then \
		if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then \
			$(SUDO) systemctl enable "$$service_unit" >/dev/null 2>&1 || echo "WARNING: could not enable $$service_unit for startup."; \
			$(SUDO) systemctl start "$$service_unit" >/dev/null 2>&1 || echo "WARNING: could not start $$service_unit in this session."; \
		elif command -v rc-update >/dev/null 2>&1 && command -v rc-service >/dev/null 2>&1 && [ -x "/etc/init.d/$$service_rc" ]; then \
			$(SUDO) rc-update add "$$service_rc" default >/dev/null 2>&1 || true; \
			$(SUDO) rc-service "$$service_rc" start >/dev/null 2>&1 || echo "WARNING: could not start the OpenRC $$service_rc service."; \
		elif command -v service >/dev/null 2>&1; then \
			$(SUDO) service "$$service_rc" start >/dev/null 2>&1 || echo "WARNING: could not start the $$service_rc service."; \
		fi; \
	fi; \
	interfaces="$$(ip -o link show 2>/dev/null | awk -F': ' '$$2 != "lo" {print $$2}')"; \
	if [ -n "$$interfaces" ]; then \
		echo "Network provider '$$manager' detected; iproute2 is ready and host interfaces are visible."; \
	else \
		echo "WARNING: network software is installed, but no non-loopback network interface is visible. Check the adapter, kernel driver and firmware."; \
	fi; \
	fi


ensure-sqlite:
	@if ! command -v sqlite3 >/dev/null 2>&1 || ! pkg-config --exists sqlite3 2>/dev/null; then \
		echo "SQLite tools/development headers not found, installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y sqlite3 libsqlite3-dev; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm sqlite; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y sqlite sqlite-devel; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y sqlite3 sqlite3-devel; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add sqlite sqlite-dev; \
		else \
			echo "Warning: install sqlite3 and its development headers manually." >&2; \
		fi; \
	fi

languages.sqlite3: language_seed.sql | ensure-sqlite
	@tmp="$@.tmp"; rm -f "$$tmp"; sqlite3 "$$tmp" < language_seed.sql && mv "$$tmp" "$@"


ensure-dbus:
	@if ! pkg-config --exists dbus-1 2>/dev/null; then \
		echo "dbus-1 development headers not found, installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y libdbus-1-dev; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm dbus; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y dbus-devel; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y dbus-1-devel; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add dbus-dev; \
		else \
			echo "Warning: install libdbus-1-dev (dbus-1) for Chrome 'Show in folder' D-Bus support." >&2; \
		fi; \
	fi


# GTK 3 compatibility module for legacy GtkFileChooserDialog applications.
# It is built as a GTK3-only module and loaded via GTK3_MODULES (never the
# GTK2/GTK3 shared GTK_MODULES variable).
xlight-gtk-picker.so: xlight_gtk_picker.c | ensure-gtk3-picker-build-deps
	$(CC) $(CFLAGS) -fPIC -shared -o $@ $< $$(pkg-config --cflags --libs gtk+-3.0 gio-2.0 gmodule-2.0)

ensure-gtk3-picker-build-deps:
	@if ! pkg-config --exists gtk+-3.0 gio-2.0 gmodule-2.0 2>/dev/null; then \
		echo "GTK 3 development files not found; installing the GTK 3 module build dependency..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y libgtk-3-dev; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm gtk3; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y gtk3-devel glib2-devel; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y gtk3-devel glib2-devel; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add gtk+3.0-dev glib-dev; \
		else \
			echo "ERROR: install GTK 3 development files (gtk+-3.0, gio-2.0, gmodule-2.0) manually." >&2; exit 1; \
		fi; \
	fi

xlight-files: ensure-7zip ensure-dbus ensure-sqlite languages.sqlite3 xlight_files.cpp $(EXPLORER_HEADERS)
	@EX_FLAGS="$(CXXFLAGS)"; EX_LIBS="$(PKG_LIBS)"; \
	if pkg-config --exists dbus-1 2>/dev/null; then \
		EX_FLAGS="$$EX_FLAGS -DHAVE_DBUS"; \
		case " $$EX_LIBS " in *" dbus-1 "*) ;; *) EX_LIBS="$$EX_LIBS dbus-1" ;; esac; \
	fi; \
	$(CXX) $$EX_FLAGS $$(pkg-config --cflags $$EX_LIBS) -o $@ xlight_files.cpp $$(pkg-config --libs $$EX_LIBS) $(SQLITE_LIBS)

ensure-picom:
	@if ! command -v picom >/dev/null 2>&1; then \
		echo "picom not found, installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y picom; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm picom; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y picom; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y picom; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add picom; \
		else \
			echo "Error: Unsupported package manager. Install picom manually." >&2; \
			exit 1; \
		fi; \
	fi

$(PICOM_GENERATED): $(PICOM_TEMPLATE) ensure-picom
	@BACKEND="glx"; \
	if ! ls /dev/dri/renderD* >/dev/null 2>&1; then \
		BACKEND="xrender"; \
	elif [ -n "$$DISPLAY" ] && command -v glxinfo >/dev/null 2>&1 && \
	     glxinfo -B 2>/dev/null | grep -qiE "llvmpipe|softpipe|swrast"; then \
		BACKEND="xrender"; \
	elif grep -qi "0x10de" /sys/class/drm/card*/device/vendor 2>/dev/null; then \
		BACKEND="glx"; \
	elif picom --help 2>&1 | grep -qw "egl"; then \
		BACKEND="egl"; \
	fi; \
	PICOM_MAJOR=$$(picom --version 2>/dev/null | sed -nE 's/.*v?([0-9]+)\..*/\1/p' | head -n1); \
	PICOM_MAJOR=$${PICOM_MAJOR:-0}; \
	echo "Detected picom backend: $$BACKEND (picom major version: $$PICOM_MAJOR)"; \
	if [ "$$PICOM_MAJOR" -ge 12 ]; then \
		sed -E "s|^backend[[:space:]]*=.*|backend = \"$$BACKEND\";|" $(PICOM_TEMPLATE) > $@; \
	else \
		echo "Note: picom < 12 detected; stripping v12+ minimize/restore animations."; \
		sed -E -e "s|^backend[[:space:]]*=.*|backend = \"$$BACKEND\";|" \
		       -e "/^#@ANIM_BEGIN/,/^#@ANIM_END/d" $(PICOM_TEMPLATE) > $@; \
	fi

install-picom-user-conf: $(PICOM_GENERATED)
	@if [ "$$(id -u)" -eq 0 ]; then \
		install -d -o $(TARGET_USER) -m 755 "$(dir $(PICOM_USER_CONF))"; \
		install -Dm644 -o $(TARGET_USER) $(PICOM_GENERATED) "$(PICOM_USER_CONF)"; \
	else \
		mkdir -p "$(dir $(PICOM_USER_CONF))"; \
		cp $(PICOM_GENERATED) "$(PICOM_USER_CONF)"; \
	fi
	@echo "Installed user picom config to $(PICOM_USER_CONF)"

install-user-desktop: xlight-files.desktop
	@if [ "$$(id -u)" -eq 0 ]; then \
		install -d -o $(TARGET_USER) -m 755 "$(USER_APPS_DIR)"; \
		sed "s|^Exec=xlight-files|Exec=$(CURDIR)/xlight-files|" xlight-files.desktop > "$(USER_APPS_DIR)/xlight-files.desktop"; \
		chown $(TARGET_USER) "$(USER_APPS_DIR)/xlight-files.desktop"; \
	else \
		mkdir -p "$(USER_APPS_DIR)"; \
		sed "s|^Exec=xlight-files|Exec=$(CURDIR)/xlight-files|" xlight-files.desktop > "$(USER_APPS_DIR)/xlight-files.desktop"; \
	fi
	@if command -v xdg-mime >/dev/null 2>&1; then \
		if [ "$$(id -u)" -eq 0 ]; then \
			su -s /bin/sh $(TARGET_USER) -c "xdg-mime default xlight-files.desktop inode/directory" 2>/dev/null || true; \
		else \
			xdg-mime default xlight-files.desktop inode/directory 2>/dev/null || true; \
		fi; \
	fi
	@if pkg-config --exists dbus-1 2>/dev/null; then \
		mkdir -p "$(USER_DBUS_DIR)"; \
		printf "[D-BUS Service]\nName=org.freedesktop.FileManager1\nExec=$(CURDIR)/xlight-files --dbus-service\n" > "$(USER_DBUS_DIR)/org.freedesktop.FileManager1.service"; \
	fi

# The normal application install and the XDG FileChooser registration are
# intentionally one operation: users run only `sudo make install`.
install: diagnose-file-picker
	@echo
	@echo "Xlight application and native FileChooser installation finished."
	@echo "Log out completely, choose the Xlight session, then log back in."
	@echo "After login, the XDG Desktop Portal will route supported FileChooser clients to Xlight."

build-as-user: ensure-build-deps ensure-file-portal-runtime ensure-gtk3-picker-build-deps
	@test "$$(id -u)" -eq 0 || { echo "ERROR: run the complete install with: sudo make install" >&2; exit 1; }
	@if [ "$(TARGET_USER)" = root ]; then \
	  $(MAKE) -C "$(CURDIR)" all; \
	elif command -v runuser >/dev/null 2>&1; then \
	  runuser -u "$(TARGET_USER)" -- env -u SUDO_USER $(MAKE) -C "$(CURDIR)" all; \
	else \
	  su -s /bin/sh "$(TARGET_USER)" -c 'cd "$(CURDIR)" && env -u SUDO_USER make all'; \
	fi

install-binaries: build-as-user
	@test "$$(id -u)" -eq 0 || { echo "ERROR: run this target through: sudo make install" >&2; exit 1; }
	install -d /usr/local/share/xlight
	install -Dm644 languages.sqlite3 /usr/local/share/xlight/languages.sqlite3
	install -Dm755 xlight /usr/local/bin/xlight
	install -Dm755 xlight-files /usr/local/bin/xlight-files
	install -Dm644 xlight-files.desktop /usr/local/share/applications/xlight-files.desktop
	@if [ -f "$(USER_APPS_DIR)/xlight-files.desktop" ]; then install -Dm644 xlight-files.desktop "$(USER_APPS_DIR)/xlight-files.desktop"; fi
	@if pkg-config --exists dbus-1 2>/dev/null; then install -d /usr/local/share/dbus-1/services; printf "[D-BUS Service]\nName=org.freedesktop.FileManager1\nExec=/usr/local/bin/xlight-files --dbus-service\n" > /usr/local/share/dbus-1/services/org.freedesktop.FileManager1.service; fi
	install -Dm644 $(PICOM_GENERATED) /etc/xdg/picom.conf

# The portal frontend and GTK backend are runtime components, not C++ link
# dependencies. Install them automatically as part of `sudo make install`.
ensure-file-portal-runtime:
	@test "$$(id -u)" -eq 0 || { echo "ERROR: run: sudo make install" >&2; exit 1; }
	@missing=0; \
	for pkg in xdg-desktop-portal xdg-desktop-portal-gtk; do \
	  installed=0; \
	  if command -v dpkg-query >/dev/null 2>&1; then \
	    dpkg-query -W -f='$${db:Status-Status}' "$$pkg" 2>/dev/null | grep -qx installed && installed=1; \
	  elif command -v pacman >/dev/null 2>&1; then \
	    pacman -Q "$$pkg" >/dev/null 2>&1 && installed=1; \
	  elif command -v rpm >/dev/null 2>&1; then \
	    rpm -q "$$pkg" >/dev/null 2>&1 && installed=1; \
	  elif command -v apk >/dev/null 2>&1; then \
	    apk info -e "$$pkg" >/dev/null 2>&1 && installed=1; \
	  else \
	    command -v xdg-desktop-portal >/dev/null 2>&1 && installed=1; \
	  fi; \
	  if [ "$$installed" -ne 1 ]; then echo "Missing runtime package: $$pkg"; missing=1; fi; \
	done; \
	if [ "$$missing" -eq 1 ]; then \
	  echo "Installing XDG portal runtime dependencies..."; \
	  if command -v apt-get >/dev/null 2>&1; then \
	    apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v pacman >/dev/null 2>&1; then \
	    pacman -S --needed --noconfirm xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v dnf >/dev/null 2>&1; then \
	    dnf install -y xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v zypper >/dev/null 2>&1; then \
	    zypper install -y xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v apk >/dev/null 2>&1; then \
	    apk add xdg-desktop-portal xdg-desktop-portal-gtk; \
	  else \
	    echo "ERROR: unsupported package manager; install xdg-desktop-portal and xdg-desktop-portal-gtk manually." >&2; exit 1; \
	  fi; \
	else echo "XDG portal runtime packages are already installed."; fi


# Qt 5/6 provide platform-theme plugins that can delegate native file dialogs
# to XDG portals. Installing them makes this adapter available without forcing
# QT_QPA_PLATFORMTHEME globally (which can change the rest of Qt's appearance).
ensure-qt-portal-themes:
	@if command -v apt-get >/dev/null 2>&1; then \
	  for pkg in qt5-xdgdesktopportal-platformtheme qt6-xdgdesktopportal-platformtheme; do \
	    if apt-cache show "$$pkg" >/dev/null 2>&1; then \
	      if ! dpkg-query -W -f='$${db:Status-Status}' "$$pkg" 2>/dev/null | grep -qx installed; then \
	        echo "Installing optional Qt portal adapter: $$pkg"; \
	        DEBIAN_FRONTEND=noninteractive apt-get install -y "$$pkg" || exit $$?; \
	      fi; \
	    else \
	      echo "Qt portal adapter not available in configured repositories: $$pkg"; \
	    fi; \
	  done; \
	else \
	  echo "Qt portal theme packages are not auto-installed on this package manager."; \
	fi

# Install all activation metadata and bind the Xlight desktop session identity.
install-gtk3-picker: xlight-gtk-picker.so
	install -Dm755 xlight-gtk-picker.so /usr/local/lib/gtk-3.0/modules/libxlight-gtk-picker.so

install-firefox-portal-preference:
	@if command -v firefox-esr >/dev/null 2>&1 || command -v firefox >/dev/null 2>&1; then \
		if command -v python3 >/dev/null 2>&1; then \
			python3 scripts/configure-firefox-portal.py || echo "WARNING: Firefox has an existing or invalid portal policy; see the message above."; \
		else \
			echo "WARNING: python3 is unavailable; Firefox portal preference was not configured."; \
		fi; \
	else \
		echo "No native Firefox/Firefox ESR executable detected; skipping Firefox portal preference."; \
	fi

install-file-picker: install-binaries ensure-qt-portal-themes install-gtk3-picker install-firefox-portal-preference
	@test -f portal/xlight.portal -a -f portal/org.freedesktop.impl.portal.desktop.xlight.service -a -f portal/xlight-portals.conf || { echo "ERROR: portal metadata files are missing from the source tree." >&2; exit 1; }
	@pkg-config --exists dbus-1 || { echo "ERROR: dbus-1 development files are missing; the portal backend cannot be built." >&2; exit 1; }
	install -Dm644 portal/xlight.portal "$(PORTAL_METADATA_DIR)/xlight.portal"
	install -Dm644 portal/org.freedesktop.impl.portal.desktop.xlight.service "$(PORTAL_DBUS_DIR)/org.freedesktop.impl.portal.desktop.xlight.service"
	install -Dm644 portal/xlight-portals.conf "$(PORTAL_CONFIG_DIR)/xlight-portals.conf"
	install -Dm644 xlight-session-common.sh /usr/local/lib/xlight/xlight-session-common.sh
	install -Dm755 xlight-session /usr/local/bin/xlight-session
	@SESSION_FILE="$(PORTAL_SESSION_FILE)"; \
	install -d "$(PORTAL_SESSION_DIR)"; \
	if [ -f "$$SESSION_FILE" ]; then \
	  if [ ! -f "$$SESSION_FILE.before-file-portal.bak" ]; then cp -a "$$SESSION_FILE" "$$SESSION_FILE.before-file-portal.bak"; fi; \
	  if grep -q '^Exec=' "$$SESSION_FILE"; then sed -i 's|^Exec=.*|Exec=/usr/local/bin/xlight-session|' "$$SESSION_FILE"; else printf '\nExec=/usr/local/bin/xlight-session\n' >> "$$SESSION_FILE"; fi; \
	  if grep -q '^TryExec=' "$$SESSION_FILE"; then sed -i 's|^TryExec=.*|TryExec=/usr/local/bin/xlight-session|' "$$SESSION_FILE"; else sed -i '/^\[Desktop Entry\]/a TryExec=/usr/local/bin/xlight-session' "$$SESSION_FILE"; fi; \
	  if grep -q '^DesktopNames=' "$$SESSION_FILE"; then sed -i 's|^DesktopNames=.*|DesktopNames=Xlight;|' "$$SESSION_FILE"; else sed -i '/^\[Desktop Entry\]/a DesktopNames=Xlight;' "$$SESSION_FILE"; fi; \
	else \
	  printf '[Desktop Entry]\nName=Xlight\nComment=Xlight X11 session\nExec=/usr/local/bin/xlight-session\nTryExec=/usr/local/bin/xlight-session\nType=Application\nDesktopNames=Xlight;\n' > "$$SESSION_FILE"; \
	fi; \
	echo "Installed XDG FileChooser backend and configured $$SESSION_FILE."

# This diagnostic deliberately runs at the end of the one install command.
# Runtime request routing is only testable after logging into the new session.
diagnose-file-picker: install-file-picker
	@echo
	@echo "================ Xlight FileChooser install diagnostics ================"
	@echo "xlight-files: $$(test -x /usr/local/bin/xlight-files && echo installed || echo MISSING)"
	@echo "xlight-session: $$(test -x /usr/local/bin/xlight-session && echo installed || echo MISSING)"
	@echo "GTK 3 picker module: $$(test -r /usr/local/lib/gtk-3.0/modules/libxlight-gtk-picker.so && echo installed || echo MISSING)"
	@echo "xdg-desktop-portal package: $$(dpkg-query -W -f='$${db:Status-Status}' xdg-desktop-portal 2>/dev/null || command -v xdg-desktop-portal || echo MISSING)"
	@echo "xdg-desktop-portal-gtk package: $$(dpkg-query -W -f='$${db:Status-Status}' xdg-desktop-portal-gtk 2>/dev/null || echo MISSING)"
	@echo "D-Bus development module: $$(pkg-config --modversion dbus-1 2>/dev/null || echo MISSING)"
	@echo "Backend metadata: $$(test -f "$(PORTAL_METADATA_DIR)/xlight.portal" && echo installed || echo MISSING)"
	@echo "D-Bus activation file: $$(test -f "$(PORTAL_DBUS_DIR)/org.freedesktop.impl.portal.desktop.xlight.service" && echo installed || echo MISSING)"
	@echo "Xlight portal routing: $$(grep -q 'org.freedesktop.impl.portal.FileChooser=xlight' "$(PORTAL_CONFIG_DIR)/xlight-portals.conf" && echo configured || echo MISSING)"
	@echo "Firefox portal preference: $$(python3 scripts/configure-firefox-portal.py --check >/dev/null 2>&1 && echo enabled || echo not enabled/conflicting)"
	@echo "Session Exec: $$(grep '^Exec=' "$(PORTAL_SESSION_FILE)" 2>/dev/null | tail -n1 || echo MISSING)"
	@echo "Session DesktopNames: $$(grep '^DesktopNames=' "$(PORTAL_SESSION_FILE)" 2>/dev/null | tail -n1 || echo MISSING)"
	@echo "Current install-shell XDG_CURRENT_DESKTOP: $${XDG_CURRENT_DESKTOP:-not-exported-to-sudo} (the Xlight session exports xlight)"
	@echo ""
	@echo "NEXT: log out completely, select the Xlight session, and log back in."
	@echo "Run runtime portal checks from a terminal inside that desktop user's session, not via sudo."
	@echo "Check: busctl --user status org.freedesktop.portal.Desktop"
	@echo "Check backend activation: gdbus introspect --session --dest org.freedesktop.impl.portal.desktop.xlight --object-path /org/freedesktop/portal/desktop"
	@echo "GTK 3 GtkFileChooserDialog bridge is loaded in Xlight sessions via GTK3_MODULES."
	@echo "GTK_USE_PORTAL=1 enables GtkFileChooserNative; Qt portal theme is opt-in pending repeat-open validation."
	@echo "=========================================================================="

clean:
	rm -f xlight xlight-files xlight-gtk-picker.so gtk3-picker-smoke $(PICOM_GENERATED)

.PHONY: all all-build ensure-build-deps ensure-7zip ensure-bluetooth ensure-networking ensure-sqlite ensure-dbus ensure-picom ensure-file-portal-runtime ensure-gtk3-picker-build-deps \
        install-picom-user-conf install-user-desktop build-as-user install-binaries \
        install-file-picker install-gtk3-picker install-firefox-portal-preference ensure-qt-portal-themes diagnose-file-picker install clean

gtk3-picker-smoke: tests/gtk3-picker-smoke.c | ensure-gtk3-picker-build-deps
	$(CC) $(CFLAGS) -o $@ $< $$(pkg-config --cflags --libs gtk+-3.0)
; then \
		manager=ifupdown; active=1; \
	elif command -v nmcli >/dev/null 2>&1; then \
		manager=NetworkManager; \
	elif command -v iwctl >/dev/null 2>&1; then \
		manager=iwd; \
	elif command -v connmanctl >/dev/null 2>&1; then \
		manager=ConnMan; \
	elif command -v wicked >/dev/null 2>&1; then \
		manager=Wicked; \
	elif [ -x /etc/init.d/networking ] && command -v ifquery >/dev/null 2>&1; then \
		manager=ifupdown; \
	fi; \
	need_install=0; \
	[ "$manager" != "none" ] || need_install=1; \
	command -v ip >/dev/null 2>&1 || need_install=1; \
	if [ "$need_install" -eq 1 ]; then \
		echo "Network provider: $manager; installing missing network runtime components..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			packages="iproute2"; [ "$manager" != "none" ] || packages="network-manager iproute2 wpasupplicant"; \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y $packages; \
		elif command -v pacman >/dev/null 2>&1; then \
			packages="iproute2"; [ "$manager" != "none" ] || packages="networkmanager iproute2 wpa_supplicant"; \
			$(SUDO) pacman -S --needed --noconfirm $packages; \
		elif command -v dnf >/dev/null 2>&1; then \
			packages="iproute"; [ "$manager" != "none" ] || packages="NetworkManager NetworkManager-wifi iproute wpa_supplicant"; \
			$(SUDO) dnf install -y $packages; \
		elif command -v zypper >/dev/null 2>&1; then \
			packages="iproute2"; [ "$manager" != "none" ] || packages="NetworkManager iproute2 wpa_supplicant"; \
			$(SUDO) zypper install -y $packages; \
		elif command -v apk >/dev/null 2>&1; then \
			packages="iproute2"; [ "$manager" != "none" ] || packages="networkmanager networkmanager-cli networkmanager-wifi networkmanager-openrc iproute2 wpa_supplicant"; \
			$(SUDO) apk add $packages; \
		else \
			echo "ERROR: unsupported package manager. Install a supported network manager and iproute2 manually." >&2; exit 1; \
		fi; \
	fi; \
	command -v ip >/dev/null 2>&1 || { echo "ERROR: the 'ip' command is still unavailable; install iproute2." >&2; exit 1; }; \
	if [ "$manager" = "none" ]; then manager=NetworkManager; active=0; fi; \
	if [ "$manager" = "NetworkManager" ] && ! command -v nmcli >/dev/null 2>&1; then \
		echo "ERROR: NetworkManager was selected but nmcli is unavailable after installation." >&2; exit 1; \
	fi; \
	service_unit=""; service_rc=""; \
	case "$manager" in \
		NetworkManager) service_unit="NetworkManager.service"; service_rc="networkmanager" ;; \
		iwd) service_unit="iwd.service"; service_rc="iwd" ;; \
		ConnMan) service_unit="connman.service"; service_rc="connman" ;; \
		Wicked) service_unit="wicked.service"; service_rc="wicked" ;; \
		ifupdown) service_unit="networking.service"; service_rc="networking" ;; \
	esac; \
	if [ "$active" -eq 0 ] && [ -n "$service_unit" ]; then \
		if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then \
			$(SUDO) systemctl enable "$service_unit" >/dev/null 2>&1 || echo "WARNING: could not enable $service_unit for startup."; \
			$(SUDO) systemctl start "$service_unit" >/dev/null 2>&1 || echo "WARNING: could not start $service_unit in this session."; \
		elif command -v rc-update >/dev/null 2>&1 && command -v rc-service >/dev/null 2>&1 && [ -x "/etc/init.d/$service_rc" ]; then \
			$(SUDO) rc-update add "$service_rc" default >/dev/null 2>&1 || true; \
			$(SUDO) rc-service "$service_rc" start >/dev/null 2>&1 || echo "WARNING: could not start the OpenRC $service_rc service."; \
		elif command -v service >/dev/null 2>&1; then \
			$(SUDO) service "$service_rc" start >/dev/null 2>&1 || echo "WARNING: could not start the $service_rc service."; \
		fi; \
	fi; \
	interfaces="$(ip -o link show 2>/dev/null | awk -F': ' '$2 != "lo" {print $2}')"; \
	if [ -n "$interfaces" ]; then \
		echo "Network provider '$manager' detected; iproute2 is ready and host interfaces are visible."; \
	else \
		echo "WARNING: network software is installed, but no non-loopback network interface is visible. Check the adapter, kernel driver and firmware."; \
	fi


ensure-sqlite:
	@if ! command -v sqlite3 >/dev/null 2>&1 || ! pkg-config --exists sqlite3 2>/dev/null; then \
		echo "SQLite tools/development headers not found, installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y sqlite3 libsqlite3-dev; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm sqlite; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y sqlite sqlite-devel; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y sqlite3 sqlite3-devel; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add sqlite sqlite-dev; \
		else \
			echo "Warning: install sqlite3 and its development headers manually." >&2; \
		fi; \
	fi

languages.sqlite3: language_seed.sql | ensure-sqlite
	@tmp="$@.tmp"; rm -f "$$tmp"; sqlite3 "$$tmp" < language_seed.sql && mv "$$tmp" "$@"


ensure-dbus:
	@if ! pkg-config --exists dbus-1 2>/dev/null; then \
		echo "dbus-1 development headers not found, installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y libdbus-1-dev; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm dbus; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y dbus-devel; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y dbus-1-devel; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add dbus-dev; \
		else \
			echo "Warning: install libdbus-1-dev (dbus-1) for Chrome 'Show in folder' D-Bus support." >&2; \
		fi; \
	fi


# GTK 3 compatibility module for legacy GtkFileChooserDialog applications.
# It is built as a GTK3-only module and loaded via GTK3_MODULES (never the
# GTK2/GTK3 shared GTK_MODULES variable).
xlight-gtk-picker.so: xlight_gtk_picker.c | ensure-gtk3-picker-build-deps
	$(CC) $(CFLAGS) -fPIC -shared -o $@ $< $$(pkg-config --cflags --libs gtk+-3.0 gio-2.0 gmodule-2.0)

ensure-gtk3-picker-build-deps:
	@if ! pkg-config --exists gtk+-3.0 gio-2.0 gmodule-2.0 2>/dev/null; then \
		echo "GTK 3 development files not found; installing the GTK 3 module build dependency..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y libgtk-3-dev; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm gtk3; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y gtk3-devel glib2-devel; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y gtk3-devel glib2-devel; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add gtk+3.0-dev glib-dev; \
		else \
			echo "ERROR: install GTK 3 development files (gtk+-3.0, gio-2.0, gmodule-2.0) manually." >&2; exit 1; \
		fi; \
	fi

xlight-files: ensure-7zip ensure-dbus ensure-sqlite languages.sqlite3 xlight_files.cpp $(EXPLORER_HEADERS)
	@EX_FLAGS="$(CXXFLAGS)"; EX_LIBS="$(PKG_LIBS)"; \
	if pkg-config --exists dbus-1 2>/dev/null; then \
		EX_FLAGS="$$EX_FLAGS -DHAVE_DBUS"; \
		case " $$EX_LIBS " in *" dbus-1 "*) ;; *) EX_LIBS="$$EX_LIBS dbus-1" ;; esac; \
	fi; \
	$(CXX) $$EX_FLAGS $$(pkg-config --cflags $$EX_LIBS) -o $@ xlight_files.cpp $$(pkg-config --libs $$EX_LIBS) $(SQLITE_LIBS)

ensure-picom:
	@if ! command -v picom >/dev/null 2>&1; then \
		echo "picom not found, installing..."; \
		if command -v apt-get >/dev/null 2>&1; then \
			$(SUDO) apt-get update && $(SUDO) apt-get install -y picom; \
		elif command -v pacman >/dev/null 2>&1; then \
			$(SUDO) pacman -S --needed --noconfirm picom; \
		elif command -v dnf >/dev/null 2>&1; then \
			$(SUDO) dnf install -y picom; \
		elif command -v zypper >/dev/null 2>&1; then \
			$(SUDO) zypper install -y picom; \
		elif command -v apk >/dev/null 2>&1; then \
			$(SUDO) apk add picom; \
		else \
			echo "Error: Unsupported package manager. Install picom manually." >&2; \
			exit 1; \
		fi; \
	fi

$(PICOM_GENERATED): $(PICOM_TEMPLATE) ensure-picom
	@BACKEND="glx"; \
	if ! ls /dev/dri/renderD* >/dev/null 2>&1; then \
		BACKEND="xrender"; \
	elif [ -n "$$DISPLAY" ] && command -v glxinfo >/dev/null 2>&1 && \
	     glxinfo -B 2>/dev/null | grep -qiE "llvmpipe|softpipe|swrast"; then \
		BACKEND="xrender"; \
	elif grep -qi "0x10de" /sys/class/drm/card*/device/vendor 2>/dev/null; then \
		BACKEND="glx"; \
	elif picom --help 2>&1 | grep -qw "egl"; then \
		BACKEND="egl"; \
	fi; \
	PICOM_MAJOR=$$(picom --version 2>/dev/null | sed -nE 's/.*v?([0-9]+)\..*/\1/p' | head -n1); \
	PICOM_MAJOR=$${PICOM_MAJOR:-0}; \
	echo "Detected picom backend: $$BACKEND (picom major version: $$PICOM_MAJOR)"; \
	if [ "$$PICOM_MAJOR" -ge 12 ]; then \
		sed -E "s|^backend[[:space:]]*=.*|backend = \"$$BACKEND\";|" $(PICOM_TEMPLATE) > $@; \
	else \
		echo "Note: picom < 12 detected; stripping v12+ minimize/restore animations."; \
		sed -E -e "s|^backend[[:space:]]*=.*|backend = \"$$BACKEND\";|" \
		       -e "/^#@ANIM_BEGIN/,/^#@ANIM_END/d" $(PICOM_TEMPLATE) > $@; \
	fi

install-picom-user-conf: $(PICOM_GENERATED)
	@if [ "$$(id -u)" -eq 0 ]; then \
		install -d -o $(TARGET_USER) -m 755 "$(dir $(PICOM_USER_CONF))"; \
		install -Dm644 -o $(TARGET_USER) $(PICOM_GENERATED) "$(PICOM_USER_CONF)"; \
	else \
		mkdir -p "$(dir $(PICOM_USER_CONF))"; \
		cp $(PICOM_GENERATED) "$(PICOM_USER_CONF)"; \
	fi
	@echo "Installed user picom config to $(PICOM_USER_CONF)"

install-user-desktop: xlight-files.desktop
	@if [ "$$(id -u)" -eq 0 ]; then \
		install -d -o $(TARGET_USER) -m 755 "$(USER_APPS_DIR)"; \
		sed "s|^Exec=xlight-files|Exec=$(CURDIR)/xlight-files|" xlight-files.desktop > "$(USER_APPS_DIR)/xlight-files.desktop"; \
		chown $(TARGET_USER) "$(USER_APPS_DIR)/xlight-files.desktop"; \
	else \
		mkdir -p "$(USER_APPS_DIR)"; \
		sed "s|^Exec=xlight-files|Exec=$(CURDIR)/xlight-files|" xlight-files.desktop > "$(USER_APPS_DIR)/xlight-files.desktop"; \
	fi
	@if command -v xdg-mime >/dev/null 2>&1; then \
		if [ "$$(id -u)" -eq 0 ]; then \
			su -s /bin/sh $(TARGET_USER) -c "xdg-mime default xlight-files.desktop inode/directory" 2>/dev/null || true; \
		else \
			xdg-mime default xlight-files.desktop inode/directory 2>/dev/null || true; \
		fi; \
	fi
	@if pkg-config --exists dbus-1 2>/dev/null; then \
		mkdir -p "$(USER_DBUS_DIR)"; \
		printf "[D-BUS Service]\nName=org.freedesktop.FileManager1\nExec=$(CURDIR)/xlight-files --dbus-service\n" > "$(USER_DBUS_DIR)/org.freedesktop.FileManager1.service"; \
	fi

# The normal application install and the XDG FileChooser registration are
# intentionally one operation: users run only `sudo make install`.
install: diagnose-file-picker
	@echo
	@echo "Xlight application and native FileChooser installation finished."
	@echo "Log out completely, choose the Xlight session, then log back in."
	@echo "After login, the XDG Desktop Portal will route supported FileChooser clients to Xlight."

build-as-user: ensure-build-deps ensure-file-portal-runtime ensure-gtk3-picker-build-deps
	@test "$$(id -u)" -eq 0 || { echo "ERROR: run the complete install with: sudo make install" >&2; exit 1; }
	@if [ "$(TARGET_USER)" = root ]; then \
	  $(MAKE) -C "$(CURDIR)" all; \
	elif command -v runuser >/dev/null 2>&1; then \
	  runuser -u "$(TARGET_USER)" -- env -u SUDO_USER $(MAKE) -C "$(CURDIR)" all; \
	else \
	  su -s /bin/sh "$(TARGET_USER)" -c 'cd "$(CURDIR)" && env -u SUDO_USER make all'; \
	fi

install-binaries: build-as-user
	@test "$$(id -u)" -eq 0 || { echo "ERROR: run this target through: sudo make install" >&2; exit 1; }
	install -d /usr/local/share/xlight
	install -Dm644 languages.sqlite3 /usr/local/share/xlight/languages.sqlite3
	install -Dm755 xlight /usr/local/bin/xlight
	install -Dm755 xlight-files /usr/local/bin/xlight-files
	install -Dm644 xlight-files.desktop /usr/local/share/applications/xlight-files.desktop
	@if [ -f "$(USER_APPS_DIR)/xlight-files.desktop" ]; then install -Dm644 xlight-files.desktop "$(USER_APPS_DIR)/xlight-files.desktop"; fi
	@if pkg-config --exists dbus-1 2>/dev/null; then install -d /usr/local/share/dbus-1/services; printf "[D-BUS Service]\nName=org.freedesktop.FileManager1\nExec=/usr/local/bin/xlight-files --dbus-service\n" > /usr/local/share/dbus-1/services/org.freedesktop.FileManager1.service; fi
	install -Dm644 $(PICOM_GENERATED) /etc/xdg/picom.conf

# The portal frontend and GTK backend are runtime components, not C++ link
# dependencies. Install them automatically as part of `sudo make install`.
ensure-file-portal-runtime:
	@test "$$(id -u)" -eq 0 || { echo "ERROR: run: sudo make install" >&2; exit 1; }
	@missing=0; \
	for pkg in xdg-desktop-portal xdg-desktop-portal-gtk; do \
	  installed=0; \
	  if command -v dpkg-query >/dev/null 2>&1; then \
	    dpkg-query -W -f='$${db:Status-Status}' "$$pkg" 2>/dev/null | grep -qx installed && installed=1; \
	  elif command -v pacman >/dev/null 2>&1; then \
	    pacman -Q "$$pkg" >/dev/null 2>&1 && installed=1; \
	  elif command -v rpm >/dev/null 2>&1; then \
	    rpm -q "$$pkg" >/dev/null 2>&1 && installed=1; \
	  elif command -v apk >/dev/null 2>&1; then \
	    apk info -e "$$pkg" >/dev/null 2>&1 && installed=1; \
	  else \
	    command -v xdg-desktop-portal >/dev/null 2>&1 && installed=1; \
	  fi; \
	  if [ "$$installed" -ne 1 ]; then echo "Missing runtime package: $$pkg"; missing=1; fi; \
	done; \
	if [ "$$missing" -eq 1 ]; then \
	  echo "Installing XDG portal runtime dependencies..."; \
	  if command -v apt-get >/dev/null 2>&1; then \
	    apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v pacman >/dev/null 2>&1; then \
	    pacman -S --needed --noconfirm xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v dnf >/dev/null 2>&1; then \
	    dnf install -y xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v zypper >/dev/null 2>&1; then \
	    zypper install -y xdg-desktop-portal xdg-desktop-portal-gtk; \
	  elif command -v apk >/dev/null 2>&1; then \
	    apk add xdg-desktop-portal xdg-desktop-portal-gtk; \
	  else \
	    echo "ERROR: unsupported package manager; install xdg-desktop-portal and xdg-desktop-portal-gtk manually." >&2; exit 1; \
	  fi; \
	else echo "XDG portal runtime packages are already installed."; fi


# Qt 5/6 provide platform-theme plugins that can delegate native file dialogs
# to XDG portals. Installing them makes this adapter available without forcing
# QT_QPA_PLATFORMTHEME globally (which can change the rest of Qt's appearance).
ensure-qt-portal-themes:
	@if command -v apt-get >/dev/null 2>&1; then \
	  for pkg in qt5-xdgdesktopportal-platformtheme qt6-xdgdesktopportal-platformtheme; do \
	    if apt-cache show "$$pkg" >/dev/null 2>&1; then \
	      if ! dpkg-query -W -f='$${db:Status-Status}' "$$pkg" 2>/dev/null | grep -qx installed; then \
	        echo "Installing optional Qt portal adapter: $$pkg"; \
	        DEBIAN_FRONTEND=noninteractive apt-get install -y "$$pkg" || exit $$?; \
	      fi; \
	    else \
	      echo "Qt portal adapter not available in configured repositories: $$pkg"; \
	    fi; \
	  done; \
	else \
	  echo "Qt portal theme packages are not auto-installed on this package manager."; \
	fi

# Install all activation metadata and bind the Xlight desktop session identity.
install-gtk3-picker: xlight-gtk-picker.so
	install -Dm755 xlight-gtk-picker.so /usr/local/lib/gtk-3.0/modules/libxlight-gtk-picker.so

install-firefox-portal-preference:
	@if command -v firefox-esr >/dev/null 2>&1 || command -v firefox >/dev/null 2>&1; then \
		if command -v python3 >/dev/null 2>&1; then \
			python3 scripts/configure-firefox-portal.py || echo "WARNING: Firefox has an existing or invalid portal policy; see the message above."; \
		else \
			echo "WARNING: python3 is unavailable; Firefox portal preference was not configured."; \
		fi; \
	else \
		echo "No native Firefox/Firefox ESR executable detected; skipping Firefox portal preference."; \
	fi

install-file-picker: install-binaries ensure-qt-portal-themes install-gtk3-picker install-firefox-portal-preference
	@test -f portal/xlight.portal -a -f portal/org.freedesktop.impl.portal.desktop.xlight.service -a -f portal/xlight-portals.conf || { echo "ERROR: portal metadata files are missing from the source tree." >&2; exit 1; }
	@pkg-config --exists dbus-1 || { echo "ERROR: dbus-1 development files are missing; the portal backend cannot be built." >&2; exit 1; }
	install -Dm644 portal/xlight.portal "$(PORTAL_METADATA_DIR)/xlight.portal"
	install -Dm644 portal/org.freedesktop.impl.portal.desktop.xlight.service "$(PORTAL_DBUS_DIR)/org.freedesktop.impl.portal.desktop.xlight.service"
	install -Dm644 portal/xlight-portals.conf "$(PORTAL_CONFIG_DIR)/xlight-portals.conf"
	install -Dm644 xlight-session-common.sh /usr/local/lib/xlight/xlight-session-common.sh
	install -Dm755 xlight-session /usr/local/bin/xlight-session
	@SESSION_FILE="$(PORTAL_SESSION_FILE)"; \
	install -d "$(PORTAL_SESSION_DIR)"; \
	if [ -f "$$SESSION_FILE" ]; then \
	  if [ ! -f "$$SESSION_FILE.before-file-portal.bak" ]; then cp -a "$$SESSION_FILE" "$$SESSION_FILE.before-file-portal.bak"; fi; \
	  if grep -q '^Exec=' "$$SESSION_FILE"; then sed -i 's|^Exec=.*|Exec=/usr/local/bin/xlight-session|' "$$SESSION_FILE"; else printf '\nExec=/usr/local/bin/xlight-session\n' >> "$$SESSION_FILE"; fi; \
	  if grep -q '^TryExec=' "$$SESSION_FILE"; then sed -i 's|^TryExec=.*|TryExec=/usr/local/bin/xlight-session|' "$$SESSION_FILE"; else sed -i '/^\[Desktop Entry\]/a TryExec=/usr/local/bin/xlight-session' "$$SESSION_FILE"; fi; \
	  if grep -q '^DesktopNames=' "$$SESSION_FILE"; then sed -i 's|^DesktopNames=.*|DesktopNames=Xlight;|' "$$SESSION_FILE"; else sed -i '/^\[Desktop Entry\]/a DesktopNames=Xlight;' "$$SESSION_FILE"; fi; \
	else \
	  printf '[Desktop Entry]\nName=Xlight\nComment=Xlight X11 session\nExec=/usr/local/bin/xlight-session\nTryExec=/usr/local/bin/xlight-session\nType=Application\nDesktopNames=Xlight;\n' > "$$SESSION_FILE"; \
	fi; \
	echo "Installed XDG FileChooser backend and configured $$SESSION_FILE."

# This diagnostic deliberately runs at the end of the one install command.
# Runtime request routing is only testable after logging into the new session.
diagnose-file-picker: install-file-picker
	@echo
	@echo "================ Xlight FileChooser install diagnostics ================"
	@echo "xlight-files: $$(test -x /usr/local/bin/xlight-files && echo installed || echo MISSING)"
	@echo "xlight-session: $$(test -x /usr/local/bin/xlight-session && echo installed || echo MISSING)"
	@echo "GTK 3 picker module: $$(test -r /usr/local/lib/gtk-3.0/modules/libxlight-gtk-picker.so && echo installed || echo MISSING)"
	@echo "xdg-desktop-portal package: $$(dpkg-query -W -f='$${db:Status-Status}' xdg-desktop-portal 2>/dev/null || command -v xdg-desktop-portal || echo MISSING)"
	@echo "xdg-desktop-portal-gtk package: $$(dpkg-query -W -f='$${db:Status-Status}' xdg-desktop-portal-gtk 2>/dev/null || echo MISSING)"
	@echo "D-Bus development module: $$(pkg-config --modversion dbus-1 2>/dev/null || echo MISSING)"
	@echo "Backend metadata: $$(test -f "$(PORTAL_METADATA_DIR)/xlight.portal" && echo installed || echo MISSING)"
	@echo "D-Bus activation file: $$(test -f "$(PORTAL_DBUS_DIR)/org.freedesktop.impl.portal.desktop.xlight.service" && echo installed || echo MISSING)"
	@echo "Xlight portal routing: $$(grep -q 'org.freedesktop.impl.portal.FileChooser=xlight' "$(PORTAL_CONFIG_DIR)/xlight-portals.conf" && echo configured || echo MISSING)"
	@echo "Firefox portal preference: $$(python3 scripts/configure-firefox-portal.py --check >/dev/null 2>&1 && echo enabled || echo not enabled/conflicting)"
	@echo "Session Exec: $$(grep '^Exec=' "$(PORTAL_SESSION_FILE)" 2>/dev/null | tail -n1 || echo MISSING)"
	@echo "Session DesktopNames: $$(grep '^DesktopNames=' "$(PORTAL_SESSION_FILE)" 2>/dev/null | tail -n1 || echo MISSING)"
	@echo "Current install-shell XDG_CURRENT_DESKTOP: $${XDG_CURRENT_DESKTOP:-not-exported-to-sudo} (the Xlight session exports xlight)"
	@echo ""
	@echo "NEXT: log out completely, select the Xlight session, and log back in."
	@echo "Run runtime portal checks from a terminal inside that desktop user's session, not via sudo."
	@echo "Check: busctl --user status org.freedesktop.portal.Desktop"
	@echo "Check backend activation: gdbus introspect --session --dest org.freedesktop.impl.portal.desktop.xlight --object-path /org/freedesktop/portal/desktop"
	@echo "GTK 3 GtkFileChooserDialog bridge is loaded in Xlight sessions via GTK3_MODULES."
	@echo "GTK_USE_PORTAL=1 enables GtkFileChooserNative; Qt portal theme is opt-in pending repeat-open validation."
	@echo "=========================================================================="

clean:
	rm -f xlight xlight-files xlight-gtk-picker.so gtk3-picker-smoke $(PICOM_GENERATED)

.PHONY: all all-build ensure-build-deps ensure-7zip ensure-bluetooth ensure-networking ensure-sqlite ensure-dbus ensure-picom ensure-file-portal-runtime ensure-gtk3-picker-build-deps \
        install-picom-user-conf install-user-desktop build-as-user install-binaries \
        install-file-picker install-gtk3-picker install-firefox-portal-preference ensure-qt-portal-themes diagnose-file-picker install clean

gtk3-picker-smoke: tests/gtk3-picker-smoke.c | ensure-gtk3-picker-build-deps
	$(CC) $(CFLAGS) -o $@ $< $$(pkg-config --cflags --libs gtk+-3.0)
