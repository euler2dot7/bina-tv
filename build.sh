#!/bin/bash
# Turn Raspberry Pi OS Lite (64-bit) into the Bina TV image: bina-tv.img. Needs no root.
#
#   ./build.sh                    use the newest Raspberry Pi OS Lite
#   ./build.sh --base FILE|URL    use this image instead (.img or .img.xz)
#   ./build.sh --refresh          fetch packages, browser, ad blocker and block lists again
#   ./build.sh --test             also boot the result in virtual machines and test it
#   ./build.sh --check            only check the tools and config.env
#
# Every step remembers what it was made from, so a second run only repeats what changed.
set -euo pipefail
cd "$(dirname "$(realpath "$0")")"; umask 077
export PATH=$PATH:$PWD/build/tools/usr/bin:/usr/sbin:/sbin MTOOLS_SKIP_CHECK=1
LATEST=https://downloads.raspberrypi.com/raspios_lite_arm64_latest
base=$LATEST; refresh=; run_tests=; only_check=
while [ $# -gt 0 ]; do case $1 in
    --base) base=${2:?--base needs a file or an address}; shift ;;
    --refresh) refresh=1 ;; --test) run_tests=1 ;; --check) only_check=1 ;;
    *) sed -n '2,10p' "$0" | cut -c3-; [ "$1" = --help ] || [ "$1" = -h ]; exit ;;
esac; shift; done
say() { printf '\n\033[1m%s\033[0m\n' "$*"; }
die() { echo "build.sh: $*" >&2; exit 1; }

# --- 1. tools and settings
missing=; need="curl xz sfdisk fuse2fs mke2fs e2fsck resize2fs dumpe2fs debugfs mkfs.fat mcopy mmd unshare newuidmap python3 sha256sum"
[ -z "$run_tests" ] || need="$need qemu-system-aarch64 qemu-img ffmpeg"
for c in $need; do command -v "$c" >/dev/null || missing="$missing $c"; done
[ -z "$missing" ] || die "missing tools:$missing (see README.md, Requirements)"
unshare --user --map-root-user --map-auto --mount true 2>/dev/null || die "this user cannot create user namespaces (see README.md, Requirements)"
if [ "$(uname -m)" != aarch64 ]; then
    grep -qs '^flags:.*F' /proc/sys/fs/binfmt_misc/qemu-aarch64 || die "ARM programs cannot run here: install qemu-user-static with binfmt support (see README.md, Requirements)"
