# SPDX-License-Identifier: MIT
# Capture: stop the first packet that reaches the hook and dump its context.
#   ppu lab capture examples/asm/capture.asm --hook 561 --traffic
#   ppu lab release
.org lab
nop
nop
nop
trap
