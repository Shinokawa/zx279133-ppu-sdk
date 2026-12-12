// IPv4 named fields are sugar for verified PC-935 L3-relative loads.
hook routed_fastpath;
if (ip.ver_ihl == 0x45 && ip.proto == 17 && ip.ttl == 64 && udp.dport == 53) {
    trap();
} else {
    return;
}
