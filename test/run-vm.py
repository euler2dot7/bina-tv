#!/usr/bin/env python3
"""Boot a test copy of the image in QEMU, press keys, take screenshots.
usage: run-vm.py <disk.qcow2> <kernel> <initrd> <outdir> <seconds> [--keys "t:key,t:shot=name,..."] """
import json, socket, subprocess, sys, time, os, argparse
a = argparse.ArgumentParser(); [a.add_argument(x) for x in ("disk", "kernel", "initrd", "out", "secs")]
a.add_argument("--keys", default=""); a.add_argument("--append", default=""); a = a.parse_args()
os.makedirs(a.out, exist_ok=True); sock = f"{a.out}/qmp.sock"; log = f"{a.out}/serial.log"
for f in (sock, log):
    if os.path.exists(f): os.unlink(f)
cmd = ["qemu-system-aarch64", "-M", "virt,gic-version=3", "-cpu", "cortex-a76", "-smp", "4", "-m", "1024", "-accel", "tcg,thread=multi,tb-size=512",
  "-kernel", a.kernel, "-initrd", a.initrd, "-append", "root=PARTUUID=" + open(os.path.dirname(os.path.abspath(__file__)) + "/../build/diskid").read().strip() + "-02 rootfstype=ext4 rootwait quiet loglevel=3 console=tty1 net.ifnames=1 " + a.append,
  "-drive", f"file={a.disk},if=virtio,format=qcow2", "-device", "virtio-gpu-pci,xres=1920,yres=1080", "-device", "virtio-keyboard-pci",
  "-netdev", "hubport,id=h1,hubid=1", "-device", "virtio-net-pci,netdev=h1,mac=52:54:00:00:00:01,romfile=",
  "-netdev", "hubport,id=h2,hubid=1", "-device", "virtio-net-pci,netdev=h2,mac=52:54:00:00:00:02,romfile=",
  "-device", "virtio-rng-pci", "-display", "none", "-serial", f"file:{log}", "-monitor", "none", "-qmp", f"unix:{sock},server,nowait"]
q = subprocess.Popen(cmd); t0 = time.time()
while not os.path.exists(sock): time.sleep(.1)
s = socket.socket(socket.AF_UNIX); s.connect(sock); f = s.makefile("rw")
def qmp(c, **kw):
    f.write(json.dumps({"execute": c, "arguments": kw}) + "\n"); f.flush()
    while True:
        r = json.loads(f.readline())
        if "return" in r or "error" in r: return r
f.readline(); qmp("qmp_capabilities")
def shot(n): qmp("screendump", filename=f"{a.out}/{n}.png", format="png")
def key(k, ms=80): qmp("send-key", keys=[{"type": "qcode", "data": k}], **{"hold-time": ms})
def text(): return open(log, errors="replace").read() if os.path.exists(log) else ""
# steps are "wait:action": wait is seconds after the previous step, or @text to wait for a log line
for st in filter(None, a.keys.split(",")):
    w, act = st.split(":", 1)
    if w.startswith("@"):
        while w[1:] not in text() and time.time() - t0 < float(a.secs) and q.poll() is None: time.sleep(.5)
    else: time.sleep(float(w))
    if q.poll() is not None: break
    if act.startswith("shot="): shot(act[5:])
    elif act.startswith("hold="): key(act[5:], 2000)
    elif act != "-": key(act)
while time.time() - t0 < float(a.secs) and q.poll() is None and "TEST DONE" not in text(): time.sleep(.5)
if q.poll() is None: shot("final"); qmp("quit")
print(f"vm ran {time.time()-t0:.0f}s"); print("\n".join(l for l in text().splitlines() if "TEST" in l or l.startswith("---")))
