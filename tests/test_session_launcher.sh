#!/bin/sh
# Regression test for xlight-session-common.sh startup and failure reporting.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
mkdir -p "$TMP/bin" "$TMP/home"

cat > "$TMP/bin/dbus-run-session" <<'EOF'
#!/bin/sh
[ -n "${DBUS_RUN_SESSION_MARKER:-}" ] && : > "$DBUS_RUN_SESSION_MARKER"
[ "${1:-}" = "--" ] && shift
exec "$@"
EOF
cat > "$TMP/bin/fake-xlight" <<'EOF'
#!/bin/sh
printf '%s\n' "fake xlight started"
printf '%s\n' "mock xlight startup diagnostic" >&2
exit 17
EOF
cat > "$TMP/bin/sleep" <<'EOF'
#!/bin/sh
# Keep the retry test fast.
exit 0
EOF
chmod +x "$TMP/bin/dbus-run-session" "$TMP/bin/fake-xlight" "$TMP/bin/sleep"

set +e
OUTPUT=$(env -i \
    PATH="$TMP/bin:/usr/bin:/bin" \
    HOME="$TMP/home" \
    XDG_STATE_HOME="$TMP/state" \
    XDG_RUNTIME_DIR="$TMP/no-runtime-dir" \
    DISPLAY=:99 \
    XLIGHT_PICOM_AUTOSTART=0 \
    sh -c '. "$1"; xlight_session_run "$2"' \
       sh "$ROOT/xlight-session-common.sh" "$TMP/bin/fake-xlight" 2>&1)
STATUS=$?
set -e

[ "$STATUS" -eq 17 ] || {
    printf 'expected status 17, got %s\n%s\n' "$STATUS" "$OUTPUT" >&2
    exit 1
}
case "$OUTPUT" in
    *"no session bus; starting Xlight directly"*) ;;
    *) printf 'direct no-bus launch was not announced:\n%s\n' "$OUTPUT" >&2; exit 1 ;;
esac
case "$OUTPUT" in
    *"mock xlight startup diagnostic"*) ;;
    *) printf 'Xlight startup output was hidden:\n%s\n' "$OUTPUT" >&2; exit 1 ;;
esac
case "$OUTPUT" in
    *"failed with status 17 after 3 attempts"*) ;;
    *) printf 'failure summary was not reported:\n%s\n' "$OUTPUT" >&2; exit 1 ;;
esac

LOG="$TMP/state/xlight/session.log"
[ -f "$LOG" ] || { echo "session log was not created" >&2; exit 1; }
[ "$(grep -c 'attempt [123]:' "$LOG")" -eq 3 ] || {
    echo "expected exactly three logged attempts" >&2
    cat "$LOG" >&2
    exit 1
}
grep -q 'private_dbus=0' "$LOG"
if grep -q 'private D-Bus session' "$LOG"; then
    echo "private D-Bus must not be enabled by default" >&2
    exit 1
fi
grep -q 'mock xlight startup diagnostic' "$LOG"

# A successful no-bus launch must execute the binary directly, preserve
# arguments, and must not invoke dbus-run-session.
cat > "$TMP/bin/fake-success" <<'EOF'
#!/bin/sh
printf 'SUCCESS_ARGS=%s|%s\n' "${1:-}" "${2:-}"
printf 'SUCCESS_DBUS=%s\n' "${DBUS_SESSION_BUS_ADDRESS:-unset}"
exit 0
EOF
chmod +x "$TMP/bin/fake-success"
SUCCESS_OUTPUT=$(env -i \
    PATH="$TMP/bin:/usr/bin:/bin" \
    HOME="$TMP/home" \
    XDG_STATE_HOME="$TMP/success-state" \
    XDG_RUNTIME_DIR="$TMP/no-runtime-dir" \
    DBUS_RUN_SESSION_MARKER="$TMP/bin/dbus-run-session.called" \
    DISPLAY=:99 \
    XLIGHT_PICOM_AUTOSTART=0 \
    sh -c '. "$1"; xlight_session_run "$2" "argument one" "argument two"' \
       sh "$ROOT/xlight-session-common.sh" "$TMP/bin/fake-success" 2>&1)
case "$SUCCESS_OUTPUT" in
    *"SUCCESS_ARGS=argument one|argument two"*) ;;
    *) printf 'launcher did not preserve command arguments:\n%s\n' "$SUCCESS_OUTPUT" >&2; exit 1 ;;
esac
case "$SUCCESS_OUTPUT" in
    *"SUCCESS_DBUS=unset"*) ;;
    *) printf 'launcher unexpectedly injected a private D-Bus address:\n%s\n' "$SUCCESS_OUTPUT" >&2; exit 1 ;;
esac
[ ! -f "$TMP/bin/dbus-run-session.called" ] || {
    echo "dbus-run-session was invoked without explicit opt-in" >&2
    exit 1
}

