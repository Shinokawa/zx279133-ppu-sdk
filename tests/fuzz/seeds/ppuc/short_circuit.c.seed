// The right-hand inline call must not run when the left side decides.
inline u8 mark()
{
    set_l2_tci(0xabcd);
    return 1;
}

hook routed_fastpath;
const u16 expected = 53;
u8 proto = pkt.l3.u8[9];
u16 dport = pkt.l3.u16[22];
if ((proto == 6 && mark() == 1) || (proto == 17 && dport != expected)) {
    trap();
} else {
    return;
}
