// Purpose: PPUC port of examples/hw/h4_pcp_mark_935.asm.
// Expected: the same qid[15:7]==4 and VLAN[27:16]==0x14b guards, followed by
//           the verified st_pkt16 L2+14 <- r30 store of TCI 0xa14c.
// Command: python3 ppuc.py examples/ppuc/pcp_mark.c --emit-asm --unsafe-regs r30,r31
// PC 935 is reached only by hardware-offloaded routed flows.  r30/r31 were used
// by the verified assembly example; liveness.py remains authoritative.
// If loaded on hardware, finish with: python3 ppu_sdk.py release
hook routed_fastpath;

u32 qid = meta[0x1810];
u32 vlan = meta[0x1868];
if (qid[15:7] == 4) {
    if (vlan[27:16] == 0x14b) {
        qid = 0xa14c;
        set_l2_tci(qid);
    }
}
return;
