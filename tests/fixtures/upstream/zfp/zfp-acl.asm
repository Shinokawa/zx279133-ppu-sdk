; zfp-acl: sg351_mac_up_plcr_v2_tramp @ PC 10808..10823 in
; drivers/net/ethernet/zte/zx279133-np.c at upstream 5f586cd4.
; Direct multi-port L3/PPPoE LAN-ingress SMAC upload policer (CALL 2450).
; The VID-enable copy at PC 10811 remains raw because its predicate encoding
; has not been verified independently.
.org 10808
.extern_target 622, 2450
breg_branch 622, check_wan, r23[26]
check_wan:
breg_branch 622, clear_vid, r12[17]
clear_vid:
clr r3[31:0]
.word 0x0500c09c00005a0b
nop
key_copy KEY[0..1] <- r3[15:0]
ld_key KEY[2], PKT[0x80c], low16=0x0525
zcam_lookup 9
breg_branch 622, upload_limit, r18[31]
upload_limit:
reg_copy r8[0], r37[31], mode=0, subop=0x520
nop
call 2450, cond=0x1800
movi r8[0], 0x0
jmp 622
nop
nop
