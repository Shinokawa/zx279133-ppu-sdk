// C-style fallthrough; break leaves the switch.
hook routed_fastpath;
u8 proto = pkt.l3.u8[9];
switch (proto) {
case 17:
    trap();
case 6:
    return;
default:
    drop();
}
