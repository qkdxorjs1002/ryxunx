#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Let NetworkManager own DHCP, DNS and sharing for the FKI link only.
set -euo pipefail
export LC_ALL=C
profile=ryxunx-xnu0
command -v nmcli >/dev/null || { echo 'NetworkManager is required' >&2; exit 1; }
case ${1:-status} in
    status)
        nmcli -f DEVICE,TYPE,STATE device status
        ;;
    up)
        [[ -e /sys/class/net/xnu0 && -e /sys/module/fki ]] || {
            echo 'Load a matching FKI with the xnu0 link first' >&2; exit 1;
        }
        if nmcli -g connection.id connection show "$profile" >/dev/null 2>&1; then
            echo "Existing profile $profile. Check it with nmcli." >&2
            exit 1
        fi
        nmcli connection add save no type ethernet ifname xnu0 con-name "$profile" \
            connection.autoconnect no ipv4.method shared ipv4.never-default yes ipv6.method disabled
        uuid=$(nmcli -g connection.uuid connection show "$profile")
        if ! nmcli -w 20 connection up uuid "$uuid" ifname xnu0; then
            nmcli connection delete uuid "$uuid"
            exit 1
        fi
        printf 'Temporary FKI shared uplink active. To stop, run this script with down %s\n' "$uuid"
        ;;
    down)
        id=${2:?Pass the UUID printed by up}
        [[ $(nmcli -g connection.id connection show uuid "$id") == "$profile" &&
           $(nmcli -g connection.interface-name connection show uuid "$id") == xnu0 &&
           $(nmcli -g ipv4.method connection show uuid "$id") == shared ]] || exit 1
        nmcli connection delete uuid "$id"
        ;;
    *) echo 'Usage: uplink.sh [status|up|down UUID]' >&2; exit 2 ;;
esac
