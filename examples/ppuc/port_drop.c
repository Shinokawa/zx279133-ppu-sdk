// Purpose: PPUC version of the PC-935 UDP destination-port drop.
// Expected: only IPv4/IHL-20 frames with UDP destination port 41332 drop.
// Verified: 2026-12-11 on SG350H PPU lab v6.2-next; the generated program
//           read pkt.l3.u8[0] as 0x45 and reproduced the selective drop.
// Command: python3 ppuc.py examples/ppuc/port_drop.c --out-prefix /tmp/port_drop --emit-asm
// Hardware: python3 ppu_sdk.py load /tmp/port_drop.json
//           python3 ppu_sdk.py attach 935 7616 5000
//           sleep 8; python3 ppu_sdk.py detach || true; python3 ppu_sdk.py release
hook routed_fastpath;

if (pkt.l3.u8[0] == 0x45) {
    u16 dport = pkt.l3.u16[22];
    if (dport == 41332) {
        drop();
    } else {
        return;
    }
} else {
    return;
}
