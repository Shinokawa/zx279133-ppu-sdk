// Trap the first routed IPv4 UDP packet on the hardware fast path (PC 935),
// where r6[23:16] holds the L3 start so pkt.l3 loads are valid.
//   python3 ppuc.py examples/ppuc/proto_trap.c --emit-asm
// Run with: python3 ppu_sdk.py capture <listing> --hook 935 (routed traffic), then release.
hook routed_fastpath;

u8 proto = pkt.l3.u8[9];
if (proto == 17) {
    trap();
} else {
    return;
}
