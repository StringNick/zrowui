#!/bin/sh
# Tries pkg/secrets against a real GNOME Keyring and against one that plays the person, on Linux: tools/linux/secrets_check.sh
#
# Everything is thrown away: a bus, a home and a keyring of its own, a clean environment, no display. It never reaches the keyring of whoever is logged in:
# the bus is made here with a configuration that starts nothing, and each daemon is checked to be on it.
#
# Needs dbus-run-session, gnome-keyring-daemon, python3 with dbus and gi, and Blood. PROGRAM=path tries a built app/secrets_check instead.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if [ "${1:-}" != inside ]; then
    T=$(mktemp -d "${TMPDIR:-/tmp}/zrowui-secrets.XXXXXX")
    trap 'rm -rf "$T"' EXIT
    trap 'exit 1' INT TERM
    mkdir -m 700 "$T/home" "$T/run" "$T/tmp"
    if [ -z "${PROGRAM:-}" ]; then
        cd "$HERE/../.."
        # The C ABI once took a secret and never answered. The address leads nowhere, so this reaches nobody's keyring either.
        DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent blood test pkg/root_abi/os_secrets_tests.blood
        blood build app/secrets_check --dev -o "$T/check" >&2
        PROGRAM=$T/check
    fi
    cat >"$T/bus.conf" <<CONF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <listen>unix:dir=$T/run</listen>
  <policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy>
</busconfig>
CONF
    env -i PATH="$PATH" HOME="$T/home" TMPDIR="$T/tmp" LANG=C.UTF-8 XDG_RUNTIME_DIR="$T/run" XDG_CONFIG_HOME="$T/home/.config" XDG_DATA_HOME="$T/home/.local/share" \
        XDG_CACHE_HOME="$T/home/.cache" T="$T" PROGRAM="$PROGRAM" ZROWUI_THROWAWAY_STORE=yes \
        dbus-run-session --config-file="$T/bus.conf" -- sh "$HERE/secrets_check.sh" inside
    exit
fi

# ---- On the bus of our own ----

case "$DBUS_SESSION_BUS_ADDRESS" in unix:path="$T"/run/*) ;; *) echo "not our bus: $DBUS_SESSION_BUS_ADDRESS" >&2; exit 1 ;; esac
PID=
BAD=0
stop() { [ -z "$PID" ] || { kill "$PID" 2>/dev/null || true; wait "$PID" 2>/dev/null || true; PID=; }; }
trap stop EXIT
trap 'exit 1' INT TERM

# expect WHAT WANTED STEP...: what the step prints.
expect() {
    what=$1 wanted=$2
    shift 2
    got=$(timeout 60 "$PROGRAM" "$@" 2>&1) || true
    if [ "$got" = "$wanted" ]; then echo "ok    $what"; else echo "FAIL  $what: wanted '$wanted', got '$got'"; BAD=1; fi
}
logged() { if grep -qx "$2" "$T/log"; then echo "ok    $1"; else echo "FAIL  $1: no line '$2' in"; cat "$T/log"; BAD=1; fi; }

ours() { tr '\0' '\n' <"/proc/$PID/environ" | grep -qxF "DBUS_SESSION_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS" || { echo "a daemon on another bus" >&2; exit 1; }; }
named() { gdbus call --session --dest org.freedesktop.DBus --object-path /org/freedesktop/DBus --method org.freedesktop.DBus.NameHasOwner org.freedesktop.secrets; }
until_there() { n=0; until [ "$(named)" = "(true,)" ]; do n=$((n + 1)); [ $n -lt 100 ] || { echo "the service did not come" >&2; exit 1; }; sleep 0.1; done; }

keyring() {
    # An empty password, given on the standard input.
    printf '\n' >"$T/password"
    gnome-keyring-daemon --foreground --components=secrets "$@" <"$T/password" >"$T/keyring.log" 2>&1 &
    PID=$!
    until_there
    ours
}
person() {
    : >"$T/log"
    /usr/bin/python3 "$HERE/secret_service.py" "$1" "$T/log" 2>"$T/service.err" &
    PID=$!
    until_there
    ours
}
NOBODY="get: unavailable, set: unavailable, delete: unavailable"

echo "== no bus, and a bus without the service"
real=$DBUS_SESSION_BUS_ADDRESS
export DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent
expect "no bus" "$NOBODY" answers
export DBUS_SESSION_BUS_ADDRESS="$real"
expect "nobody on the bus" "$NOBODY" answers

echo "== GNOME Keyring"
keyring --unlock
expect "put in, get back, over, sizes, names, delete twice" ok round
# GNOME Keyring 50 ended itself about once in some thousand new connections, before `enter` in secrets_linux.c began with a harmless question.
expect "200 rounds, a connection for each call, and the daemon lives" ok many 200
expect "written" ok keep
expect "found" ok kept
if command -v secret-tool >/dev/null; then
    # Only how many bytes: `secret-tool` is another program, and it finds the entry by the names that the documents say.
    n=$(secret-tool lookup service zrowui-secrets-check account kept | wc -c)
    if [ "$n" = 4000 ]; then echo "ok    secret-tool finds it"; else echo "FAIL  secret-tool finds $n bytes"; BAD=1; fi
fi
stop
expect "the daemon has gone" "$NOBODY" answers
keyring --unlock
expect "found after a restart of the daemon" ok kept
stop
keyring
expect "a locked keyring that cannot ask is refused, not empty" "get: denied, set: denied, delete: denied" answers
stop

echo "== a service that plays the person"
person yes
expect "locked, and the person opens it" ok keep
logged "the person was asked" asked
expect "then found" ok kept
stop
person no
expect "locked, and the person refuses" "get: denied, set: denied, delete: denied" answers
stop
person dies
expect "the service ends while it asks" "$NOBODY" answers
stop
person new-yes
expect "no collection, and the person makes one" ok keep
logged "the entry is in it" "entries: first=1"
stop
person new-no
expect "no collection, and nothing is asked to look" "get: nothing there, set: denied, delete: nothing there" answers
stop
person second
expect "an entry in another collection is written over" ok keep
logged "and there is no second one" "entries: first=0 second=1"
expect "found there" ok kept
stop

[ "$BAD" = 0 ] && echo "PASS: secrets on Linux" || { echo "FAIL: secrets on Linux"; exit 1; }
