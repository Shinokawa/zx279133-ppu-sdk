; zfp-esp: zx279133_esp_rss_ext_prog @ PC 5272..5303 in
; drivers/net/ethernet/zte/zx279133-np.c at upstream 5f586cd4.
; Role-inverted dual-stack IPsec ESP discriminator for the three RSS hooks.
; Sub0/Sub1 use SPR[16]; Sub2 uses SPR[2] to preserve the live QID.
.org 5272
.extern_target 8198, 8231, 8456, 8465, 8730, 8741, 11856

; Sub0: caller PC 8196 no_pc; r6[23:16] already holds L3_off.
breg_branch sub0_v6, sub0_v4, r10[3]
sub0_v4:
ld_pkt r16, PKT[0x2812], subop=0x520
nop
cbr r16[7:0] != 0x32 -> sub0_miss
jmp 8198
sub0_v6:
ld_pkt r16, PKT[0x280c], subop=0x520
nop
cbr r16[7:0] != 0x32 -> sub0_miss
jmp 8231
sub0_miss:
jmp 8456

; Sub1: caller PC 8464 no_pc; prime L3_off before the packet load.
add_r r6[23:16], r6[7:0], r18[15:8]
breg_branch sub1_v6, sub1_v4, r10[3]
sub1_v4:
ld_pkt r16, PKT[0x2812], subop=0x520
nop
cbr r16[7:0] != 0x32 -> sub1_miss
jmp 8465
sub1_v6:
ld_pkt r16, PKT[0x280c], subop=0x520
nop
cbr r16[7:0] != 0x32 -> sub1_miss
jmp 8465
sub1_miss:
jmp 8730

; Sub2: caller PC 8740 no_pc; use SPR[2] so SPR[16] remains live.
add_r r6[23:16], r6[7:0], r18[15:8]
breg_branch sub2_v6, sub2_v4, r10[3]
sub2_v4:
ld_pkt r2, PKT[0x2812], subop=0x520
nop
cbr r2[7:0] != 0x32 -> sub2_miss
jmp 8741
sub2_v6:
ld_pkt r2, PKT[0x280c], subop=0x520
nop
cbr r2[7:0] != 0x32 -> sub2_miss
jmp 8741
sub2_miss:
jmp 11856
