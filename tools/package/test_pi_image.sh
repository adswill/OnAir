#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
# Checks the Raspberry Pi image while it is mounted (called by build_pi_image.sh with TEST_HOOK): the files are in place and the
# real arm64 OnAir server, started the way systemd starts it (under qemu-user), answers on the web port.   test_pi_image.sh ROOT
set -uo pipefail
R=$1
fail=0
ok() { echo "ok    $*"; }
bad() { echo "FAIL  $*"; fail=1; }
chk() { local what=$1; shift; if "$@" >/dev/null 2>&1; then ok "$what"; else bad "$what"; fi; }

chk "onair-server is arm64" bash -c "file -L '$R/usr/bin/onair-server' | grep -q 'ARM aarch64'"
chk "server unit installed" test -f "$R/usr/lib/systemd/system/onair-server.service"
chk "server enabled" test -L "$R/etc/systemd/system/multi-user.target.wants/onair-server.service"
chk "firstboot enabled" test -L "$R/etc/systemd/system/multi-user.target.wants/onair-firstboot.service"
chk "avahi enabled" bash -c "ls '$R'/etc/systemd/system/*.wants/avahi-daemon.service"
chk "image drop-in" test -f "$R/etc/systemd/system/onair-server.service.d/image.conf"
chk "udev rules for the radios" test -f "$R/usr/lib/udev/rules.d/60-onair-sdr.rules"
chk "udev rules name RTL-SDR, HackRF and Airspy" bash -c "grep -q '1d50' '$R/usr/lib/udev/rules.d/60-onair-sdr.rules' && grep -q '0bda' '$R/usr/lib/udev/rules.d/60-onair-sdr.rules'"
chk "RTL-SDR kernel driver blacklist" test -f "$R/etc/modprobe.d/onair-rtlsdr-blacklist.conf"
chk "mdns in nsswitch" grep -q mdns "$R/etc/nsswitch.conf"
chk "onair user" bash -c "grep -q '^onair:' '$R/etc/passwd'"
chk "hostname onair" grep -qx onair "$R/etc/hostname"
chk "boot config template" test -f "$R/boot/firmware/onair-config.txt"
chk "SoapySDR modules" bash -c "ls '$R'/usr/lib/*/SoapySDR/modules*/ | grep -q ."

# run the first-boot script and the server inside the image (own hostname namespace: the runner's name must not change)
UP="--userspec=onair:plugdev"
unshare -u chroot "$R" /usr/local/sbin/onair-firstboot
chk "first start made a password file" test -s "$R/boot/firmware/onair-password.txt"
chk "pending password made" test -s "$R/var/lib/onair/app-password.pending"
PORT=8073
( cd / && HOME=/var/lib/onair unshare -u chroot $UP "$R" /usr/local/sbin/onair-image-start > /tmp/onair-image-server.log 2>&1 ) &
SP=$!
code=000
for i in $(seq 1 90); do
    code=$(curl -s -o /tmp/onair-image-page.html -w '%{http_code}' "http://127.0.0.1:$PORT/" 2>/dev/null || true)
    [ "$code" != 000 ] && break
    sleep 2
done
echo "web page answered HTTP $code after about $((i * 2)) s"
case "$code" in 200|301|302|303|401) ok "web page answers" ;; *) bad "web page answers (HTTP $code)"; tail -n 40 /tmp/onair-image-server.log ;; esac
if [ "$code" = 200 ]; then chk "page mentions OnAir" grep -qi onair /tmp/onair-image-page.html; fi
chk "password consumed by the server" test ! -e "$R/var/lib/onair/app-password.pending"
chk "settings file has the password hash" grep -q '^app_password_hash=' "$R/var/lib/onair/server.conf"
pkill -TERM -f 'onair-server --config' 2>/dev/null
wait "$SP" 2>/dev/null
tail -n 5 /tmp/onair-image-server.log

# leave the image as a new one
rm -rf "$R/var/lib/onair"/* "$R/var/lib/onair"/.[!.]* "$R/boot/firmware/onair-password.txt" "$R/etc/issue.d/onair.issue" "$R/home"/*/.config 2>/dev/null
echo onair > "$R/etc/hostname"
exit $fail
