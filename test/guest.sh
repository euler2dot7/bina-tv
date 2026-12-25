#!/bin/bash
# Runs inside the test VM: a pretend home router on WiFi and a pretend PC on Ethernet.
exec >/dev/ttyAMA0 2>&1
set -a; . /boot/firmware/test.env; set +a   # config.env, to know which network and passwords to expect
W=home-wifi; psk=$(nmcli -s -e no -g 802-11-wireless-security.psk connection show $W); [ "$psk" = "$WIFI_PASSWORD" ] || echo "TEST FAIL WiFi password was not stored correctly"
pass() { echo "[$SECONDS s] TEST PASS $*"; }; fail() { echo "[$SECONDS s] TEST FAIL $*"; }
check() { local n=$1; shift; if "$@" >/tmp/o 2>&1; then pass "$n"; else fail "$n: $(tail -c 300 /tmp/o | tr '\n' ' ')"; fi; }
wait_for() { local n=$1 t=$2; shift 2; for ((i=0;i<t;i++)); do if "$@" >/tmp/o 2>&1; then pass "$n (${i}s)"; return; fi; sleep 1; done; fail "$n after ${t}s"; }

# --- the router: same network name, password and WPA2+WPA3 mix as the real hub
ip netns add ap; modprobe mac80211_hwsim radios=2; sleep 1
apif=$(ls /sys/class/net | grep '^wl' | head -1); phy=$(cat /sys/class/net/$apif/phy80211/name)
iw phy $phy set netns name ap; ip netns exec ap ip link set lo up
cat > /tmp/hostapd.conf <<X
interface=$apif
driver=nl80211
ssid2=$(printf %s "$WIFI_SSID" | od -An -v -tx1 | tr -d ' \n')
country_code=$WIFI_COUNTRY
hw_mode=g
channel=10
wpa=2
wpa_key_mgmt=WPA-PSK SAE
rsn_pairwise=CCMP
ieee80211w=1
wpa_passphrase=$WIFI_PASSWORD
bssid=02:00:00:00:10:00
bss=ap2
bssid=02:00:00:00:10:01
ssid=Second: WiFi \\ 2
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase= a"B;c\\s,#1 
bss=ap3
bssid=02:00:00:00:10:02
ssid=Open WiFi
X
ip netns exec ap ip link set $apif address 02:00:00:00:10:00
ip netns exec ap ip addr add 192.168.1.1/24 dev $apif
ip netns exec ap ip link add inet0 type dummy; ip netns exec ap ip addr add 203.0.113.80/32 dev inet0; ip netns exec ap ip link set inet0 up
ip netns exec ap hostapd -B /tmp/hostapd.conf >/tmp/hostapd.log 2>&1 && pass "router up" || { fail "router"; cat /tmp/hostapd.log; }
ip netns exec ap dnsmasq --conf-file=/dev/null --interface=$apif --bind-interfaces --dhcp-range=192.168.1.50,192.168.1.99,1h --dhcp-option=6,192.168.1.1 --no-resolv --address=/#/203.0.113.80 --address=/#/2001:db8::80 --pid-file=/tmp/ap-dnsmasq.pid
for i in 2 3; do ip netns exec ap ip addr add 192.168.$i.1/24 dev ap$i; ip netns exec ap dnsmasq --conf-file=/dev/null --port=0 --interface=ap$i --bind-interfaces --dhcp-range=192.168.$i.50,192.168.$i.99,1h --pid-file=/tmp/ap$i.pid; done
mkdir -p /tmp/www; echo internet-ok > /tmp/www/index.html
(cd /tmp/www; ip netns exec ap python3 -m http.server 80 --bind 203.0.113.80 >/dev/null 2>&1 &)

# --- the second radio belongs to the Pi; NetworkManager must find the router and join by itself
wait_for "WiFi joined '$WIFI_SSID'" 90 sh -c 'nmcli -t -f NAME,TYPE,STATE connection show --active | grep "home-wifi:802-11-wireless:activated"'
wait_for "WiFi got an address" 30 sh -c 'ip -4 -br addr | grep "^wl.*192.168.1."'
check "internet over WiFi" curl -sf -m 10 http://203.0.113.80/

