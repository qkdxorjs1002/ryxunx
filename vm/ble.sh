#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -eu
test "$(cat /sys/class/dmi/id/product_name)" = ryxunx-fki-test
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
timeout 5 btmgmt -i 0 connectable on
timeout 5 btmgmt -i 0 advertising on
timeout 4 btmgmt -i 0 info | grep "current settings" | grep -qw advertising
timeout 6 btmgmt -i 1 find -l | grep -m1 'dev_found'
echo "RX PASS ble=virtual-le-advertisement-received"
timeout 25 /gatt
kill "$btpid"
