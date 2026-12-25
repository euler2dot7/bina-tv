#!/bin/bash
# Run a script as root inside an ARM root filesystem image, without sudo.
# usage: ns.sh <root.ext4> <script> [folder to show inside as /run/host]
set -euo pipefail
umask 022   # the caller may be stricter, but inside the image programs must be able to read their files
IMG=$(realpath "$1"); SCRIPT=$(realpath "$2"); HOST=$(realpath "${3:-.}")
FUSE2FS=$(command -v fuse2fs)
export IMG SCRIPT HOST FUSE2FS
MNT=$(mktemp -d); export MNT
trap 'rmdir "$MNT" 2>/dev/null || true' EXIT
unshare --user --map-root-user --map-auto --mount --pid --fork --kill-child bash -euo pipefail -c '
  "$FUSE2FS" -o rw,allow_other,default_permissions,suid,dev "$IMG" "$MNT" 2>/dev/null ||
  "$FUSE2FS" -o rw,allow_other,default_permissions "$IMG" "$MNT" 2>/dev/null
  mount --rbind /dev "$MNT/dev"; mount -t proc proc "$MNT/proc"
  mount -t tmpfs tmpfs "$MNT/run"; mount -t tmpfs tmpfs "$MNT/tmp"
  mkdir -p "$MNT/run/host"; mount --bind "$HOST" "$MNT/run/host"
  cp "$SCRIPT" "$MNT/tmp/stage.sh"
  touch "$MNT/run/resolv.conf"; cp -L /etc/resolv.conf "$MNT/run/resolv.conf"
  [ -e "$MNT/etc/resolv.conf" ] || [ -L "$MNT/etc/resolv.conf" ] || touch "$MNT/etc/resolv.conf"
  [ -L "$MNT/etc/resolv.conf" ] || mount --bind "$MNT/run/resolv.conf" "$MNT/etc/resolv.conf"
  rc=0
  env -i PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LC_ALL=C.UTF-8 DEBIAN_FRONTEND=noninteractive \
    chroot "$MNT" /bin/bash -euo pipefail /tmp/stage.sh || rc=$?
  cd /; for m in run tmp proc dev; do umount -l "$MNT/$m"; done
  [ -L "$MNT/etc/resolv.conf" ] || umount -l "$MNT/etc/resolv.conf" 2>/dev/null || true
  # stop anything the stage left running (this PID namespace only), then unmount and wait for the final flush
  mount -t proc proc /proc
  fuse=$(pgrep -x fuse2fs || true)
  for sig in TERM KILL; do
    for p in $(ls /proc | grep -E "^[0-9]+$"); do
      [ "$p" = 1 ] || [ "$p" = "$fuse" ] || [ "$p" = "$BASHPID" ] || kill -$sig "$p" 2>/dev/null || true
    done; sleep 0.5
  done
  sync; umount "$MNT" || { echo "ns.sh: unmount failed" >&2; rc=99; }
  for i in $(seq 600); do pgrep -x fuse2fs >/dev/null || break; sleep 0.1; done
  exit $rc'
