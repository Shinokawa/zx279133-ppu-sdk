// Purpose: PPUC arithmetic/extended-compare example for the routed fastpath.
// Expected: IPv4 UDP protocol 17 survives +1/-1, compares <64, and traps.
// Command: python3 ppuc.py examples/ppuc/alu_compare.c --emit-asm --unsafe-regs r20,r21
// Hardware: python3 ppu_sdk.py load /tmp/alu_compare.json
//           python3 ppu_sdk.py run 935 7616
//           python3 ppu_sdk.py release
hook routed_fastpath;

u8 proto = pkt.l3.u8[9];
u8 x = proto + 1;
x = x - 1;
if (x < 64) {
    if (x == 17) trap();
}
return;
