#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
# Builds the OnAir Raspberry Pi image from the official Raspberry Pi OS Lite arm64 image (.github/workflows/pi-image.yml).
#   tools/package/build_pi_image.sh BASE.img.xz ONAIR_arm64.deb OUT.img
# TEST_HOOK=script: run with the mounted root before it is closed. Needs root, qemu-user-static + binfmt (an x86-64 runner), parted, e2fsprogs, zerofree, dosfstools. Leaves the image unmounted.
set -euo pipefail
BASE=$1; DEB=$2; OUT=$3
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/packaging/pi-image"
GROW_MB=${GROW_MB:-1700}
MNT=$(mktemp -d)
LOOP=""
cleanup() {
    set +e
    for d in dev/pts dev proc sys run; do umount -l "$MNT/$d" 2>/dev/null; done
    umount "$MNT/boot/firmware" 2>/dev/null; umount "$MNT" 2>/dev/null
    [ -n "$LOOP" ] && losetup -d "$LOOP" 2>/dev/null
    rmdir "$MNT" 2>/dev/null
}
trap cleanup EXIT

xz -dc "$BASE" > "$OUT"
truncate -s +"${GROW_MB}M" "$OUT"
LOOP=$(losetup --find --show --partscan "$OUT")
parted -s "$LOOP" resizepart 2 100%
partprobe "$LOOP" 2>/dev/null || true; sleep 1
e2fsck -fy "${LOOP}p2" || [ $? -le 1 ]
resize2fs "${LOOP}p2"
mount "${LOOP}p2" "$MNT"
mount "${LOOP}p1" "$MNT/boot/firmware"
[ -f "$MNT/boot/firmware/cmdline.txt" ] || { echo "no cmdline.txt on the boot partition"; exit 1; }

install -m 0755 /usr/bin/qemu-aarch64-static "$MNT/usr/bin/qemu-aarch64-static"
mount -t proc proc "$MNT/proc"; mount -t sysfs sys "$MNT/sys"; mount --bind /dev "$MNT/dev"; mount --bind /dev/pts "$MNT/dev/pts"
mv -f "$MNT/etc/resolv.conf" "$MNT/etc/resolv.conf.orig" 2>/dev/null || true
cp /etc/resolv.conf "$MNT/etc/resolv.conf"
printf '#!/bin/sh\nexit 101\n' > "$MNT/usr/sbin/policy-rc.d"; chmod +x "$MNT/usr/sbin/policy-rc.d"   # no service starts inside the chroot
cp "$DEB" "$MNT/tmp/onair.deb"

cat > "$MNT/tmp/setup.sh" <<'EOS'
set -eux
export DEBIAN_FRONTEND=noninteractive
apt-get update
# the .deb brings its own FFmpeg and radio libraries; the SoapySDR modules add more radios, libfaad2 the SBR of DAB+ (as the Docker image)
apt-get install -y --no-install-recommends /tmp/onair.deb avahi-daemon libnss-mdns soapysdr-module-all libfaad2 ca-certificates
getent passwd onair >/dev/null || useradd --system --home-dir /var/lib/onair --create-home --shell /usr/sbin/nologin --groups plugdev,audio onair
systemctl enable avahi-daemon.service onair-firstboot.service onair-server.service
apt-get clean
rm -rf /var/lib/apt/lists/* /tmp/onair.deb /usr/share/man/* /usr/share/info/*
EOS
chroot "$MNT" /bin/bash /tmp/setup.sh

# OnAir's own files (the .deb stays untouched)
install -m 0755 "$HERE/onair-firstboot" "$HERE/onair-image-start" "$MNT/usr/local/sbin/"
install -m 0644 "$HERE/onair-firstboot.service" "$MNT/etc/systemd/system/onair-firstboot.service"
install -d "$MNT/etc/systemd/system/onair-server.service.d" "$MNT/etc/avahi/services" "$MNT/etc/issue.d"
install -m 0644 "$HERE/onair-server-image.conf" "$MNT/etc/systemd/system/onair-server.service.d/image.conf"
install -m 0644 "$HERE/onair-avahi.service" "$MNT/etc/avahi/services/onair.service"
echo onair > "$MNT/etc/hostname"
if grep -q '^127\.0\.1\.1' "$MNT/etc/hosts"; then sed -i 's/^127\.0\.1\.1.*/127.0.1.1\tonair/' "$MNT/etc/hosts"; else printf '127.0.1.1\tonair\n' >> "$MNT/etc/hosts"; fi
chroot "$MNT" systemctl enable onair-firstboot.service onair-server.service
install -m 0644 "$HERE/onair-config.txt" "$MNT/boot/firmware/onair-config.txt"
install -m 0644 "$ROOT/docs/RASPBERRY-PI.md" "$MNT/boot/firmware/onair-readme.txt"
echo "ONAIR_IMAGE=$(basename "$DEB")" > "$MNT/etc/onair-image"

if [ -n "${TEST_HOOK:-}" ]; then "$TEST_HOOK" "$MNT"; fi   # tools/package/test_pi_image.sh: checks the mounted image (a failure stops the build)
rm -f "$MNT/usr/sbin/policy-rc.d" "$MNT/usr/bin/qemu-aarch64-static" "$MNT/tmp/setup.sh"
mv -f "$MNT/etc/resolv.conf.orig" "$MNT/etc/resolv.conf" 2>/dev/null || true
df -h "$MNT" | tail -1
sync
for d in dev/pts dev proc sys; do umount "$MNT/$d"; done
umount "$MNT/boot/firmware"; umount "$MNT"
zerofree -v "${LOOP}p2"
losetup -d "$LOOP"; LOOP=""
ls -l "$OUT"
