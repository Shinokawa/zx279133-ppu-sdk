#!/bin/sh
# SPDX-License-Identifier: MIT
# Reset a board running a lab image without power cycling: stop procd feeding the
# hardware watchdog; the SoC resets about 30 s later (a plain reboot may hang).
# Start `ppu board uboot-boot-fit` first so it catches U-Boot after the reset.
exec ssh "${1:-root@192.168.1.1}" 'ubus call system watchdog "{\"stop\": true}"'
