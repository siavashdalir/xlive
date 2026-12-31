#!/bin/sh
# select-picom-backend.sh - Device-agnostic Picom backend selection (build-time and runtime).
#
# Usage:
#   sh scripts/select-picom-backend.sh --print [--verbose]
#   sh scripts/select-picom-backend.sh --apply [--template PATH] [--verbose] [TARGET_CONF]
#
# Environment overrides:
#   XLIGHT_PICOM_BACKEND=xrender|glx|egl   Explicit operator backend override
#   XLIGHT_PICOM_KEEP_CONFIG=1             Skip modifying TARGET_CONF in --apply mode

set -u

mode=""
verbose=0
template=""
target=""

while [ "$#" -gt 0 ]; do
    case "$1" in
        --print) mode="print" ;;
        --apply) mode="apply" ;;
        --verbose) verbose=1 ;;
        --template)
            [ "$#" -ge 2 ] || { echo "select-picom-backend: --template requires a path" >&2; exit 2; }
            shift
            template="$1"
            ;;
        -h|--help)
            echo "Usage: $0 --print [--verbose] | --apply [--template PATH] [--verbose] [TARGET_CONF]"
            exit 0
            ;;
        -*)
            echo "select-picom-backend: unknown option '$1'" >&2
            exit 2
            ;;
        *)
            target="$1"
            ;;
    esac
    shift
done

[ -n "$mode" ] || { echo "select-picom-backend: specify --print or --apply" >&2; exit 2; }

backend="xrender"
reason="safe fallback"
req_backend="${XLIGHT_PICOM_BACKEND:-}"

if [ -n "$req_backend" ]; then
    case "$req_backend" in
        xrender|glx)
            backend="$req_backend"
            reason="XLIGHT_PICOM_BACKEND override"
            ;;
        egl)
            if command -v picom >/dev/null 2>&1 && picom --help 2>&1 | grep -qw "egl"; then
                backend="egl"
                reason="XLIGHT_PICOM_BACKEND override"
            else
                echo "WARNING: installed picom does not advertise EGL; falling back to xrender." >&2
                backend="xrender"
                reason="EGL not advertised by installed picom"
            fi
            ;;
        *)
            echo "WARNING: ignoring unknown XLIGHT_PICOM_BACKEND='$req_backend'; continuing auto-detection." >&2
            req_backend=""
            ;;
    esac
fi

if [ -z "$req_backend" ]; then
    has_render=0
    for node in /dev/dri/renderD*; do
        if [ -c "$node" ]; then
            has_render=1
            break
        fi
    done

    if [ "$has_render" -eq 0 ]; then
        backend="xrender"
        reason="no /dev/dri/renderD* character device"
    elif [ -n "${DISPLAY:-}" ] && command -v glxinfo >/dev/null 2>&1 && command -v timeout >/dev/null 2>&1; then
        glx_out="$(timeout 3s glxinfo -B 2>/dev/null)"
        glx_rc=$?
        if [ "$glx_rc" -ne 0 ]; then
            backend="xrender"
            reason="glxinfo failed or timed out"
        elif printf '%s\n' "$glx_out" | grep -qiE "llvmpipe|softpipe|swrast|lavapipe|swiftshader"; then
            backend="xrender"
            reason="glxinfo reported software renderer"
        elif printf '%s\n' "$glx_out" | grep -qi "direct rendering:[[:space:]]*yes" &&
             printf '%s\n' "$glx_out" | grep -qi "OpenGL renderer string:[[:space:]]*[^[:space:]]"; then
            backend="glx"
            reason="validated hardware direct GLX on active DISPLAY"
        else
            backend="xrender"
            reason="glxinfo did not confirm direct hardware GLX"
        fi
    else
        backend="xrender"
        reason="active DISPLAY, glxinfo, or timeout unavailable; GLX runtime unvalidated"
    fi
fi

picom_major=""
if command -v picom >/dev/null 2>&1; then
    picom_major="$(picom --version 2>/dev/null | sed -nE 's/.*v?([0-9]+)\..*/\1/p' | head -n1)"
fi
picom_major="${picom_major:-0}"

if [ "$verbose" -eq 1 ]; then
    printf 'Selected picom backend: %s (%s; picom major version: %s)\n' \
        "$backend" "$reason" "$picom_major" >&2
fi

if [ "$mode" = "print" ]; then
    printf '%s\n' "$backend"
    exit 0
fi

# --apply mode
if [ "${XLIGHT_PICOM_KEEP_CONFIG:-0}" = "1" ]; then
    [ "$verbose" -eq 1 ] && printf 'Keeping existing picom config (XLIGHT_PICOM_KEEP_CONFIG=1).\n' >&2
    exit 0
fi

if [ -z "$target" ]; then
    cfg_base="${XDG_CONFIG_HOME:-${HOME:-}/.config}"
    [ -n "$cfg_base" ] || { echo "WARNING: cannot resolve picom config directory." >&2; exit 0; }
    target="$cfg_base/picom/picom.conf"
fi

if [ -L "$target" ]; then
    echo "WARNING: refusing to modify symlinked picom config '$target'." >&2
    exit 0
fi

target_dir="$(dirname -- "$target")"

if [ ! -e "$target" ]; then
    [ -n "$template" ] && [ -r "$template" ] || exit 0
    mkdir -p "$target_dir" 2>/dev/null || exit 0
    tmp="$(mktemp "$target_dir/.picom.conf.XXXXXX")" || exit 0
    if [ "$picom_major" -ge 12 ]; then
        sed -E "s|^backend[[:space:]]*=.*|backend = \"$backend\";|" "$template" > "$tmp" || { rm -f "$tmp"; exit 1; }
    else
        sed -E -e "s|^backend[[:space:]]*=.*|backend = \"$backend\";|" \
               -e "/^#@ANIM_BEGIN/,/^#@ANIM_END/d" "$template" > "$tmp" || { rm -f "$tmp"; exit 1; }
    fi
    chmod 0644 "$tmp" 2>/dev/null || true
    mv -f "$tmp" "$target" || { rm -f "$tmp"; exit 1; }
    exit 0
fi

[ -f "$target" ] || { echo "WARNING: '$target' is not a regular file; skipping." >&2; exit 0; }

# Update only an existing backend directive; leave custom configs without one untouched.
grep -qE '^[[:space:]]*backend[[:space:]]*=' "$target" || exit 0
current_backend="$(sed -nE 's/^[[:space:]]*backend[[:space:]]*=[[:space:]]*"?([A-Za-z0-9_-]+)"?.*/\1/p' "$target" | tail -n1)"
if [ "$current_backend" = "$backend" ]; then
    exit 0
fi

tmp="$(mktemp "$target_dir/.picom.conf.XXXXXX")" || exit 0
sed -E "s|^([[:space:]]*backend[[:space:]]*=[[:space:]]*).*|\1\"$backend\";|" "$target" > "$tmp" || { rm -f "$tmp"; exit 1; }
chmod --reference="$target" "$tmp" 2>/dev/null || chmod 0644 "$tmp" 2>/dev/null || true
mv -f "$tmp" "$target" || { rm -f "$tmp"; exit 1; }
exit 0