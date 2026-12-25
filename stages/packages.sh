printf '#!/bin/sh\nexit 101\n' > /usr/sbin/policy-rc.d; chmod +x /usr/sbin/policy-rc.d
echo force-unsafe-io > /etc/dpkg/dpkg.cfg.d/build
echo 'Acquire::Retries "8";' > /etc/apt/apt.conf.d/99build   # survive a short network problem
apt-get update -q
apt-get purge -y -q cloud-init rpi-eeprom userconf-pi
apt-get install -y -q --no-install-recommends \
  libsdl2-2.0-0 libsdl2-ttf-2.0-0 libgles2 libegl1 libgbm1 libgl1-mesa-dri \
  mpv cage seatd samba nfs-kernel-server chromium v4l-utils ir-keytable alsa-utils fonts-inter nftables dnsmasq-base
apt-get clean
rm -f /usr/sbin/policy-rc.d /etc/dpkg/dpkg.cfg.d/build /etc/apt/apt.conf.d/99build
dpkg-query -W -f '${Package} ${Version}\n' libsdl2-2.0-0 mpv cage seatd samba nfs-kernel-server chromium v4l-utils ir-keytable nftables
df -h / | tail -1
