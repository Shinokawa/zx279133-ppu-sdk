; zfp-sqm: zx279133_sqm_ext_prog @ PC 10800..10807 in
; drivers/net/ethernet/zte/zx279133-np.c at upstream 5f586cd4.
; Extended PLCR-4K SQM hook: copy the policer select and arm bit, then return
; to the displaced factory path at PC 2336 or PC 2337.
.org 10800
.extern_target 2336, 2337
reg_copy r25[4:0], r28[30:26], mode=8, subop=0x524
cbr r28[31] == 0x0 -> 2336
copy r25[10:5], r29[31:26], mode=0
nop
reg_copy r25[11], r28[31], mode=0, subop=0x520
jmp 2337
nop
nop
