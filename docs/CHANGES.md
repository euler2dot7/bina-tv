# Changes compared with Raspberry Pi OS Lite

Everything is applied by the scripts in `stages/` and the files in `overlay/`, which are copied to `/`. The lists here
explain them; the files are what counts.

## Boot

| Change | Why | Where |
|---|---|---|
| No initramfs, no rainbow screen, no boot delay, no camera or panel probing | faster start | `boot/config.txt` |
| Bluetooth and headphone jack off | not used; HDMI becomes the only sound output | `boot/config.txt` |
| Boot messages shown on HDMI, 1080p at 60 Hz forced | problems are visible even when the launcher does not start | `boot/cmdline.txt` |
| 128 MB boot partition with only the Pi 3 files. Removed: `start4*`, `fixup4*`, `bcm2711*`, `bcm2712*`, `kernel_2712.img`, camera and debug firmware, cloud-init files | smaller image | `build.sh` |
| The launcher starts right after the disks are mounted, before the network | the picture comes first | `bina-tv.service` |
| First boot expands the root partition, creates SSH keys | every card gets its own keys | `bina-firstboot` |
| Samba and NFS start 25 s later | they do not slow down the start | `bina-share.timer` |

## Users and access

| Change | Why |
|---|---|
| User `pi` becomes `tv`: no password, no login, no sudo. It owns the screen. | a break-in through the browser gets little |
| New user `SSH_USER` with sudo | administration |
| SSH password accepted only for that user and only from private addresses; root only with a key | `overlay/etc/ssh/sshd_config.d/bina-tv.conf` |
| New user `share` (1990), owner of everything in `/media/Share` | one owner for Samba and NFS |

## Network

| Change | Where |
|---|---|
| Your WiFi, on WPA2: the Pi 3 radio is unreliable on routers that mix WPA2 and WPA3 | `stages/finalize.sh` |
| WiFi menu on the TV: a root helper behind a socket that only the user `tv` can open. Only root can change the network or read its passwords | `bina-wifi`, `bina-wifi.socket`, `conf.d/bina-tv.conf` |
| WiFi not blocked at first boot, country set | `rfkill_default.conf`, `stages/finalize.sh` |
| Ethernet shares the WiFi: `10.42.0.1/24` with DHCP, DNS and NAT | `ethernet-share.nmconnection` |
| Own NAT rules, loaded before NetworkManager: its own attempt can time out at first boot | `share.nft` |
| Local DNS with a block list of ads, trackers and telemetry, refreshed daily | `NetworkManager/`, `bina-update` |
| NetworkManager's internet check is off | it calls an outside server |

## Added software

| | What for |
|---|---|
| `bina-tv` (`launcher/bina-tv.c`) | home screen, lists, YouTube search, on-screen keyboard, status and problems |
| `bina-remote`, `remote.html` | the phone remote: Python standard library only, started on demand, stops when idle; refuses requests from other sites and from public addresses |
| `bina-yt` | YouTube search and channels without Google's app or an account |
| `bina-play` | mpv straight to the display |
| `bina-web` | one full-screen browser window through `cage` |
| `tv-web/` | small browser extension: arrow keys on any page, YouTube without ads and only in formats a Pi 3 can decode, RaiPlay without tracking consent |
| `bina-cec`, `cec.toml` | the TV's remote as a keyboard |
| `bina-usb` | USB drives appear under `/media`, read-only, so they can be pulled at any time |
| `bina-wifi` | looks for WiFi networks and joins one; a failed try goes back to the network that worked |
| `bina-netinfo`, `bina-failed@.service`, `bina-booted.service` | tell the launcher about WiFi and failed services |
| `bina-update` | `lists`, `youtube` (both daily), `browser` (by hand) |
| Packages | mpv, cage, seatd, SDL2, Mesa, Inter font, Samba, NFS server, v4l-utils, ir-keytable, alsa-utils, nftables, dnsmasq |

### Browser

ungoogled-chromium replaces Chromium. Metrics, sync, sign-in, search suggestions, third-party cookies and the Privacy
Sandbox are off (`policies/managed/bina-tv.json`). uBlock Origin Lite keeps its default lists and the one for
`WEB_LANGUAGE`, because the browser compiles all lists at each start.

uBlock's folder needs a `_metadata` subfolder that the user `tv` can write to. Without it the browser **silently does not
load uBlock**. `bina-update` creates it, the build checks it, and the tests load an ad to prove it.

## Removed software

About 230 packages: compilers, kernel headers and the Pi 5 kernel, firmware for other WiFi chips, Bluetooth, cloud-init,
camera tools, modem support, manual pages, documentation and translations. The full rules are at the top of
`stages/slim.sh`; `keep` always wins, and the step refuses to continue if a needed package would go.

## Services and memory

- Off: Bluetooth, cron, ModemManager, udisks, text login on HDMI, automatic apt runs, waiting for the network, NFS 3 and its portmapper, NetBIOS.
- Compressed swap in RAM, never on the card (`zram-generator.conf.d`). Logs stay in memory, at most 16 MB.
