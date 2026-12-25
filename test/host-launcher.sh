#!/bin/bash
# Run a launcher test on this PC. It cannot switch the PC off: the system bus and systemd sockets are hidden,
# power commands are dummies, and BINA_POWER is unset.
# usage: host-launcher.sh <command...>
set -euo pipefail
B=$(mktemp -d); P=; trap '[ -z "$P" ] || kill -KILL $P 2>/dev/null; rm -rf "$B"' EXIT; trap 'exit 143' TERM INT
for c in systemctl poweroff reboot shutdown halt loginctl busctl dbus-send gdbus init; do printf '#!/bin/sh\necho "BLOCKED %s $*" >&2; exit 1\n' $c > "$B/$c"; done; chmod +x "$B"/*
export B; unset BINA_POWER DBUS_SESSION_BUS_ADDRESS DBUS_SYSTEM_BUS_ADDRESS
unshare --user --map-root-user --mount --pid --fork --kill-child --mount-proc bash -euo pipefail -c '
  mount -t tmpfs t /run
  for c in systemctl poweroff reboot shutdown halt loginctl busctl dbus-send gdbus init; do p=$(readlink -f "/usr/bin/$c" || true); [ -f "$p" ] && [ "$c" != init ] && { mountpoint -q "$p" || mount --bind "$B/$c" "$p"; }; done
  export PATH="$B:$PATH"
  [ ! -e /run/dbus/system_bus_socket ] && [ ! -e /run/systemd/private ]
  out=$(/usr/bin/systemctl is-system-running 2>&1 || true); [[ $out == BLOCKED* ]] || { echo "sandbox not working, refusing to run" >&2; exit 90; }
  exec "$@"' _ "$@" &
P=$!; wait $P
