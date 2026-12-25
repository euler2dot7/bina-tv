#!/bin/bash
# Boot copies of bina-tv.img in virtual machines and test them. Takes about 8 minutes; bina-tv.img itself is not touched.
#   net: a pretend home router on WiFi and a pretend PC on the cable      ui: presses keys and takes pictures of the TV screen
#   pi3: the real Pi 3 kernel on an emulated Pi 3 (no graphics chip there, so it shows the text fallback)
cd "$(dirname "$(realpath "$0")")/.."; export T=$PWD/build/vm PATH=$PATH:$PWD/build/tools/usr/bin; umask 077; mkdir -p "$T"
rm -rf "$T/ui" "$T/net" "$T"/pi3.log "$T"/pi3*.png "$T/pi3.sock"
./test/prepare.sh > "$T/prepare.log" 2>&1 || { tail -15 "$T/prepare.log"; echo "could not prepare the test machines"; exit 1; }
echo "machines are running, logs and pictures in build/vm"
timeout 200 qemu-system-aarch64 -M raspi3b -accel tcg,thread=multi -kernel "$T/kernel8.img" -dtb "$T/bcm2710-rpi-3-b.dtb" -drive "file=$T/pi3.qcow2,if=sd,format=qcow2" \
  -append "$(cat build/cmdline.txt) console=ttyAMA1,115200 systemd.journald.forward_to_console=1" -display none -serial "file:$T/pi3.log" -monitor none -qmp "unix:$T/pi3.sock,server,nowait" > "$T/pi3.out" 2>&1 &
python3 -I - "$T" <<'P' &
import json, socket, sys, time
T = sys.argv[1]; time.sleep(3); s = socket.socket(socket.AF_UNIX); s.connect(T + '/pi3.sock'); f = s.makefile('rw'); f.readline()
def q(c, **k): f.write(json.dumps({"execute": c, "arguments": k}) + "\n"); f.flush(); f.readline()
q('qmp_capabilities'); time.sleep(170); q('screendump', filename=T + '/pi3.png', format='png')
P
python3 test/run-vm.py "$T/net.qcow2" "$T/vmlinuz" "$T/initrd" "$T/net" 640 --append apparmor=0 > "$T/net.out" 2>&1 &
python3 test/run-vm.py "$T/ui.qcow2" "$T/vmlinuz" "$T/initrd" "$T/ui" 560 --append "apparmor=0 console=ttyAMA0 systemd.journald.forward_to_console=1 systemd.show_status=yes systemd.mask=bina-test.service" \
  --keys "@first frame:-,10:shot=1-home,1:right,1:right,2:right,3:ret,4:shot=2-list,2:ret,3:down,2:ret,30:shot=3-playing,1:ret,4:shot=4-paused,2:esc,10:shot=5-back,1:f12,2:down,2:left,2:left,3:shot=6-home,1:ret,@typed:-,3:shot=7-browser,2:hold=esc,20:shot=8-after-browser,1:right,1:right,2:ret,4:shot=9-power,1:ret,25:-" > "$T/ui.out" 2>&1 &
wait
{ grep -a 'TEST \(PASS\|FAIL\)' "$T/net/serial.log" | sed 's/^\[[0-9]* s\] //'; grep -aq 'TEST DONE' "$T/net/serial.log" && echo "TEST PASS network tests ran to the end" || echo "TEST FAIL network tests ran to the end"
  has() { grep -aqE "$2" "$1" && echo "TEST PASS $3" || echo "TEST FAIL $3"; }
  u=$T/ui/serial.log
  has $u 'said\?H.264%3A%20true' 'browser plays H.264'; has $u 'said\?normal%20script%3A%20loaded' 'normal scripts load'; has $u 'said\?ad%20script%3A%20blocked' 'uBlock blocks an ad in the browser'
  has $u 'said\?typed%3A%20Hello%20Pi_3%3F' 'typing from the phone into a web page'; has $u 'reboot: Power down' 'Power off from the menu'
  python3 -I - "$T/ui" <<'P'
import sys, subprocess
def px(n):  # average colour spread of a picture: a playing test clip is colourful, a menu is dark
    d = subprocess.run(['ffmpeg', '-v', 'error', '-i', f'{sys.argv[1]}/{n}.png', '-vf', 'scale=32:18', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], capture_output=True).stdout
    return sum(max(d[i:i+3]) - min(d[i:i+3]) for i in range(0, len(d), 3)) / max(1, len(d) // 3)
print('TEST PASS video plays on the screen' if px('3-playing') > 100 > px('5-back') else 'TEST FAIL video plays on the screen')
P
  MTOOLS_SKIP_CHECK=1 mcopy -n -o -i "$T/disk.img@@8M" ::/config.txt "$T/config.txt"   # below a dtoverlay line, "audio" would mean the HDMI sound
  awk '/^dtoverlay=/{o=1} /^dtparam=audio=off/{if (o) bad=1; else ok=1} END{exit bad || !ok}' "$T/config.txt" && echo 'TEST PASS HDMI sound is not switched off in config.txt' || echo 'TEST FAIL HDMI sound is not switched off in config.txt'
  has "$T/pi3.log" 'Started bina-tv' 'the real Pi 3 kernel boots to the launcher'; ! grep -aq 'Kernel panic' "$T/pi3.log" || echo "TEST FAIL kernel panic on the Pi 3"
} | tee "$T/results.txt"
f=$(grep -c 'TEST FAIL' "$T/results.txt"); echo; echo "$(grep -c 'TEST PASS' "$T/results.txt") passed, $f failed"; [ "$f" = 0 ]
