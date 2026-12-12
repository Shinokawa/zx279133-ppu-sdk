#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu

cleanup() {
    nft -a list chain inet fw4 forward |
        sed -n '/comment "sg350h-lab"/s/.* handle //p' |
        while read -r handle; do
            nft delete rule inet fw4 forward handle "$handle"
        done
    if nft list chain inet fw4 sglab_forward >/dev/null 2>&1; then
        nft flush chain inet fw4 sglab_forward
        nft delete chain inet fw4 sglab_forward
    fi
    for interface in sglab331 sglab332; do
        if ip link show "$interface" >/dev/null 2>&1; then
            ip link del "$interface"
        fi
    done
}

if [ "$(cat /tmp/sysinfo/board_name)" != star,sg350h ]; then
    printf '%s\n' 'Use this experiment on the SG350H.' >&2
    exit 1
fi

port_a=${2:-41331}
port_b=${3:-41332}

case "${1:-}" in
    setup)
        if ip link show sglab331 >/dev/null 2>&1 ||
           ip link show sglab332 >/dev/null 2>&1 ||
           nft list chain inet fw4 sglab_forward >/dev/null 2>&1; then
            printf '%s\n' 'The experiment is already configured. Clean it up first.' >&2
            exit 1
        fi
        [ "$(cat /proc/sys/net/ipv4/ip_forward)" = 1 ]
        nft list chain inet fw4 forward >/dev/null
        trap cleanup EXIT
        ip link add link br-lan name sglab331 type vlan id 331
        ip link add link br-lan name sglab332 type vlan id 332
        ip addr add 198.18.133.1/24 dev sglab331
        ip addr add 198.18.134.1/24 dev sglab332
        ip link set sglab331 up
        ip link set sglab332 up
        ip neigh replace 198.18.133.2 lladdr 02:00:00:00:ab:31 nud permanent dev sglab331
        ip neigh replace 198.18.134.2 lladdr 02:00:00:00:ab:32 nud permanent dev sglab332
        nft -f - <<RULES
add chain inet fw4 sglab_forward
add rule inet fw4 sglab_forward iifname "sglab331" oifname "sglab332" ip saddr 198.18.133.2 ip daddr 198.18.134.2 udp sport $port_a udp dport $port_b counter accept
add rule inet fw4 sglab_forward iifname "sglab332" oifname "sglab331" ip saddr 198.18.134.2 ip daddr 198.18.133.2 udp sport $port_b udp dport $port_a counter accept
insert rule inet fw4 forward iifname "sglab331" oifname "sglab332" jump sglab_forward comment "sg350h-lab"
insert rule inet fw4 forward iifname "sglab332" oifname "sglab331" jump sglab_forward comment "sg350h-lab"
RULES
        trap - EXIT
        printf 'Router MAC: '
        cat /sys/class/net/br-lan/address
        ;;
    offload)
        nft list chain inet fw4 sglab_forward >/dev/null
        nft list flowtable inet fw4 ft | grep -q 'flags offload'
        if nft list chain inet fw4 sglab_forward | grep -q 'flow add @ft'; then
            printf '%s\n' 'Offload rules are already enabled for the experiment.' >&2
            exit 1
        fi
        nft -f - <<RULES
insert rule inet fw4 sglab_forward iifname "sglab331" oifname "sglab332" ip saddr 198.18.133.2 ip daddr 198.18.134.2 udp sport $port_a udp dport $port_b ct state established counter flow add @ft accept
insert rule inet fw4 sglab_forward iifname "sglab332" oifname "sglab331" ip saddr 198.18.134.2 ip daddr 198.18.133.2 udp sport $port_b udp dport $port_a ct state established counter flow add @ft accept
RULES
        ;;
    show)
        grep -E "sport=$port_a dport=$port_b|sport=$port_b dport=$port_a" /proc/net/nf_conntrack || true
        nft list chain inet fw4 sglab_forward
        grep -E '(^4b01|^4c01).* queue ' /sys/kernel/debug/zx279133-flows-19000000.ethernet || true
        ;;
    cleanup)
        cleanup
        ;;
    *)
        printf 'Usage: sh %s setup|offload|show|cleanup\n' "$0" >&2
        exit 2
        ;;
esac
