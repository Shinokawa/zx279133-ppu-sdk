# Test fixture: an older upstream ZWRT runtime program (zfp-esp, then named D-10,
# at commit 5f41b29) rebuilt in assembler2 syntax; it must assemble bit-identically to the upstream words.
# CBR words are spelled with their hardware meaning (bit 10 = NEQ).
.org 11856
.region 11856 11903
.extern_target 6006
.extern_target 6039
.extern_target 6264
.extern_target 6293
.extern_target 6558
.extern_target 6597
.extern_target 6759
breg_branch pc_11861, pc_11857, r10[3] ; branch is_ipv6 -> 11861 : 11857
pc_11857:
ld_pkt r16, PKT[0x2812], subop=0x520 ; LD_PKT SPR[16] <- L3+9 (v4 proto)
nop ; NOP (RAW guard)
cbr r16[7:0] != 0x12 -> 6006 ; upstream comment says ==50; encoded word is NEQ 18 -> PC 6006
jmp 6264 ; branch -> PC 6264
pc_11861:
ld_pkt r16, PKT[0x280c], subop=0x520 ; LD_PKT SPR[16] <- L3+6 (v6 nexthdr)
nop ; NOP (RAW guard)
cbr r16[7:0] != 0x12 -> 6039 ; upstream comment says ==50; encoded word is NEQ 18 -> PC 6039
jmp 6264 ; branch -> PC 6264
nop ; pad
nop ; pad
nop ; pad
breg_branch pc_11873, pc_11869, r10[3] ; branch is_ipv6 -> 11873 : 11869
pc_11869:
ld_pkt r16, PKT[0x2812], subop=0x520 ; LD_PKT SPR[16] <- L3+9
nop ; NOP (RAW guard)
cbr r16[7:0] != 0x12 -> 6293 ; upstream comment says ==50; encoded word is NEQ 18 -> PC 6293
jmp 6558 ; branch -> PC 6558
pc_11873:
ld_pkt r16, PKT[0x280c], subop=0x520 ; LD_PKT SPR[16] <- L3+6
nop ; NOP (RAW guard)
cbr r16[7:0] != 0x12 -> 6293 ; upstream comment says ==50; encoded word is NEQ 18 -> PC 6293
jmp 6558 ; branch -> PC 6558
nop ; pad
nop ; pad
nop ; pad
breg_branch pc_11885, pc_11881, r10[3] ; branch is_ipv6 -> 11885 : 11881
pc_11881:
ld_pkt r2, PKT[0x2812], subop=0x520 ; LD_PKT SPR[2] <- L3+9
nop ; NOP (RAW guard)
cbr r2[7:0] != 0x12 -> 6597 ; upstream comment says ==50; encoded word is NEQ 18 -> PC 6597
jmp pc_11892 ; branch -> PC 11892 (D-12)
pc_11885:
ld_pkt r2, PKT[0x280c], subop=0x520 ; LD_PKT SPR[2] <- L3+6
nop ; NOP (RAW guard)
cbr r2[7:0] != 0x12 -> 6597 ; upstream comment says ==50; encoded word is NEQ 18 -> PC 6597
jmp pc_11892 ; branch -> PC 11892 (D-12)
nop ; pad
nop ; pad
nop ; pad
pc_11892:
ld_meta r2, META[0x1860] ; LD_META SPR[2] <- meta[0x1860]
nop ; NOP (RAW guard)
movi r2[29], 0x1 ; MOVI SPR[2][29] <- 1 (L3_UNFRAG)
movi r2[31:30], 0x0 ; MOVI SPR[2][31:30] <- 0b00
nop ; NOP (RAW guard)
.word 0x040000100000061b ; st_meta (partial): Metadata store from SPR/RES; address packing is pending. ; ST_META meta[0x1860] <- SPR[2]
nop ; NOP (store guard)
jmp 6759 ; branch -> PC 6759 (skip 6753 clear)
nop ; pad
nop ; pad
nop ; pad
nop ; pad
