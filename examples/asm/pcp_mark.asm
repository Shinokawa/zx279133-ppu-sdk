# SPDX-License-Identifier: MIT
# Set 802.1p PCP=5 on routed VLAN-331 -> VLAN-332 frames on the hardware fast path
# (PC 935, reached only by hardware-offloaded flows). VLAN routing setup:
# tools/device_vlan_lab.sh and tools/vlan_route_probe.c.
#   ppu lab load examples/asm/pcp_mark.asm
#   ppu lab attach 935 7616 5000
#   ppu lab release
.org lab
    ld_meta r30, META[0x1810]
    ld_meta r31, META[0x1868]
    nop
    cbr     r30[15:7] == 4 -> chk_vlan
    ret_hook
chk_vlan:
    cbr     r31[27:16] == 0x14b -> mark
    ret_hook
mark:
    movi    r30[15:0], 0xa14c
    nop
    st_pkt16 L2+14 <- r30
    nop
    ret_hook
