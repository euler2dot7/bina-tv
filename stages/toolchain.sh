# A throw-away copy of the base system with a compiler, plus a standard Debian kernel and WiFi tools for the test machines.
# Nothing from here ends up in the TV image, except the compiled launcher.
printf '#!/bin/sh\nexit 101\n' > /usr/sbin/policy-rc.d; chmod +x /usr/sbin/policy-rc.d
echo force-unsafe-io > /etc/dpkg/dpkg.cfg.d/build
echo 'Acquire::Retries "8";' > /etc/apt/apt.conf.d/99build   # survive a short network problem
# The kernel package builds an initramfs while it installs. The default way needs real hardware in /sys, so name the
# few modules that the test machines need to find their disk.
rm -f /etc/initramfs-tools/conf.d/*
printf 'MODULES=list\nBUSYBOX=auto\nCOMPRESS=gzip\nFSTYPE=ext4\nRUNSIZE=10%%\n' > /etc/initramfs-tools/initramfs.conf
printf 'virtio_blk\nvirtio_pci\next4\n' > /etc/initramfs-tools/modules
apt-get update -q
apt-get install -y -q --no-install-recommends gcc libc6-dev libsdl2-dev libsdl2-ttf-dev libdrm-dev pkgconf hostapd iw isc-dhcp-client linux-image-arm64
apt-get clean
ls /lib/modules
ls -la /boot/initrd.img-*-arm64
