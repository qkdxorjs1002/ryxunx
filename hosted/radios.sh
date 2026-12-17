#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-only
# A closed lab network. No host TAP, default router, DNS, NAT, SSH, or
# physical radio. Each peer and any generated credential vanish on exit.
set -eu
umask 077
export PATH=/bin:/sbin LD_LIBRARY_PATH=/lib
step=environment
trap 'echo "RX FAIL virtual link phase=$step"' EXIT
timing() { read -r now rest </proc/uptime; echo "RX LINK phase=$step uptime=$now"; }
test "$(cat /sys/class/dmi/id/product_name)" = ryxunx-hosted-vm
test -e /sys/module/mac80211_hwsim
for w in wlan0 wlan1; do
    readlink -f "/sys/class/net/$w/device" | grep -q '/mac80211_hwsim/'
done
test ! -e /sys/class/bluetooth/hci0
test -c /dev/xnu-chan1
test -c /dev/xnu-chan3

# The two emulated e1000e ports are cabled to one another only. eth1
# is the test server, eth0 bridges to the FKI port for XNU's en0.
step=cable
timing
for nic in eth0 eth1; do
    test "$(basename "$(readlink -f /sys/class/net/$nic/device/driver)")" = e1000e
done
step=bridge
/opt/iproute2/ip link add rxlan type bridge stp_state 0 forward_delay 0
for nic in rxlan eth0 xnu0; do
    if test -e /proc/sys/net/ipv6/conf/"$nic"/disable_ipv6; then
        echo 1 > /proc/sys/net/ipv6/conf/"$nic"/disable_ipv6
    fi
    if test "$nic" != rxlan; then /opt/iproute2/ip link set "$nic" master rxlan; fi
    ip link set "$nic" up
done
ip addr add 198.51.100.1/24 dev eth1
ip link set eth1 up
timeout 6 sh -c 'until grep -qx 1 /sys/class/net/eth1/carrier; do sleep .1; done'
cat >/run/lease.conf <<'LEASE'
start 198.51.100.2
end 198.51.100.2
interface eth1
max_leases 1
lease_file /run/leases
pidfile /run/udhcpd.pid
option subnet 255.255.255.0
option lease 600
min_lease 60
LEASE
touch /run/leases
udhcpd -f /run/lease.conf >/run/lease.log 2>&1 &
server=$!
echo 'RX LINK isolated e1000e pair and FKI bridge ready'

if test -f /opt/diagnostics/rxprobe; then
    grep -qx hosted-recovery /mode
    test ! -L /opt/diagnostics/rxprobe
    # One locally built, ad hoc signed application on an isolated cable.
    # Never serve the initramfs root, its boot data, or the AP credential.
    busybox httpd -f -p 198.51.100.1:8080 -h /opt/diagnostics &
    probe_server=$!
    sleep .1
    kill -0 "$probe_server"
    echo 'RX LINK recovery framework probe ready'
fi

step=wlan
timing
if test -f /wlan-pass; then
    grep -qx hosted-recovery /mode
    grep -Eqx '[a-f0-9]{20}' /wlan-pass
    security="wpa_passphrase=$(cat /wlan-pass)"
else
    psk=$(od -An -N32 -tx1 /dev/urandom | tr -d ' \n')
    test "${#psk}" = 64
    security="wpa_psk=$psk"
    unset psk
fi
cat >/run/ap.conf <<AP
interface=wlan0
driver=nl80211
ssid=ryxunx-vm
hw_mode=g
channel=1
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
$security
AP
unset security
hostapd -B -P /run/ap.pid /run/ap.conf >/run/ap-log 2>&1
ip addr add 192.0.2.1/24 dev wlan0
# A new association can have a different client address before the old
# lease expires. Keep private addressing enabled and allow several leases.
cat >/run/wlan-lease.conf <<'LEASE'
start 192.0.2.2
end 192.0.2.9
interface wlan0
max_leases 8
lease_file /run/wlan-leases
pidfile /run/wlan-udhcpd.pid
option subnet 255.255.255.0
option lease 600
min_lease 60
LEASE
touch /run/wlan-leases
udhcpd -f /run/wlan-lease.conf >/run/wlan-lease.log 2>&1 &
wireless_server=$!
ip link set wlan1 up
/wifi wlan1 >/run/wlan-log 2>&1 &
radio=$!
echo 'RX LINK simulated WPA2 access point ready'

step=vhci
timing
btvirt -l2 >/run/bt-log 2>&1 &
owner=$!
timeout 8 sh -c 'until test -d /sys/class/bluetooth/hci1; do sleep .1; done'
for i in 0 1; do
    readlink -f /sys/class/bluetooth/hci$i | grep -q 'virtual\|vhci'
done
step=hci
timing
/bluetooth >/run/hci-log 2>&1 &
hci=$!
timeout 6 sh -c 'until grep -q HCI_CHANNEL_USER /run/hci-log; do kill -0 "$1" || exit 1; sleep .1; done' sh "$hci" ||
    { grep -E '^RX FAIL virtual HCI ' /run/hci-log || :; exit 1; }
kill -0 "$server" "$wireless_server" "$owner" "$radio" "$hci"
echo 'RX LINK virtual HCI transport ready'
touch /run/radios-ready
step=ready
timing
trap - EXIT
# The second controller belongs to the lab, never to macOS. Let XNU boot
# as soon as its transport is connected while the peer comes online.
(
    trap 'echo "RX FAIL BLE test peripheral"' EXIT
    /ble-peer
    trap - EXIT
) &
# Address probing stays on the other end of the virtual cable.
(
    # Restrict the probe to the AP. A reply over Ethernet cannot count.
    joined=0
    while kill -0 "$wireless_server" "$radio" 2>/dev/null; do
        sleep 2
        if ! iw dev wlan0 station dump | grep -Eq 'authorized:[[:space:]]+yes'; then
            if test "$joined" != 0; then echo 'RX LINK hosted WPA2 peer disconnected'; fi
            joined=0
            continue
        fi
        test "$joined" != 2 || continue
        if test "$joined" = 0; then
            echo 'RX VERIFIED hosted WPA2 peer authorized'
            joined=1
        fi
        for suffix in 2 3 4 5 6 7 8 9; do
            peer=192.0.2.$suffix
            if arping -I wlan0 -w 1 -c 1 "$peer" >/dev/null 2>&1 &&
               ping -I wlan0 -w 5 -c 3 "$peer" | grep -q ' 0% packet loss'; then
                echo 'RX VERIFIED hosted WPA2 ARP and ICMP replies=3'
                joined=2
                break
            fi
        done
    done
) &
while kill -0 "$server" "$owner" "$radio" "$hci" 2>/dev/null; do
    if arping -I eth1 -w 2 -c 1 198.51.100.2 >/dev/null 2>&1; then
        echo 'RX VERIFIED hosted Ethernet ARP response'
        if ping -I eth1 -w 5 -c 3 198.51.100.2 | grep -q ' 0% packet loss'; then
            echo 'RX VERIFIED hosted Ethernet ICMP replies=3'
        fi
        break
    fi
    sleep 1
done