# --- the PC on the cable
wait_for "Ethernet sharing active" 60 sh -c 'nmcli -t -f NAME,STATE connection show --active | grep "ethernet-share:activated"'
ip netns add pc
pcif=$(grep -l 52:54:00:00:00:02 /sys/class/net/*/address | cut -d/ -f5)
ip link set $pcif down; ip link set $pcif netns pc; ip netns exec pc ip link set lo up; ip netns exec pc ip link set $pcif up
mkdir -p /etc/netns/pc; : > /etc/netns/pc/resolv.conf
timeout 45 ip netns exec pc dhclient -1 -v $pcif >/tmp/dhc 2>&1; grep -E 'DHCPACK|bound' /tmp/dhc
check "cable client got DHCP address" sh -c "ip netns exec pc ip -4 -br addr show $pcif | grep 10.42.0."
check "cable client got DNS" grep 10.42.0.1 /etc/netns/pc/resolv.conf
check "cable client reaches internet through WiFi (NAT)" ip netns exec pc curl -sf -m 15 http://203.0.113.80/
echo "--- sharing details"; echo "pc routes: $(ip netns exec pc ip route | tr '\n' ';')"; cat /proc/sys/net/ipv4/ip_forward; ip -br addr; ip route; nft list ruleset; ip netns exec pc ping -c2 -W3 10.42.0.1 | tail -2; ip netns exec pc ping -c2 -W3 192.168.1.1 | tail -2
check "cable client resolves names" ip netns exec pc curl -sf -m 15 http://tv-test.example/

# --- ad blocking: the router answers every name with 203.0.113.80, so only our list can say "no such name"
sed -i /doubleclick/d /etc/hosts
ad=$(sed -n 's|^local=/\(.*doubleclick.net\)/|\1|p' /var/lib/bina-tv/adblock.conf | head -1); ad=${ad:-doubleclick.net}
check "Pi blocks $ad" sh -c "! getent ahostsv4 $ad"
check "Pi still resolves normal names" getent ahostsv4 tv-test.example
check "cable client blocked from $ad" sh -c "! ip netns exec pc curl -sf -m 8 http://$ad/"
echo "dns servers: $(grep nameserver /etc/resolv.conf | tr '\n' ' ') dnsmasq RSS: $(ps -C dnsmasq -o rss= | tr '\n' ' ')"

# --- the box itself
check "launcher running" systemctl is-active bina-tv
check "launcher drew a frame" sh -c 'journalctl -u bina-tv | grep "first frame"'
wait_for "first boot finished" 120 test -e /var/lib/bina-tv/firstboot-done
check "root filesystem grew" sh -c '[ $(df -m --output=size / | tail -1) -gt 6500 ]'
check "SSH port open" sh -c 'timeout 5 bash -c "head -c 7 </dev/tcp/127.0.0.1/22" | grep SSH-2.0'
check "zram swap only" sh -c 'swapon --noheadings --show=NAME | grep zram && ! swapon --noheadings --show=TYPE | grep file'
# --- phone remote, SSH and the shared folder, all used from the PC on the cable
pc() { ip netns exec pc "$@"; }
check "remote page opens" sh -c "ip netns exec pc curl -sf -m 40 http://10.42.0.1/ | grep 'Bina TV remote'"
check "remote answers as bina-tv.local" sh -c "ip netns exec pc curl -sf -m 20 -H 'Host: bina-tv.local' http://10.42.0.1/api/state | grep screen"
check "remote controls the TV" sh -c "ip netns exec pc curl -sf -m 20 -H 'Content-Type: application/json' -d '{\"do\":\"app\",\"app\":6}' http://10.42.0.1/api/do && sleep 3 && grep network /run/bina-tv/state"
ps -o rss=,comm= -C python3 | head -3 | tr '\n' ';'; echo " <- remote server memory (kB) while in use"
printf '#!/bin/sh\nprintf "%%s\\\\n" "$SSH_PASSWORD"\n' > /tmp/pw; printf '#!/bin/sh\necho wrong\n' > /tmp/pw2; chmod +x /tmp/pw /tmp/pw2
sshx() { DISPLAY=x SSH_ASKPASS_REQUIRE=force SSH_ASKPASS=$1 timeout 60 setsid ip netns exec pc ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o PubkeyAuthentication=no -o NumberOfPasswordPrompts=1 $2@10.42.0.1 "$3"; }
check "SSH with the password, and sudo" sh -c "$(declare -f sshx | sed '1s/.*/sshx()/'); printf '%s\n' \"\$SSH_PASSWORD\" | sshx /tmp/pw \$SSH_USER 'sudo -S -p \"\" id -un' 2>/dev/null | grep root"
check "SSH refuses a wrong password" sh -c "$(declare -f sshx | sed '1s/.*/sshx()/'); ! sshx /tmp/pw2 \$SSH_USER true 2>/dev/null"
check "SSH password not accepted from the internet" sh -c 'sshd -T -C user=$SSH_USER,addr=93.184.216.34,host=h | grep "^passwordauthentication no" && sshd -T -C user=$SSH_USER,addr=192.168.1.5,host=h | grep "^passwordauthentication yes"'
wait_for "file sharing started" 90 sh -c 'systemctl is-active smbd nfs-server | grep -c "^active" | grep 2'
sleep 3; mkdir -p /mnt/t
check "Samba folder, no password" timeout 60 ip netns exec pc sh -c 'mount -i -t cifs -o "ip=10.42.0.1,unc=\\\\10.42.0.1\\Share,guest,user=,pass=,vers=3.1.1" //10.42.0.1/Share /mnt/t && echo from-samba > /mnt/t/s.txt && mkdir /mnt/t/d && umount /mnt/t'
export SMB_PASSWORD=${SSH_PASSWORD//,/,,}
cat > /tmp/smb.py <<'X'   # the mount command cannot pass a password that contains a comma, the kernel can
import ctypes, os
e = os.environ; o = r"ip=10.42.0.1,unc=\\10.42.0.1\Share,user=%s,pass=%s,vers=3.1.1" % (e["SSH_USER"], e["SMB_PASSWORD"])
c = ctypes.CDLL(None, use_errno=True)
if c.mount(b"//10.42.0.1/Share", b"/mnt/t", b"cifs", 0, o.encode()): raise SystemExit("mount: " + os.strerror(ctypes.get_errno()))
X
check "Samba folder with user and password (Windows)" timeout 60 ip netns exec pc sh -c 'python3 /tmp/smb.py && grep from-samba /mnt/t/s.txt && umount /mnt/t'
check "NFS folder, no password" timeout 60 ip netns exec pc sh -c 'mount -t nfs4 10.42.0.1:/media/Share /mnt/t && echo from-nfs >> /mnt/t/s.txt && echo x > /mnt/t/d/n.txt && umount /mnt/t'
check "TV user can read shared files" sh -c 'runuser -u tv -- cat /media/Share/s.txt | grep from-nfs && [ "$(stat -c %U /media/Share/d/n.txt)" = share ]'
systemctl list-sockets --no-legend | awk '{print $1}' | tr '\n' ' '; echo; ss -ltnH | awk '{print $4}' | sort -u | tr '\n' ' '; echo " <- listening"
wait_for "start-up complete" 60 test -e /run/bina-booted
check "nothing failed" sh -c '! cat /run/bina-failed 2>/dev/null | grep .'
echo "TEST failed units: $(systemctl --failed --no-legend | tr '\n' ';')"
echo "--- launcher log"; journalctl -u bina-tv -o cat --no-pager | tail -15
echo "--- boot order"; systemd-analyze critical-chain bina-tv.service --no-pager | tail -12
echo "--- slowest units"; systemd-analyze blame --no-pager | head -14
for ((i=0;i<150;i++)); do journalctl -u bina-tv | grep -q 'first frame' && break; sleep 1; done; journalctl -u bina-tv -o cat | grep 'first frame'
t() { awk '{print $14+$15}' /proc/$(pgrep -x bina-tv)/stat; }; sleep 6; a=$(t); sleep 20; echo "launcher CPU ticks in 20 idle seconds: $(($(t)-a))"
echo "--- memory (own share, kB)"; free -m; for p in /proc/[0-9]*; do awk -v n="$(cat $p/comm 2>/dev/null)" '/^Pss:/{p=$2} /^Private_Dirty:/{d=$2} END{if(p>800)print p, "private:" d, n}' $p/smaps_rollup 2>/dev/null; done | sort -rn | head -16
systemctl is-active bina-remote.service | sed 's/$/ <- remote server after being idle/'
# --- does the TV say what is wrong?
printf '[Service]\nExecStart=/bin/false\n' > /run/systemd/system/boom.service; systemctl daemon-reload; systemctl start boom; sleep 4
check "a failed service is named" grep boom /run/bina-failed
check "TV recognises our network in the list" sh -c 'want=$(printf "%s" "$WIFI_SSID"); bina-netinfo | awk -F"\t" "{print \$3; print (\$4 > 0)}" | { read -r n; read -r s; echo "$n / $s"; [ "$n" = "$want" ] && [ "$s" = 1 ]; }'
journalctl -u bina-tv -o cat | grep -E '^(WiFi|Internet):' | tail -12
# --- the WiFi menu on the TV, used through the same commands as the phone remote
cat > /tmp/menu.py <<'X'
import os, socket, sys, time
c = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM); net, password = sys.argv[1], sys.argv[2]
def do(m): c.sendto(m.encode(), "/run/bina-tv/control.sock"); time.sleep(.4)
def st(): return dict(l.rstrip("\n").split("\t", 1) for l in open("/run/bina-tv/state") if "\t" in l)
def until(ok, t, what):
    for _ in range(t * 5):
        s = st()
        if ok(s): return s
        time.sleep(.2)
    raise SystemExit(f"{what}: {st()}")
do("app\t6"); do("key\tok"); until(lambda s: s["screen"] == "list" and not s["busy"], 40, "no list")
for _ in range(12):
    if st()["item"] == net: break
    do("key\tdown")
else: raise SystemExit("not in the list")
do("key\tok")
if password:
    s = until(lambda s: s["screen"] == "keyboard", 3, "no keyboard"); do("text\t" + password); assert password not in open("/run/bina-tv/state").read(); do("key\tok")
s = until(lambda s: not s["busy"] and s["message"], 90, "no answer"); print(s["message"]); sys.exit(s["message"] != sys.argv[3])
X
N='Second: WiFi \ 2'; P=' a"B;c\s,#1 '; addr() { ip -4 -br addr | grep "^wl.*192.168.$1."; }; export -f addr
check "TV menu: a wrong password is noticed" python3 /tmp/menu.py "$N" "not the one" "Could not join $N. Is the password right?"
wait_for "TV menu: then back on the first WiFi" 60 bash -c 'addr 1'
check "TV menu: nothing left of the failed try" sh -c '[ "$(nmcli -t -f TYPE connection show | grep -c wireless)" = 1 ] && [ "$(ls /etc/NetworkManager/system-connections | wc -l)" = 2 ]'
check "TV menu: joins a new WiFi with its password" python3 /tmp/menu.py "$N" "$P" "Connected to $N"
check "TV menu: address from the new WiFi" bash -c 'addr 2'
check "TV names the new WiFi" sh -c "bina-netinfo | cut -f3 | grep -xF '$N'"
systemctl restart NetworkManager; wait_for "after a restart, the WiFi used last comes back" 90 bash -c 'addr 2'
check "TV menu: joins an open WiFi" python3 /tmp/menu.py "Open WiFi" "" "Connected to Open WiFi"
check "TV menu: back to a saved WiFi without typing" python3 /tmp/menu.py "$WIFI_SSID" "" "Connected to $WIFI_SSID"
wait_for "internet over the first WiFi again" 20 curl -sf -m 5 http://203.0.113.80/
check "TV user cannot read WiFi passwords" sh -c '! runuser -u tv -- nmcli -s -g 802-11-wireless-security.psk connection show home-wifi | grep .'
check "TV user cannot change the network" sh -c '! runuser -u tv -- nmcli connection delete home-wifi && nmcli connection show home-wifi'
check "other users cannot open the WiFi menu's socket" sh -c '! runuser -u "$SSH_USER" -- python3 -c "import socket; socket.socket(socket.AF_UNIX).connect(\"/run/bina-wifi.sock\")"'
check "no WiFi password in the logs" sh -c '! journalctl -o cat | grep -F "not the one"'
journalctl -u 'bina-wifi@*' -o cat --no-pager | grep -v '^\(Started\|bina-wifi\)' | tail -5
echo "TEST DONE"; sync
