# Remove everything that a Pi 3 used as a TV box does not need. BINA_DRY=1 only shows what would go.
keep="network-manager wpasupplicant avahi-daemon libnss-mdns openssh-server sudo systemd-timesyncd raspi-firmware firmware-brcm80211 wireless-regdb
  raspberrypi-sys-mods linux-image-rpi-v8 rpi-swap systemd-zram-generator raspi-config netplan.io python3 ca-certificates curl nftables dnsmasq-base v4l-utils ir-keytable alsa-utils
  mpv cage seatd fonts-inter samba nfs-kernel-server libsdl2-2.0-0 libsdl2-ttf-2.0-0 libgles2 libegl1 libgbm1 libgl1-mesa-dri libnss3
  parted fdisk e2fsprogs dosfstools nano less polkitd dbus apt raspberrypi-archive-keyring"
drop="^(gcc|g\+\+|cpp|gdb|binutils|build-essential|make|dpkg-dev|libc6-dev|linux-libc-dev|linux-headers|linux-kbuild|linux-image-.*2712|manpages|man-db)|^(firmware-(atheros|mediatek|realtek|libertas|misc.*|intel.*)|bluez|bluez-firmware|pi-bluetooth|rpi-connect.*|mkvtoolnix|sq|rpicam.*|rpi-update|rpi-eeprom|console-setup.*|keyboard-configuration|kbd|locales|apt-listchanges|modemmanager|ppp|7zip|p7zip.*|strace|lua5.*|git|vim.*|triggerhappy|udisks2|usb-modeswitch.*|python3-(babel|typeshed|picamera2|libcamera|gpiozero|lgpio|spidev|smbus2|rpi-lgpio|v4l2|venv|pip|setuptools|jinja2).*|python3-.*-doc|iso-codes|adwaita-icon-theme|cloud-guest-utils|cloud-image-utils|rpi-cloud.*|installation-report|tasksel.*|debconf-i18n|ncdu|htop|pciutils|ssh-import-id|libmtp-runtime|v4l2loopback.*|rfkill-.*)$"
have() { dpkg-query -W -f '${Package}\n' "$@" 2>/dev/null | sort -u; }
k=$(have $keep); apt-mark manual $k >/dev/null
d=$(have | grep -E "$drop" | grep -vxF "$k" | grep -vE '^gcc-[0-9]+-base$' || true)
apt-get -s purge --autoremove $d | awk '/^(Purg|Remv)/{print $2}' | sort -u > /tmp/gone
if grep -xF "$k" /tmp/gone; then echo "refusing: would remove a needed package"; exit 1; fi
echo "removing $(wc -l < /tmp/gone) of $(have | wc -l) packages, $(have $(cat /tmp/gone) >/dev/null; dpkg-query -W -f '${Installed-Size}\n' $(cat /tmp/gone) 2>/dev/null | awk '{t+=$1} END{print int(t/1024)}') MB"
if [ -n "${BINA_DRY:-}" ]; then tr '\n' ' ' < /tmp/gone; echo; echo "LEFT (over 3 MB):"; dpkg-query -W -f '${Installed-Size} ${Package}\n' | sort -rn | grep -vwFf <(sed 's/^/ /;s/$/$/' /tmp/gone) | awk '$1>3000' | while read -r s p; do grep -qxF "$p" /tmp/gone || printf '%s %s | ' $((s/1024)) $p; done; echo; exit 0; fi
printf '#!/bin/sh\nexit 101\n' > /usr/sbin/policy-rc.d; chmod +x /usr/sbin/policy-rc.d
# manuals and translations: gone now, and skipped in later updates too
echo force-unsafe-io > /etc/dpkg/dpkg.cfg.d/build
cat > /etc/dpkg/dpkg.cfg.d/bina-slim <<'X'
path-exclude=/usr/share/doc/*
path-include=/usr/share/doc/*/copyright
path-exclude=/usr/share/man/*
path-exclude=/usr/share/info/*
path-exclude=/usr/share/locale/*
path-exclude=/usr/share/help/*
X
echo 'LANG=C.UTF-8' > /etc/default/locale
apt-get purge -y -q --autoremove $d > /tmp/purge.log 2>&1 || { tail -20 /tmp/purge.log; exit 1; }
find /usr/share/doc -type f ! -name copyright -delete; find /usr/share/doc -type l -delete; find /usr/share/doc -type d -empty -delete
rm -rf /usr/share/man/* /usr/share/info/* /usr/share/locale/* /usr/share/help/* /usr/share/i18n/locales /usr/src/* /var/cache/apt/* /var/lib/apt/lists/* /var/log/*.log /var/log/apt
install -m 755 /run/host/overlay/usr/local/sbin/bina-update /usr/local/sbin/bina-update; bina-update prune
# this Pi boots without an initramfs
sed -i 's/^update_initramfs=.*/update_initramfs=no/' /etc/initramfs-tools/update-initramfs.conf 2>/dev/null || true; rm -f /boot/initrd.img-* /boot/firmware/initramfs*
rm -f /usr/sbin/policy-rc.d /etc/dpkg/dpkg.cfg.d/build
dpkg --audit; apt-get check -qq
echo "--- missing libraries (should be none)"
python3 - <<'P'
import os,struct,glob
def needed(p):
    d=open(p,'rb').read()
    if d[:5]!=b'\x7fELF\x02': return []
    phoff,=struct.unpack_from('<Q',d,32); n,=struct.unpack_from('<H',d,56); segs=[struct.unpack_from('<IIQQQQQQ',d,phoff+i*56) for i in range(n)]
    dyn=next((s for s in segs if s[0]==2),None)
    if not dyn: return []
    off=lambda v: next((v-s[3]+s[2] for s in segs if s[0]==1 and s[3]<=v<s[3]+s[5]),None)
    e=[struct.unpack_from('<qQ',d,dyn[2]+i*16) for i in range(dyn[5]//16)]; st=off(next((v for t,v in e if t==5),0)); 
    return [d[st+v:d.index(b'\0',st+v)].decode() for t,v in e if t==1] if st is not None else []
have=set()
for r in ('/usr/lib','/usr/libexec','/opt'):
    for a,_,fs in os.walk(r):
        for f in fs:
            if '.so' in f: have.add(f)
miss={}
for r in ('/usr/bin','/usr/sbin','/usr/lib','/usr/libexec','/opt/ungoogled-chromium'):
    for a,_,fs in os.walk(r):
        if '/modules/' in a or '/firmware/' in a: continue
        for f in fs:
            p=a+'/'+f
            if os.path.islink(p): continue
            try: m=[n for n in needed(p) if n not in have]
            except Exception: continue
            if m: miss[p]=m
print(miss or 'none')
P
df -m / | tail -1; du -xsm / | cut -f1; dpkg-query -W | wc -l
