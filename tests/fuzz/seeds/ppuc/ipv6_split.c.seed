// Nested branches on the IPv6 next-header and hop-limit bytes (routed fast path).
// Not run on hardware: IPv6 routed traffic has not been traced at PC 935.
//   python3 ppuc.py examples/ppuc/ipv6_split.c --emit-asm
hook routed_fastpath;

u8 next_header = pkt.l3.u8[6];
u8 hop_limit = pkt.l3.u8[7];
if (next_header == 58) {
    if (hop_limit & (1 << 0)) {
        trap();
    } else {
        return;
    }
} else {
    if (next_header == 17) {
        return;
    } else {
        return;
    }
}
