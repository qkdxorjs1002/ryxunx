#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Runs inside the private QEMU guest only. Never run a test AP on a physical radio.
set -eu
umask 077
test "$(cat /sys/class/dmi/id/product_name)" = ryxunx-fki-test
test -e /sys/module/mac80211_hwsim
for w in wlan0 wlan1; do
    readlink -f "/sys/class/net/$w/device" | grep -q '/mac80211_hwsim/'
done
ip link set eth0 up
cat >/run/lease <<'LEASE'
#!/bin/sh
set -eu
case "$1" in
    bound|renew)
        test "$interface" = eth0
        test "$ip" = 10.0.2.15
        ip addr add "$ip/24" dev eth0
        ;;
esac
LEASE
chmod 700 /run/lease
udhcpc -q -n -t 4 -T 2 -i eth0 -s /run/lease
ip addr show dev eth0 | grep -Fq '10.0.2.15/24'
arping -I eth0 -w 6 -c 2 10.0.2.2 >/dev/null
echo "RX PASS lan=dhcp-e1000e"
echo 'RX PASS lan=virtual-gateway-arp'

# The credential exists for one isolated VM boot. Do not print it.
psk=$(od -An -N32 -tx1 /dev/urandom | tr -d ' \n')
test "${#psk}" = 64
cat >/run/ap.conf <<AP
interface=wlan0
driver=nl80211
ssid=ryxunx-vm
hw_mode=g
channel=1
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_psk=$psk
AP
cat >/run/sta.conf <<STA
ctrl_interface=/run/wpa
network={
    ssid="ryxunx-vm"
    proto=RSN
    key_mgmt=WPA-PSK
    pairwise=CCMP
    psk=$psk
}
STA
unset psk
# Exercise the actual simulated link in both directions. Namespace
# separation prevents the local routing table from satisfying the pings.
unshare -n sh -c 'ip link set lo up; touch /run/sta-ready; exec sleep 180' &
station=$!
timeout 6 sh -c 'until test -e /run/sta-ready; do sleep .1; done'
sta() { nsenter -t "$station" -n "$@"; }
iw phy "$(basename "$(readlink -f /sys/class/net/wlan1/phy80211)")" set netns "$station"
test ! -e /sys/class/net/wlan1
hostapd -B -P /run/ap.pid /run/ap.conf
ip addr add 192.0.2.1/24 dev wlan0
sta ip link set wlan1 up
sta wpa_supplicant -B -P /run/sta.pid -Dnl80211 -i wlan1 -c /run/sta.conf -f /run/wpa.log
timeout 18 sh -c 'until wpa_cli -p /run/wpa -i wlan1 status | grep -q "^wpa_state=COMPLETED"; do sleep .25; done' ||
    { tail -12 /run/wpa.log; exit 1; }
sta iw dev wlan1 link | grep -q 'Connected to'
wpa_cli -p /run/wpa -i wlan1 status | grep -q '^pairwise_cipher=CCMP'
sta ip addr add 192.0.2.2/24 dev wlan1
echo "RX PASS wifi=hwsim-associated"
sta ping -I wlan1 -c 3 -s 1024 -w 10 192.0.2.1 | grep -q ' 0% packet loss'
ping -I wlan0 -c 3 -s 1024 -w 10 192.0.2.2 | grep -q ' 0% packet loss'
echo 'RX PASS wifi=virtual-wpa2-ccmp namespaces=2 packets=6 loss=0'

# Test through the actual FKI frame queues. The peer, station and cable
# endpoint are isolated network namespaces. No default route or NAT.
# eth1/eth2 are connected only to each other by a private QEMU hub.
test -d /sys/class/net/eth1 && test -d /sys/class/net/eth2
unshare -n sh -c 'ip link set lo up; touch /run/cable-ready; exec sleep 120' &
cable_pid=$!
unshare -n sh -c 'ip link set lo up; touch /run/peer-ready; exec sleep 120' &
peer_pid=$!
timeout 6 sh -c 'until test -f /run/cable-ready && test -f /run/peer-ready; do sleep .1; done'
peer() { nsenter -t "$peer_pid" -n "$@"; }
cable() { nsenter -t "$cable_pid" -n "$@"; }
test -d /sys/module/rx_machine_test
ip addr show dev xnu0 | grep -Fq '192.168.77.1/24'
insmod /rx_net_test.ko
/opt/iproute2/ip link set rxpeer0 netns "$peer_pid"
/opt/iproute2/ip link set eth2 netns "$cable_pid"
test ! -e /sys/class/net/rxpeer0 && test ! -e /sys/class/net/eth2
ip addr add 198.51.100.1/24 dev eth1
ip link set eth1 up
peer ip link set rxpeer0 up
peer ip addr add 192.168.77.2/24 dev rxpeer0
cable ip link set eth2 up
cable ip addr add 198.51.100.2/24 dev eth2
peer ip route add 192.0.2.0/24 via 192.168.77.1
peer ip route add 198.51.100.0/24 via 192.168.77.1
sta ip route add 192.168.77.0/24 via 192.0.2.1
cable ip route add 192.168.77.0/24 via 198.51.100.1
timeout 8 sh -c 'until grep -qx 1 /sys/class/net/eth1/carrier; do sleep .1; done'
for nic in wlan0 eth1 xnu0; do echo 1 >"/proc/sys/net/ipv4/conf/$nic/forwarding"; done
parameters=/sys/module/rx_machine_test/parameters
frame_begin() {
    test -e /io-enabled || return 0
    old_send=$(cat "$parameters/darwin_tx")
    old_receive=$(cat "$parameters/darwin_rx")
}
frame_end() {
    test -e /io-enabled || return 0
    sent=$(cat "$parameters/darwin_tx")
    received=$(cat "$parameters/darwin_rx")
    test "$(cat "$parameters/darwin_net_errors")" = 0
    # Three echo requests and three replies must cross in each direction.
    test "$((sent-old_send))" -ge 6
    test "$((received-old_receive))" -ge 6
    echo "RX PASS Darwin network $1 tx=$((sent-old_send)) rx=$((received-old_receive)) loss=0"
}
echo 'RX CHECK FKI to Wi-Fi'
frame_begin
peer ping -I rxpeer0 -c 3 -s 1472 -w 12 192.0.2.2 | grep -q ' 0% packet loss'
sta ping -I wlan1 -c 3 -s 1088 -w 12 192.168.77.2 | grep -q ' 0% packet loss'
echo 'RX PASS FKI to WPA2 station via xnu0 packets=6 loss=0'
frame_end WPA2
echo 'RX CHECK FKI to LAN'
frame_begin
peer ping -I rxpeer0 -c 3 -s 1472 -w 12 198.51.100.2 | grep -q ' 0% packet loss'
cable ping -I eth2 -c 3 -s 1088 -w 12 192.168.77.2 | grep -q ' 0% packet loss'
echo 'RX PASS FKI to virtual e1000e cable via xnu0 packets=6 loss=0'
frame_end e1000e
for dir in rx tx; do
    test "$(cat "/sys/class/net/xnu0/statistics/${dir}_packets")" -ge 12
done
for nic in wlan0 eth1 xnu0; do echo 0 >"/proc/sys/net/ipv4/conf/$nic/forwarding"; done
peer ip link set rxpeer0 down
rmmod rx_net_test
kill "$peer_pid" "$cable_pid"
kill "$(cat /run/sta.pid)" "$(cat /run/ap.pid)"
kill "$station"

sh -e /ble.sh
