# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Behind boot.cmd's definitions (card-registers.qtest). Each register has a value before that a line
# which was left out would leave.
mw.l 86000000 5a5a5a5a 40
mw.l 860000c0 5a5a5a5a 4
mw.l 86010000 77777777 100
mw.l 86011000 77777777 100
mw.l @wdt_clock@ fffffffc
mw.l @wdt_reset@ 1
mw.l @mac0_word@ 7
mw.l @mac1_word@ 1
echo "stop:"
run kaos_stop
md.l 860000b0 8
md.l @wdt_clock@ 1
echo "arm:"
setenv kaos_time 6400
run kaos_arm
md.l 860000b0 8
md.l @wdt_reset@ 1
echo "kick:"
mw.l 860000b0 0 8
run kaos_kick
md.l 860000b0 8
echo "mac0:"
setenv mac @mac0@
setenv word @mac0_word@
run kaos_quiet
md.l 86010000 4
md.l 86010100 4
md.l 860101e0 4
echo "mac1:"
setenv mac @mac1@
setenv word @mac1_word@
run kaos_quiet
md.l 86011000 4
md.l 86011100 4
md.l 860111e0 4
echo "registers: end"
while true; do sleep a; done
