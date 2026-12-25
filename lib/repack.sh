#!/bin/bash
# Copy a root filesystem into a new, tightly packed one.  usage: repack.sh <old.ext4> <new.ext4>
set -euo pipefail
export OLD=$(realpath "$1") NEW=$(realpath -m "$2") F=$(command -v fuse2fs) MNT=$(mktemp -d); trap 'rmdir "$MNT"' EXIT
# as large as the files, plus 150 MB to work with until first boot grows it over the whole card
read -r all free <<<"$(dumpe2fs -h "$OLD" 2>/dev/null | awk '/^Block count/{a=$3} /^Free blocks/{f=$3} END{print a, f}')"
rm -f "$NEW"; truncate -s $(( (all - free) * 4 / 1024 + 150 ))M "$NEW"
unshare --user --map-root-user --map-auto --mount --pid --fork --kill-child bash -euo pipefail -c '
  "$F" -o ro,allow_other,default_permissions,suid,dev "$OLD" "$MNT" >/dev/null 2>&1; mountpoint -q "$MNT"
  mke2fs -q -t ext4 -L rootfs -m 1 -J size=32 -E lazy_itable_init=0,lazy_journal_init=0 -d "$MNT" "$NEW"; umount "$MNT"'
e2fsck -fy "$NEW" >/dev/null 2>&1 || [ $? -le 1 ]
e2fsck -fn "$NEW" 2>/dev/null | tail -1
