# Turn the slimmed system into the TV box: users, files from overlay/, services. Settings come from config.env.
H=/run/host; . $H/config.env
# the login-less user that owns the screen
usermod -l tv -d /home/tv -m pi; groupmod -n tv pi
usermod -G audio,video,render,input tv; passwd -l tv >/dev/null; passwd -l root >/dev/null
rm -f /etc/sudoers.d/010_pi-nopasswd; gpasswd -d tv sudo 2>/dev/null || true
install -d -m 700 /root/.ssh; install -m 600 $H/build/authorized_keys /root/.ssh/authorized_keys

# SSH user, and the owner of everything in the shared folder
useradd -m -s /bin/bash -G sudo,video,audio "$SSH_USER"; printf '%s:%s\n' "$SSH_USER" "$SSH_PASSWORD" | chpasswd
d=/home/$SSH_USER/.ssh; install -d -m 700 -o "$SSH_USER" -g "$SSH_USER" "$d"; install -m 600 -o "$SSH_USER" -g "$SSH_USER" $H/build/authorized_keys "$d/authorized_keys"
groupadd -g 1990 share; useradd -M -u 1990 -g 1990 -d /media/Share -s /usr/sbin/nologin share
install -d -m 2777 -o share -g share /media/Share

cp -r --no-preserve=ownership,mode $H/overlay/etc $H/overlay/usr /
sed -i "s/@SSH_USER@/$SSH_USER/" /etc/ssh/sshd_config.d/bina-tv.conf
printf '%s\n%s\n' "$SSH_PASSWORD" "$SSH_PASSWORD" | smbpasswd -s -a "$SSH_USER"   # for Windows, which often refuses password-free folders
testparm -s >/dev/null
chmod 755 /usr/local/bin/bina-* /usr/local/sbin/bina-*
# WiFi. pmf=1 (off): with routers that offer WPA2 and WPA3 together, the Pi 3 radio is only reliable on WPA2
nmcli --offline connection add type wifi con-name home-wifi ifname '*' ssid "$WIFI_SSID" wifi.powersave 2 \
    wifi-sec.key-mgmt wpa-psk wifi-sec.psk "$WIFI_PASSWORD" wifi-sec.pmf 1 connection.autoconnect-priority 100 \
    connection.autoconnect-retries 0 ipv4.route-metric 100 ipv6.route-metric 100 > /etc/NetworkManager/system-connections/home-wifi.nmconnection
echo "options cfg80211 ieee80211_regdom=$WIFI_COUNTRY" > /etc/modprobe.d/wifi-country.conf
chown root:root /etc/NetworkManager/system-connections/*; chmod 600 /etc/NetworkManager/system-connections/*
install -m 755 $H/build/bina-tv /usr/local/bin/bina-tv
install -d /usr/share/bina-tv/fonts
reg=$(find /usr/share/fonts -iname 'Inter-Regular.*' | head -1); bold=$(find /usr/share/fonts -iname 'Inter-SemiBold.*' | head -1)
test -n "$reg" -a -n "$bold"
ln -sf "$reg" /usr/share/bina-tv/fonts/regular.ttf; ln -sf "$bold" /usr/share/bina-tv/fonts/bold.ttf

# WiFi must not start blocked
printf '[main]\nNetworkingEnabled=true\nWirelessEnabled=true\nWWANEnabled=true\n' > /var/lib/NetworkManager/NetworkManager.state
rm -f /var/lib/systemd/rfkill/*

echo bina-tv > /etc/hostname; sed -i 's/raspberrypi/bina-tv/g' /etc/hosts; grep -q bina-tv /etc/hosts || echo '127.0.1.1 bina-tv' >> /etc/hosts
test -f "/usr/share/zoneinfo/$TIMEZONE"; ln -sf "/usr/share/zoneinfo/$TIMEZONE" /etc/localtime; echo "$TIMEZONE" > /etc/timezone

off() { for u in "$@"; do systemctl disable "$u" 2>/dev/null || true; done; }
off bluetooth cron e2scrub_reap console-setup keyboard-setup rpi-resize regenerate_ssh_host_keys sshswitch userconfig \
    udisks2 NetworkManager-wait-online rpi-eeprom-update ModemManager ssh.service apt-daily.timer apt-daily-upgrade.timer \
    man-db.timer dpkg-db-backup.timer e2scrub_all.timer logrotate.timer getty@tty1 serial-getty@ttyS0
off systemd-pstore NetworkManager-dispatcher remote-fs.target fstrim.timer systemd-sysext.socket systemd-hostnamed.socket
systemctl enable fstrim.timer seatd
systemctl mask systemd-binfmt.service proc-sys-fs-binfmt_misc.automount proc-sys-fs-binfmt_misc.mount dev-hugepages.mount \
    sys-kernel-debug.mount sys-kernel-tracing.mount systemd-sysext.socket systemd-hostnamed.socket
systemctl mask getty@tty1.service systemd-rfkill.service systemd-rfkill.socket
bina-update prune; test "$(stat -c %U /opt/ublock-lite/_metadata)" = tv   # without this folder uBlock does not load
test -s /var/lib/bina-tv/adblock.conf -a -x /opt/ungoogled-chromium/chrome -a -f /opt/ublock-lite/manifest.json
systemctl enable bina-tv.service bina-remote.socket bina-wifi.socket bina-booted.service bina-lists.timer bina-firstboot.service ssh.socket NetworkManager
# file sharing is started by bina-share.timer; NFS 4 needs no portmapper
off fsidd smbd nmbd samba-ad-dc nfs-server nfs-blkmap nfs-client.target rpcbind.service rpcbind.socket
systemctl mask rpcbind.service rpcbind.socket rpc-statd.service nfs-blkmap.service nmbd.service
systemctl enable bina-share.timer
off NetworkManager-dispatcher NetworkManager-wait-online   # enabling NetworkManager switches these on again
systemctl set-default graphical.target
sed -i "s/^PARTUUID=[0-9a-f]*-01.*/PARTUUID=$(cat $H/build/diskid)-01  \/boot\/firmware  vfat  defaults,noatime  0  0/;s/^PARTUUID=[0-9a-f]*-02/PARTUUID=$(cat $H/build/diskid)-02/" /etc/fstab
rm -f /etc/ssh/ssh_host_*; : > /etc/machine-id; rm -f /var/lib/dbus/machine-id
# do the usual first-boot housekeeping now, and mark it done
ldconfig; journalctl --update-catalog; systemd-hwdb update
rm -rf /var/lib/apt/lists/* /var/cache/apt/*.bin /var/log/*.log /var/log/apt
rm -rf /var/log/journal   # logs stay in memory; its special permissions also block repack.sh
touch /etc/.updated /var/.updated
# stop here, not on the TV, if a newer base system renamed something we rely on
for c in mpv cage seatd nmcli nft dnsmasq cec-ctl ir-keytable smbd exportfs sshd python3 resize2fs sfdisk curl; do command -v $c >/dev/null || { echo "missing command: $c"; exit 1; }; done
if ldd /usr/local/bin/bina-tv /opt/ungoogled-chromium/chrome "$(command -v mpv)" | grep 'not found'; then exit 1; fi
sshd_test=$(mktemp -d); ssh-keygen -q -t ed25519 -N '' -f "$sshd_test/k"; mkdir -p /run/sshd; sshd -t -h "$sshd_test/k"; rm -rf "$sshd_test"
echo '--- fstab'; cat /etc/fstab; echo '--- enabled'; systemctl list-unit-files --state=enabled --no-legend | awk '{print $1}' | tr '\n' ' '; echo; id tv
