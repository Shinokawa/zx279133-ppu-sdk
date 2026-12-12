; A deliberate backward branch is accepted by default.
.org 7616
movi r20[15:0], 3
movi r20[31:16], 0
nop
loop:
sub_imm r20[7:0], r20[7:0], 1
nop
cbr r20[7:0] != 0 -> loop
ret_hook
