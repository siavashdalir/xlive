#!/bin/sh
# Read-only Xlive graphics inventory and optional integration status.
# This target never installs packages, changes drivers, edits ACLs, or sets GPU env vars.
set -u

echo "=== Xlive Graphics Status (read-only) ==="
echo "-- DRM nodes --"
if [ -d /dev/dri ]; then
    ls -l /dev/dri/ 2>/dev/null || echo "Cannot list /dev/dri"
else
    echo "/dev/dri is not present"
fi

echo "-- PCI graphics controllers --"
found=0
for dev in /sys/bus/pci/devices/*; do
    [ -r "$dev/class" ] || continue
    cls=$(cat "$dev/class" 2>/dev/null || true)
    case "$cls" in
        0x03*|03*)
            found=1
            addr=$(basename "$dev")
            vendor=$(cat "$dev/vendor" 2>/dev/null || echo unknown)
            device=$(cat "$dev/device" 2>/dev/null || echo unknown)
            driver=unbound
            [ -L "$dev/driver" ] && driver=$(basename "$(readlink "$dev/driver" 2>/dev/null)")
            echo "$addr vendor=$vendor device=$device driver=$driver"
            ;;
    esac
done
[ "$found" -eq 1 ] || echo "No PCI graphics controllers found"

echo "-- switcheroo-control --"
if command -v switcherooctl >/dev/null 2>&1; then
    if command -v timeout >/dev/null 2>&1; then
        timeout 2s switcherooctl list 2>&1 || echo "switcherooctl query failed or timed out"
    else
        echo "switcherooctl present; timeout utility unavailable, query skipped"
    fi
else
    echo "switcherooctl not installed (optional)"
fi

echo "-- Optional capability tools --"
for tool in glxinfo eglinfo vulkaninfo vainfo clinfo; do
    command -v "$tool" >/dev/null 2>&1 && echo "$tool: present" || echo "$tool: missing (optional)"
done

echo "-- Compositor --"
uid=$(id -u 2>/dev/null || printf 0)
picom_running=0
if command -v pgrep >/dev/null 2>&1; then
    for pid in $(pgrep -u "$uid" -x picom 2>/dev/null); do
        if [ -z "${DISPLAY:-}" ]; then
            picom_running=1
            break
        fi
        if [ -r "/proc/$pid/environ" ] &&
           tr '\0' '\n' < "/proc/$pid/environ" 2>/dev/null |
               grep -Fxq "DISPLAY=$DISPLAY"; then
            picom_running=1
            break
        fi
    done
fi
if [ "$picom_running" -eq 1 ]; then
    echo "picom is running for this user/display"
else
    echo "picom is not running for this user/display or process status is unavailable"
fi