# An unwritable state directory/log must not abort startup. /proc is
# intentionally unwritable for an unprivileged test runner.
UNLOGGED_OUTPUT=$(env -i \
    PATH="$TMP/bin:/usr/bin:/bin" \
    HOME="$TMP/home" \
    XDG_STATE_HOME="/proc/xlight-session-test-state" \
    XDG_RUNTIME_DIR="$TMP/no-runtime-dir" \
    DBUS_RUN_SESSION_MARKER="$TMP/bin/dbus-run-session.called" \
    DISPLAY=:99 \
    XLIGHT_PICOM_AUTOSTART=0 \
    sh -c '. "$1"; xlight_session_run "$2" "logless startup"' \
       sh "$ROOT/xlight-session-common.sh" "$TMP/bin/fake-success" 2>&1)
case "$UNLOGGED_OUTPUT" in
    *"session log is not writable"*) ;;
    *) printf 'unwritable log fallback was not reported:\n%s\n' "$UNLOGGED_OUTPUT" >&2; exit 1 ;;
esac
case "$UNLOGGED_OUTPUT" in
    *"SUCCESS_ARGS=logless startup|"*) ;;
    *) printf 'unwritable log prevented Xlight startup:\n%s\n' "$UNLOGGED_OUTPUT" >&2; exit 1 ;;
esac


# Picom must be initialized with the user's config before the Xlight process.
mkdir -p "$TMP/picom-bin" "$TMP/picom-config/picom"
printf '%s\n' '# test picom config' > "$TMP/picom-config/picom/picom.conf"
cat > "$TMP/picom-bin/pgrep" <<'EOF'
#!/bin/sh
# Simulate no existing Picom process.
exit 1
EOF
cat > "$TMP/picom-bin/picom" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" > "$PICOM_ARGS_FILE"
: > "$PICOM_MARKER"
exit 0
EOF
cat > "$TMP/picom-bin/fake-xlight" <<'EOF'
#!/bin/sh
[ -f "$PICOM_MARKER" ] || {
    echo "Xlight started before Picom initialized" >&2
    exit 90
}
printf '%s\n' "Xlight started after Picom"
exit 0
EOF
chmod +x "$TMP/picom-bin/pgrep" "$TMP/picom-bin/picom" "$TMP/picom-bin/fake-xlight"
PICOM_OUTPUT=$(env -i \
    PATH="$TMP/picom-bin:/usr/bin:/bin" \
    HOME="$TMP/home" \
    XDG_CONFIG_HOME="$TMP/picom-config" \
    XDG_STATE_HOME="$TMP/picom-state" \
    XDG_RUNTIME_DIR="$TMP/no-runtime-dir" \
    PICOM_ARGS_FILE="$TMP/picom-args" \
    PICOM_MARKER="$TMP/picom-started" \
    XLIGHT_DISABLE_AUDIO_AUTOSTART=1 \
    DISPLAY=:99 \
    sh -c '. "$1"; xlight_session_run "$2"' \
       sh "$ROOT/xlight-session-common.sh" "$TMP/picom-bin/fake-xlight" 2>&1)
grep -q -- '--config .*picom.conf --daemon' "$TMP/picom-args" || {
    printf 'Picom was not started with the selected config and daemon mode:\n' >&2
    cat "$TMP/picom-args" >&2
    exit 1
}
case "$PICOM_OUTPUT" in
    *"Xlight started after Picom"*) ;;
    *) printf 'Xlight did not start after Picom initialization:\n%s\n' "$PICOM_OUTPUT" >&2; exit 1 ;;
esac


# The development launcher must resolve its own source tree when invoked
# by its bare command name through PATH from an unrelated working directory.
mkdir -p "$TMP/source-tree" "$TMP/elsewhere"
cat > "$TMP/source-tree/xlight-session-common.sh" <<'EOF'
xlight_session_run() {
    printf 'RESOLVED_BINARY=%s\n' "$1"
}
EOF
cat > "$TMP/source-tree/xlight" <<'EOF'
#!/bin/sh
exit 0
EOF
chmod +x "$TMP/source-tree/xlight"
cp "$ROOT/xlight-session-dev" "$TMP/source-tree/xlight-session-dev"
PATH_TEST_OUTPUT=$(cd "$TMP/elsewhere" && env \
    PATH="$TMP/source-tree:/usr/bin:/bin" \
    HOME="$TMP/home" \
    sh -c 'xlight-session-dev')
case "$PATH_TEST_OUTPUT" in
    "RESOLVED_BINARY=$TMP/source-tree/xlight") ;;
    *) printf 'PATH-invoked development launcher resolved the wrong binary:\n%s\n' "$PATH_TEST_OUTPUT" >&2; exit 1 ;;
esac

printf '%s\\n' "session launcher regression test passed"
