<div align="center">

# 📺 Bina TV

**Turn a Raspberry Pi 3 into an ad-free TV box that also shares your WiFi over Ethernet.**<br>
One command, no root, and a card image that is ready at first boot.

[![Check](https://github.com/euler2dot7/bina-tv/actions/workflows/check.yml/badge.svg)](https://github.com/euler2dot7/bina-tv/actions/workflows/check.yml)
![Raspberry Pi 3 / 3B+](https://img.shields.io/badge/Raspberry%20Pi-3%20%2F%203B%2B-c51a4a?logo=raspberrypi&logoColor=white)
![Raspberry Pi OS Lite 64-bit](https://img.shields.io/badge/Raspberry%20Pi%20OS-Lite%2064--bit-a80030?logo=debian&logoColor=white)
![Launcher written in C](https://img.shields.io/badge/launcher-C%20%2B%20SDL2-00599c?logo=c&logoColor=white)
![Builds without root](https://img.shields.io/badge/build-no%20root-2ea44f?logo=gnubash&logoColor=white)
[![Last commit](https://img.shields.io/github/last-commit/euler2dot7/bina-tv)](https://github.com/euler2dot7/bina-tv/commits/main)

[Build it](#build-it) · [Update](#update-to-a-newer-raspberry-pi-os) · [How it works](#how-it-works) · [Make it yours](#make-it-yours) · [Every change](docs/CHANGES.md)

<img src="docs/tv.png" width="800" alt="TV home screen with eight tiles: Live TV, YouTube, RaiPlay, Videos, YouTube TV, Browser, Network and Power">

</div>

## What you get

| | |
|---|---|
| 🚀 **Light TV launcher** | Written in C, draws straight to HDMI without a desktop. Use the TV's own remote (HDMI-CEC), a keyboard or a phone. |
| 📱 **Phone remote** | Open `http://bina-tv.local`: buttons, typing, YouTube search, opening links on the TV. |
| ▶️ **YouTube without ads** | Search, channels and saved channels, without an account. |
| 📡 **Live TV and videos** | RaiPlay, your own M3U channels, videos from USB or the shared folder, and a web browser. |
| 🛡️ **Ads and trackers blocked twice** | In DNS, also for the device on the Ethernet port, and in the browser: ungoogled-chromium with uBlock Origin Lite. |
| 🔌 **WiFi in, Ethernet out** | Joins your WiFi and shares it on the Ethernet port, with DHCP. Pick another WiFi on the TV: Network, OK. |
| 📁 **Shared folder and SSH** | Samba and NFS, visible on the TV under Videos. |
| 🩺 **Says what is wrong** | Boot messages on HDMI, then WiFi, power, heat, memory-card and service problems on the home screen. |

```mermaid
flowchart LR
    R((Home WiFi)) -- WiFi --> P[Bina TV<br>Raspberry Pi 3]
    P -- HDMI --> T[TV]
    P -- "Ethernet: DHCP, DNS, no ads" --> C[PC or console]
    F[Phone or laptop] -. "remote, shared folder" .-> P
```

<div align="center">
<img src="docs/remote.png" width="800" alt="Phone remote: the buttons, the list of apps, and the power menu in dark mode">
</div>

## Build it

```sh
git clone https://github.com/euler2dot7/bina-tv && cd bina-tv
cp config.example.env config.env      # then fill in WiFi, SSH user and passwords
./build.sh                            # makes bina-tv.img
lsblk                                 # find the name of the SD card
sudo dd if=bina-tv.img of=/dev/sdX bs=4M conv=fsync status=progress
```

Check `/dev/sdX` twice: `dd` erases whatever you name. The card needs 4 GB or more; the first boot expands the system over all of it.

> `config.env` and `bina-tv.img` contain your passwords. Git ignores both. Do not publish an image you built.

### Requirements

A Linux PC with 30 GB of free disk space, an internet connection, and:

| | Arch Linux (tested) | Debian / Ubuntu (package names, not tested) |
|---|---|---|
| Build | `curl xz e2fsprogs fuse2fs mtools dosfstools python qemu-user-static qemu-user-static-binfmt` | `curl xz-utils e2fsprogs fuse2fs mtools dosfstools fdisk uidmap python3 qemu-user-static binfmt-support` |
| `--test` | `qemu-system-aarch64 qemu-img ffmpeg` | `qemu-system-arm qemu-utils ffmpeg` |

Your user needs a range in `/etc/subuid` and `/etc/subgid`, which most systems set up by default. Ubuntu 24.04 and later
also restrict user namespaces; `sudo sysctl kernel.apparmor_restrict_unprivileged_userns=0` allows them until the next reboot.
`./build.sh --check` tells you what is missing.

## Update to a newer Raspberry Pi OS

Nothing is patched by hand, so there is nothing to port. Run the build again:

```sh
./build.sh --test                     # newest Raspberry Pi OS Lite, then test the result
./build.sh --base some-image.img.xz   # or a particular image, by file or address
./build.sh --refresh                  # same system, but newest packages, browser and block lists
```

A step runs again only when something it depends on changed. If a new system renamed or dropped something this project
needs, the build stops and names it. [docs/UPDATING.md](docs/UPDATING.md) says where to look then, how to go back to an
older image, and how to update a box that is already running.

Last tested with: `2026-12-24-raspios-trixie-arm64-lite`, ungoogled-chromium 159.0.8154.112, uBlock Origin Lite 2026.1223.54 and yt-dlp 2026.12.12.

## How it works

| Step | File | What it does |
|---|---|---|
| 1 | `build.sh` | Downloads the base image, checks its SHA-256, splits it into boot and root partitions |
| 2 | `stages/packages.sh` | Installs what the TV needs |
| 3 | `stages/browser.sh` | Installs ungoogled-chromium, uBlock Origin Lite, yt-dlp and the DNS block list from their own projects |
| 4 | `stages/slim.sh` | Removes what a Pi 3 used as a TV does not need |
| 5 | `stages/toolchain.sh`, `stages/compile.sh` | Compiles `launcher/` in a separate throw-away copy |
| 6 | `stages/finalize.sh` | Creates the users, copies `overlay/`, applies `config.env`, chooses the services |
| 7 | `build.sh` | Packs everything tightly and adds `boot/` |

The stages run inside the ARM system through QEMU, in a user namespace with a FUSE mount (`lib/ns.sh`), which is why no root is needed.

**[docs/CHANGES.md](docs/CHANGES.md) lists every change compared with the stock system, and why.**

## Make it yours

These are on the first partition of the card, so you can edit them on any computer, without building again:

- `tv/apps.conf`: the tiles on the home screen
- `tv/playlist.m3u`: the live channels
- `config.txt`, `cmdline.txt`: hardware settings; the screen mode is `video=` in `cmdline.txt`

In the repository they are in `boot/`.

## Use it

| | |
|---|---|
| Phone remote | `http://bina-tv.local` |
| SSH | `ssh <SSH_USER>@bina-tv.local` |
| Shared folder | `smb://bina-tv.local/Share` or NFS 4 `bina-tv.local:/media/Share`. If Windows refuses without a password, use the SSH user and password. |
| Change WiFi | Network, OK, choose a network, type the password with the remote, a keyboard or the phone. Networks that worked are remembered. |
| Unblock a site | add `server=/example.com/#` to `/etc/NetworkManager/dnsmasq.d/bina-tv.conf`, then restart NetworkManager |

- **Do not plug the Ethernet port into your home router.** The Pi hands out addresses there.
- **Made for a home network you trust.** Anybody on it can use the remote and read and write the shared folder without a password.
  The SSH password works only from private addresses, but choose a good one: that user has `sudo`.

## Known limits

- Made for the Pi 3 only. Files for other models are removed; [docs/CHANGES.md](docs/CHANGES.md) shows which.
- Tested in virtual machines, which cannot test the graphics chip, hardware video decoding, HDMI sound, HDMI-CEC, the real WiFi radio or the real boot time.
- Ads that are part of the video stream itself cannot be blocked, and YouTube still knows what you watch.
- The browser is not updated by itself. Run `sudo bina-update browser` now and then, or build again.
- The WiFi menu does not do hidden networks or sign-in with a user name (802.1X), and the Pi 3 may not manage networks that only offer WPA3.
- Firmware for USB WiFi adapters is removed; only the built-in WiFi works.

## Not included

The build downloads these from their own projects, each under its own licence:
[Raspberry Pi OS](https://www.raspberrypi.com/software/), [ungoogled-chromium](https://github.com/ungoogled-software/ungoogled-chromium),
[uBlock Origin Lite](https://github.com/uBlockOrigin/uBOL-home), [yt-dlp](https://github.com/yt-dlp/yt-dlp),
[HaGeZi DNS blocklists](https://github.com/hagezi/dns-blocklists).
This project is not affiliated with Raspberry Pi, YouTube or Rai.
