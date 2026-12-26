#!/bin/sh
# Regression test for xlight-session-common.sh startup and failure reporting.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
mkdir -p "$TMP/bin" "$TMP/home"

cat > "$TMP/bin/dbus-run-session" <<'EOF'
#!/bin/sh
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
    sh -c '. "$1"; xlight_session_run "$2"' \
       sh "$ROOT/xlight-session-common.sh" "$TMP/bin/fake-xlight" 2>&1)
STATUS=$?
set -e

[ "$STATUS" -eq 17 ] || {
    printf 'expected status 17, got %s\n%s\n' "$STATUS" "$OUTPUT" >&2
    exit 1
}
case "$OUTPUT" in
    *"private D-Bus session"*) ;;
    *) printf 'private D-Bus fallback was not announced:\n%s\n' "$OUTPUT" >&2; exit 1 ;;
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
grep -q 'private_dbus=1' "$LOG"
grep -q 'mock xlight startup diagnostic' "$LOG"

printf '%s\n' "session launcher regression test passed"
