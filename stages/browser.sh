printf '#!/bin/sh\nexit 101\n' > /usr/sbin/policy-rc.d; chmod +x /usr/sbin/policy-rc.d
echo force-unsafe-io > /etc/dpkg/dpkg.cfg.d/build
old=$(dpkg-query -W -f "\${Package}\n" "chromium*" rpi-chromium-mods 2>/dev/null | sort -u || true); [ -z "$old" ] || apt-get purge -y -q $old
rm -rf /etc/chromium /etc/chromium.d
install -m 755 /run/host/overlay/usr/local/sbin/bina-update /usr/local/sbin/bina-update
export BINA_CACHE=/run/host/download
. /run/host/config.env; mkdir -p /etc/bina-tv; echo "${WEB_LANGUAGE:-en}" > /etc/bina-tv/language
bina-update lists
bina-update youtube
bina-update browser
missing=$(ldd /opt/ungoogled-chromium/chrome | grep 'not found' || true); echo "missing libraries: ${missing:-none}"
# keep what the browser needs even if someone runs "apt autoremove"
apt-mark manual $(ldd /opt/ungoogled-chromium/chrome | awk '/=> \//{print $3}' | xargs -n1 realpath | xargs dpkg -S 2>/dev/null | cut -d: -f1 | sort -u) >/dev/null
test -z "$missing"
grep -aoE '/etc/(chromium|opt/chrome|ungoogled-chromium)/policies' /opt/ungoogled-chromium/chrome | sort -u
/opt/ungoogled-chromium/chrome --version
du -sh /opt/*; rm -f /usr/sbin/policy-rc.d /etc/dpkg/dpkg.cfg.d/build
