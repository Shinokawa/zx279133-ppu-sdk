// Purpose: document the intentionally disabled packet-store feature.
// Expected: a clear PPUC compile error before register selection:
//   not supported until hardware-verified: packet stores ...
// Command: python3 ppuc.py examples/ppuc/qos_mark.c --emit-asm --unsafe-regs r20
// This is not a verified QoS field mapping and must not be used on hardware.
hook lan_egress;

u8 tos = pkt.l3.u8[8];
pkt.l3.u8[8] = tos;
return;
