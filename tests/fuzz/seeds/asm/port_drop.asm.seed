# SPDX-License-Identifier: MIT
# Drop routed IPv4 UDP/TCP frames whose destination port is 41332 on the hardware
# fast path (PC 935); everything else continues on the normal path. PC 4286 is
# the factory drop routine.
#   ppu lab load examples/asm/port_drop.asm
#   ppu lab attach 935 7616 5000
#   ppu lab release
# Deploy permanently with the user slot:
#   ppu pack examples/asm/port_drop.asm --hook 935 -o zx279133-ppu-user.bin
.org lab
.extern_target 4286
    ld_pkt  r28, PKT[0x282c], subop=0x521
    nop
    cbr     r28[15:0] == 0xa174 -> drop
    ret_hook
drop:
    jmp     4286
