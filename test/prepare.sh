#!/bin/bash
# Make test copies of the finished image. bina-tv.img itself is never modified.
set -euo pipefail
cd "$(dirname "$0")/.."; T=${T:-$PWD/build/vm}; mkdir -p "$T"
export PATH=$PATH:$PWD/build/tools/usr/bin MTOOLS_SKIP_CHECK=1
KV=$(debugfs -R "ls -p /lib/modules" build/dev.ext4 2>/dev/null | cut -d/ -f6 | grep -- '-arm64$' | sort -V | tail -1)   # Debian's own kernel, next to the Pi's
if [ ! -f "$T/modules.tar" ] || [ "$(cat "$T/kernel.key" 2>/dev/null)" != "$(cat build/dev.ext4.key) $KV" ]; then
  cat > "$T/x.sh" <<X
cd /; tar cf /run/host/modules.tar usr/lib/modules/$KV usr/sbin/hostapd usr/sbin/iw \$(ls usr/sbin/dhclient usr/sbin/dhclient-script 2>/dev/null) \$(for b in usr/sbin/hostapd usr/sbin/iw usr/sbin/dhclient; do ldd /\$b | awk '/=> \//{print \$3}'; done | sort -u | sed 's|^/lib|usr/lib|;s|^/||')
cp /boot/vmlinuz-$KV /boot/initrd.img-$KV /run/host/
X
  ./lib/ns.sh build/dev.ext4 "$T/x.sh" "$T"; mv "$T/vmlinuz-$KV" "$T/vmlinuz"; mv "$T/initrd.img-$KV" "$T/initrd"; echo "$(cat build/dev.ext4.key) $KV" > "$T/kernel.key"
fi
start=$(sfdisk -J bina-tv.img | python3 -c 'import json,sys;p=json.load(sys.stdin)["partitiontable"]["partitions"][1];print(p["start"],p["size"])')
read -r s n <<<"$start"
dd if=bina-tv.img of="$T/root.ext4" bs=1M skip=$((s/2048)) status=none; truncate -s +300M "$T/root.ext4"; e2fsck -fy "$T/root.ext4" >/dev/null || true; resize2fs "$T/root.ext4" >/dev/null 2>&1
cp build/shim.so "$T/"; cp -r test/www "$T/"
[ -f "$T/www/clip.mp4" ] || ffmpeg -v error -f lavfi -i testsrc2=s=640x360:r=25 -f lavfi -i sine=440 -t 60 -c:v libx264 -preset fast -pix_fmt yuv420p -c:a aac "$T/www/clip.mp4"
cat > "$T/y.sh" <<'X'
tar xf /run/host/modules.tar -C / --keep-directory-symlink --skip-old-files
mkdir -p /etc/dhcp
cat > /etc/systemd/system/bina-test.service <<Y
[Unit]
After=multi-user.target
[Service]
ExecStart=/bin/bash /boot/firmware/guest.sh
[Install]
WantedBy=graphical.target
Y
install -m 755 /run/host/shim.so /usr/local/lib/shim.so; mkdir -p /etc/systemd/system/bina-tv.service.d
printf '[Service]\nEnvironment=LD_PRELOAD=/usr/local/lib/shim.so\n' > /etc/systemd/system/bina-tv.service.d/test.conf
printf '[keyfile]\nunmanaged-devices=mac:52:54:00:00:00:02\n' > /etc/NetworkManager/conf.d/test.conf
mkdir -p /srv/www "/media/USB stick/Holiday" /media/Share/Holiday; cp -r /run/host/www/. /srv/www/; cp /srv/www/clip.mp4 "/media/USB stick/"; cp /srv/www/clip.mp4 /media/Share/
echo '127.0.0.1 home.test ad.doubleclick.net' >> /etc/hosts
cat > /etc/systemd/system/bina-www.service <<Y
[Service]
ExecStart=/usr/bin/python3 -u -m http.server 8080 --directory /srv/www
[Install]
WantedBy=multi-user.target
Y
mkdir -p /etc/systemd/system/bina-remote.service.d; printf '[Service]\nEnvironment=BINA_IDLE=15\n' > /etc/systemd/system/bina-remote.service.d/test.conf
cp /run/host/www/uitest.sh /srv/uitest.sh
cat > /etc/systemd/system/bina-uitest.service <<Y
[Service]
ExecStart=/bin/bash /srv/uitest.sh
[Install]
WantedBy=multi-user.target
Y
systemctl enable bina-uitest bina-test bina-www 2>/dev/null; depmod $(ls /lib/modules | grep -- '-arm64$')
X
./lib/ns.sh "$T/root.ext4" "$T/y.sh" "$T"
sz=$(( $(stat -c %s "$T/root.ext4") / 1048576 )); rm -f "$T/disk.img"; ro=$((s/2048)); truncate -s $((ro+sz))M "$T/disk.img"
printf 'label: dos\nlabel-id: 0x%s\nstart=16384, size=%s, type=c\nstart=%s, type=83\n' "$(cat build/diskid)" $(((ro-8)*2048)) $((ro*2048)) | sfdisk -q "$T/disk.img"
dd if=bina-tv.img of="$T/disk.img" bs=1M skip=8 seek=8 count=$((ro-8)) conv=notrunc,sparse status=none
dd if="$T/root.ext4" of="$T/disk.img" bs=1M seek=$ro conv=notrunc,sparse status=none
sed 's|https://duckduckgo.com|http://home.test:8080/test.html|' boot/tv/apps.conf > "$T/apps.conf"; mcopy -o -i "$T/disk.img@@8M" "$T/apps.conf" ::/tv/apps.conf; mcopy -o -i "$T/disk.img@@8M" test/guest.sh ::/guest.sh; mcopy -o -i "$T/disk.img@@8M" config.env ::/test.env
mcopy -o -i build/final.fat ::/kernel8.img ::/bcm2710-rpi-3-b.dtb "$T/"; rm -f "$T/net.qcow2" "$T/ui.qcow2" "$T/pi3.qcow2"
for d in net ui; do qemu-img create -q -f qcow2 -b "$T/disk.img" -F raw "$T/$d.qcow2" 8G; done
qemu-img create -q -f qcow2 -b "$PWD/bina-tv.img" -F raw "$T/pi3.qcow2" 8G
echo "prepared, kernel $KV"
