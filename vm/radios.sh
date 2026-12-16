#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Runs inside the private QEMU guest only. Never run a test AP on a physical radio.
set -eu
test -e /sys/module/mac80211_hwsim
for w in wlan0 wlan1; do
    readlink -f "/sys/class/net/$w/device" | grep -q '/mac80211_hwsim/'
done
ip link set eth0 up
udhcpc -q -n -t 4 -T 2 -i eth0 -s /bin/true
echo "RX PASS lan=dhcp-e1000e"

cat >/run/ap.conf <<'AP'
interface=wlan0
driver=nl80211
ssid=ryxunx-vm
hw_mode=g
channel=1
AP
hostapd -B -P /run/ap.pid /run/ap.conf
ip addr add 192.0.2.1/24 dev wlan0
ip link set wlan1 up
timeout 8 iw dev wlan1 connect -w ryxunx-vm 2412
iw dev wlan1 link | grep -q 'Connected to'
ip addr add 192.0.2.2/24 dev wlan1
# Packet counters across the AP avoid local routing between same-host IPs.
timeout 5 sh -c 'until iw dev wlan0 station dump | grep -q "rx packets:"; do sleep 0.05; done'
echo "RX PASS wifi=hwsim-associated"

# No physical Bluetooth controller is attached to this guest.
test ! -e /sys/class/bluetooth/hci0
btvirt -l2 &
btpid=$!
timeout 8 sh -c 'until btmgmt info | grep -q "hci1:"; do sleep 0.1; done' || {
    ls -l /sys/class/bluetooth
    btmgmt info
    exit 1
}
for i in 0 1; do
    readlink -f /sys/class/bluetooth/hci$i | grep -q 'virtual\|vhci'
    timeout 4 btmgmt -i "$i" le on
    timeout 4 btmgmt -i "$i" power on
done
timeout 4 btmgmt -i 0 advertising on
timeout 4 btmgmt -i 0 info | grep "current settings" | grep -qw advertising
timeout 6 btmgmt -i 1 find -l | grep -m1 -q 'dev_found'
echo "RX PASS ble=virtual-le-advertisement-received"
kill "$btpid"
kill "$(cat /run/ap.pid)"
