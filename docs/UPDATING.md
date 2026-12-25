# Updating

## Build on a newer Raspberry Pi OS

```sh
./build.sh --test
```

This uses the newest Raspberry Pi OS Lite (64-bit). The versions that went into the image are in `build/versions.txt`.

To repeat a build with the same base system, name it. Older ones are in the
[archive](https://downloads.raspberrypi.com/raspios_lite_arm64/images/):

```sh
./build.sh --base https://downloads.raspberrypi.com/raspios_lite_arm64/images/<folder>/<file>.img.xz
```

Packages, browser and block lists always come in their current version, so two builds on different days are not identical.

## If the build stops

It prints the end of the log; the whole one is `build/<step>.log`.

| Message | Probable cause | Look at |
|---|---|---|
| `Unable to locate package ...` | renamed in a newer Debian | `stages/packages.sh`, and `keep` in `stages/slim.sh` |
| `refusing: would remove a needed package` | something we keep now depends on something in `drop` | take it out of `drop` in `stages/slim.sh` |
| `missing command: ...` | a tool moved to another package | `stages/packages.sh` |
| `usermod: user 'pi' does not exist` | the default user changed | top of `stages/finalize.sh` |
| `the base image has no ...` | boot files renamed | step 4 in `build.sh` |
| `missing libraries: ...` | the browser needs a new library | `stages/packages.sh` |
| `expected a boot and a root partition` | new partition layout, or not a Raspberry Pi OS Lite image | step 2 in `build.sh` |

A build can succeed and still be broken, so use `--test` for a new base system. `test/run.sh` runs the tests alone.
Pictures of the TV screen and logs are in `build/vm`.

## If a test fails

- `build/vm/net/serial.log`: WiFi, DHCP, internet sharing, ad blocking, SSH, shared folder, phone remote
- `build/vm/ui/`: the TV screen after each key press, and `serial.log`
- `build/vm/pi3.log`: the real Pi 3 kernel. There is no graphics chip in the emulator, so "the TV screen could not start" is expected there.

`test/host-launcher.sh <command>` runs the launcher on your PC without being able to switch the PC off. Always use it: the
launcher has a Power tile.

## A box that is already running

- Block lists and YouTube support: refreshed every day.
- Browser and ad blocker: `sudo bina-update browser`
- Everything else: build a new image and write it to the card. This erases the card, so first copy what you want to keep:
  `/media/Share`, saved YouTube channels (`/home/tv/.config/bina-tv`), and `tv/apps.conf` and `tv/playlist.m3u` on the boot
  partition if you edited them there.

`apt upgrade` on the box has not been tested.