fi
[ -f config.env ] || die "no config.env yet: cp config.example.env config.env, then fill it in"
chmod 600 config.env; . ./config.env
[ -n "${WIFI_SSID:-}" ] && [ "$(printf %s "$WIFI_SSID" | wc -c)" -le 32 ] || die "WIFI_SSID must have 1 to 32 characters"
[[ ${#WIFI_PASSWORD} -ge 8 && ${#WIFI_PASSWORD} -le 63 ]] || die "WIFI_PASSWORD must have 8 to 63 characters"
[[ ${SSH_USER:-} =~ ^[a-z][a-z0-9_-]{0,30}$ && ! $SSH_USER =~ ^(root|pi|tv|share)$ ]] || die "SSH_USER must be lower case letters and digits, and not root, pi, tv or share"
[ -n "${SSH_PASSWORD:-}" ] || die "SSH_PASSWORD is empty"
[[ ${WIFI_COUNTRY:=IT} =~ ^[A-Z]{2}$ ]] || die "WIFI_COUNTRY must be two capital letters"
[[ ${TIMEZONE:=Europe/Rome} =~ ^[A-Za-z0-9_+/-]+$ ]] || die "TIMEZONE does not look like Europe/Rome"
[[ ${WEB_LANGUAGE:=en} =~ ^[a-z]{2}$ ]] || die "WEB_LANGUAGE must be two lower case letters"
mkdir -p build download
key=${SSH_KEY:-}; key=${key/#\~/$HOME}
if [ -n "$key" ]; then grep -qE '^(ssh|ecdsa|sk-)' "$key" 2>/dev/null || die "SSH_KEY is not a public key file: $key"; cp "$key" build/authorized_keys; else : > build/authorized_keys; fi
echo "Tools and settings are fine."; [ -z "$only_check" ] || exit 0

# --- helpers: a step is skipped when its result was made from the same input
hash() { { for f in "$@"; do if [ -f "$f" ]; then cat "$f"; else echo "$f"; fi; done; } | sha256sum | cut -c1-24; }
fresh() { [ -e "build/$1" ] && [ "$(cat "build/$1.key" 2>/dev/null)" = "$2" ]; }
stage() {  # stage <new image> <image to start from> <script> <key>
    if fresh "$1" "$4"; then echo "$3: nothing changed"; return; fi
    echo "$3: running, log in build/$1.log"
    rm -f "build/$1.key"; cp --reflink=auto "build/$2" "build/$1.tmp"
    if ! ./lib/ns.sh "build/$1.tmp" "$3" . > "build/$1.log" 2>&1; then tail -25 "build/$1.log" >&2; die "$3 failed, full log in build/$1.log"; fi
    e2fsck -fn "build/$1.tmp" >/dev/null 2>&1 || die "$3 left a damaged filesystem"
    mv "build/$1.tmp" "build/$1"; echo "$4" > "build/$1.key"
}

# --- 2. the base image: download, check, split into its two partitions
say "Base image"
if [[ $base == http*://* ]]; then
    url=$(curl -fsSIL --retry 5 -o /dev/null -w '%{url_effective}' "$base"); file=download/${url##*/}
    if [ ! -f "$file" ] || ! (cd download && sha256sum -c --quiet "${file##*/}.sha256" 2>/dev/null); then
        echo "downloading $url"; curl -fL --retry 5 -C - -o "$file" "$url"; curl -fsSL --retry 5 -o "$file.sha256" "$url.sha256"
        (cd download && sha256sum -c "${file##*/}.sha256") || { rm -f "$file"; die "the download is damaged, please run again"; }
    fi
else file=$base; [ -f "$file" ] || die "no such file: $file"; fi
echo "using $file"
k_base=$(sha256sum < "$file" | cut -c1-24)
if ! fresh root.ext4 "$k_base"; then
    rm -f build/root.ext4.key
    case $file in *.xz) xz -dkc -T0 "$file" > build/base.img ;; *) cp --reflink=auto "$file" build/base.img ;; esac
    parts=$(sfdisk -J build/base.img 2>/dev/null | python3 -c 'import json, sys
p = json.load(sys.stdin)["partitiontable"]["partitions"]; assert len(p) == 2
print(*[x[k] for x in p for k in ("start", "size")])' 2>/dev/null) || die "expected a boot and a root partition: $file is not a Raspberry Pi OS Lite image"
    read -r s1 n1 s2 n2 <<< "$parts"
    part() { dd if=build/base.img of="$1" bs=4M iflag=skip_bytes,count_bytes skip=$(($2 * 512)) count=$(($3 * 512)) conv=sparse status=none; }
    part build/boot.fat "$s1" "$n1"; part build/root.ext4 "$s2" "$n2"; rm build/base.img
    truncate -s "$((n2 * 512 / 1048576 + 2200))M" build/root.ext4   # room to install packages
    e2fsck -fy build/root.ext4 >/dev/null 2>&1 || [ $? -le 1 ]; resize2fs build/root.ext4 >/dev/null 2>&1
    echo "$k_base" > build/root.ext4.key
fi
[ -f build/diskid ] || od -An -N4 -tx4 /dev/urandom | tr -d ' \n' > build/diskid
debugfs -R "cat /etc/os-release" build/root.ext4 2>/dev/null | sed -n 's/^PRETTY_NAME=/system: /p'

# --- 3. packages for the TV, and beside it a compiler in a throw-away copy
say "Software"
[ -z "$refresh" ] || rm -f build/pkgs.ext4.key build/browser.ext4.key
U=overlay/usr/local/sbin/bina-update
k_pkgs=$(hash "$k_base" stages/packages.sh); k_dev=$(hash "$k_base" stages/toolchain.sh)
stage dev.ext4 root.ext4 stages/toolchain.sh "$k_dev" & dev=$!
stage pkgs.ext4 root.ext4 stages/packages.sh "$k_pkgs"; stamp=$(stat -c %Y build/pkgs.ext4)
k_browser=$(hash "$k_pkgs" "$stamp" stages/browser.sh $U "$WEB_LANGUAGE"); stage browser.ext4 pkgs.ext4 stages/browser.sh "$k_browser"
k_slim=$(hash "$k_browser" "$(stat -c %Y build/browser.ext4)" stages/slim.sh); stage slim.ext4 browser.ext4 stages/slim.sh "$k_slim"
wait $dev
k_bin=$(hash "$k_dev" stages/compile.sh launcher/bina-tv.c test/shim.c)
if ! fresh bina-tv "$k_bin"; then
    echo "stages/compile.sh: running"; ./lib/ns.sh build/dev.ext4 stages/compile.sh . > build/compile.log 2>&1 || { tail -25 build/compile.log >&2; die "the launcher does not compile"; }
    echo "$k_bin" > build/bina-tv.key
fi

# --- 4. our files and settings, then pack everything into one small image
say "Image"
cp --reflink=auto build/slim.ext4 build/final.ext4
./lib/ns.sh build/final.ext4 stages/finalize.sh . > build/finalize.log 2>&1 || { tail -25 build/finalize.log >&2; die "stages/finalize.sh failed"; }
./lib/repack.sh build/final.ext4 build/packed.ext4; mv build/packed.ext4 build/final.ext4

ID=$(cat build/diskid); BOOT=128; ROOT=$(($(stat -c %s build/final.ext4) / 1048576))   # sizes in MB
rm -rf build/bootfiles build/final.fat; mkdir build/bootfiles; mcopy -s -m -i build/boot.fat ::/ build/bootfiles/
(cd build/bootfiles   # a Pi 3 needs none of these
 rm -rf initramfs* kernel_2712.img start4* fixup4* start_db.elf fixup_db.dat start_cd.elf fixup_cd.dat start_x.elf fixup_x.dat bcm2711* bcm2712* user-data meta-data network-config
 for f in bootcode.bin start.elf fixup.dat kernel8.img bcm2710-rpi-3-b.dtb bcm2710-rpi-3-b-plus.dtb overlays/vc4-kms-v3d.dtbo; do [ -s "$f" ] || { echo "the base image has no $f" >&2; exit 1; }; done)
mkfs.fat -F 32 -n BOOTFS -i "$ID" -C build/final.fat $((BOOT * 1024)) >/dev/null; mcopy -s -m -i build/final.fat build/bootfiles/* ::/
sed "s/@DISKID@/$ID/" boot/cmdline.txt > build/cmdline.txt
mcopy -o -i build/final.fat build/cmdline.txt boot/config.txt ::/; mmd -i build/final.fat ::/tv; mcopy -o -i build/final.fat boot/tv/* ::/tv/

rm -f build/new.img; truncate -s $((8 + BOOT + ROOT))M build/new.img
printf 'label: dos\nlabel-id: 0x%s\nstart=16384, size=%s, type=c\nstart=%s, type=83\n' "$ID" $((BOOT * 2048)) $(((8 + BOOT) * 2048)) | sfdisk -q build/new.img
dd if=build/final.fat of=build/new.img bs=1M seek=8 conv=notrunc,sparse status=none
dd if=build/final.ext4 of=build/new.img bs=1M seek=$((8 + BOOT)) conv=notrunc,sparse status=none
mv build/new.img bina-tv.img; chmod 600 bina-tv.img
{ echo "base: ${file##*/}"; debugfs -R "cat /var/lib/dpkg/status" build/final.ext4 2>/dev/null | awk '/^Package:/{p=$2} /^Version:/ && p ~ /^(linux-image-rpi-v8|network-manager|mpv|cage|samba)$/{print p": "$2}'
  sed -n 's/^\(ungoogled-chromium-.*\|uBO.*\)$/\1/p' build/browser.ext4.log; echo "yt-dlp: $(debugfs -R 'cat /opt/yt-dlp/VERSION' build/final.ext4 2>/dev/null)"; } | tee build/versions.txt
say "bina-tv.img is ready ($((8 + BOOT + ROOT)) MB). It contains your passwords: do not share it."
if [ -n "$run_tests" ]; then say "Tests"; exec ./test/run.sh; fi
echo "Write it to a card (find the name with lsblk):  sudo dd if=bina-tv.img of=/dev/sdX bs=4M conv=fsync status=progress"
