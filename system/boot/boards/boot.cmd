# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# What U-Boot runs from a KaOS card, and in a test run on a board (LLD-12.3 §4.1, LLD-12.4 §4.2).
# `mkimage script` makes the script of it: names between two at-signs come from the board's
# board.toml ([script]) or from the command line, IF:name to END keeps its lines if the name is
# set, and lines that begin with # are left out.
#
# U-Boot's shell: numbers are hexadecimal; `exit` does nothing in a script that `source` called, so
# all that follows a check stands inside its `if`; a variable in single quotes is read when the
# text runs, and loses its backslashes when it is set, so an operator there stands in double quotes.

# ---- The SoC's watchdog (LLD-12.3 §4.2): @wdt@ is its address without the last two digits.
@IF:wdt@
setenv kaos_clk 'setexpr.l v *@wdt_clock@ "|" 3; setexpr.l v ${v} "&" fffffffb; mw.l @wdt_clock@ ${v}'
setenv kaos_key 'mw.l @wdt@b0 baba; mw.l @wdt@b4 eb10'
setenv kaos_kick 'run kaos_key; mw.l @wdt@c8 1'
setenv kaos_stop 'run kaos_clk; run kaos_kick; run kaos_key; mw.l @wdt@b8 0; sleep 1'
setenv kaos_arm 'run kaos_clk; run kaos_key; mw.l @wdt@bc ${kaos_time}; run kaos_kick; run kaos_key; mw.l @wdt@b8 3; setexpr.l v *@wdt_reset@ "|" 10; mw.l @wdt_reset@ ${v}; run kaos_key; mw.l @wdt@c0 0'
@END@
@IF:no_wdt@
setenv kaos_kick true
setenv kaos_stop true
setenv kaos_arm true
@END@

# ---- A network card that U-Boot used writes into memory that is the kernel's by then.
@IF:mac0@
setenv kaos_quiet 'setexpr.l v *${word} "&" 3; if itest ${v} == 3; then mw.l ${mac}1e4 0; mw.l ${mac}00c 0; mw.l ${mac}108 0; mw.l ${mac}104 0; mw.l ${mac}004 0; fi'
@END@

# ---- One file: fetched, its size and its CRC-32 right. crc32 writes the sum big-endian and itest
# reads it little-endian, so mkimage puts it in with its bytes swapped.
@IF:run@
setenv kaos_get 'tftpboot ${at} kaos/@board@/@run@/${file}'
@END@
@IF:card@
setenv kaos_get 'load ${devtype} ${devnum}:${distro_bootpart} ${at} kaos/${file}'
@END@
setenv kaos_file 'run kaos_kick; setenv good 0; if run kaos_get; then if itest 0x${filesize} == 0x${size}; then run kaos_kick; crc32 ${at} ${filesize} @scratch@; if itest.l *@scratch@ == 0x${crc}; then setenv good 1; fi; fi; fi; if test ${good} = 0; then setenv kaos_bad ${file}; fi'

@IF:run@
echo "KaOS run @run@"
version
sbi
@END@

@IF:card@
echo "KaOS card @BUILD@: board @board@, ${devtype} ${devnum}:${distro_bootpart}"
@IF:pmic_wdt@
if wdt dev @pmic_wdt@; then wdt stop; else echo "KaOS: no watchdog @pmic_wdt@ here"; fi
@END@
run kaos_stop
setenv kaos_args
setenv kaos_harness
setenv kaos_server
setenv kaos_ip
if load ${devtype} ${devnum}:${distro_bootpart} @env@ kaos/board.env; then env import -t -r @env@ ${filesize} kaos_args kaos_harness kaos_server kaos_ip; fi

# A card that waits for test runs. It does not leave this loop.
if test "${kaos_harness}" = 1; then
setenv kaos_time ff00
run kaos_arm
setenv netretry no
setenv autoload no
setenv ipaddr
if test -n "${kaos_ip}"; then setenv ipaddr ${kaos_ip}; fi
while true; do
run kaos_kick
if test -z "${ipaddr}"; then dhcp; echo "KaOS board @board@: address ${ipaddr}"; fi
setenv serverip ${kaos_server}
echo "KaOS board @board@: waiting"
if tftpboot @script@ kaos/@board@/next.scr; then source @script@; fi
sleep 3
done
fi
@END@

setenv kaos_bad
setenv at @kernel@
setenv file kernel
setenv size @SIZE:kernel@
setenv crc @CRC:kernel@
run kaos_file
setenv at @bootfs@
setenv file bootfs.img
setenv size @SIZE:bootfs@
setenv crc @CRC:bootfs@
run kaos_file
setenv at @tree@
setenv file @board@.dtb
setenv size @SIZE:tree@
setenv crc @CRC:tree@
run kaos_file

if test -n "${kaos_bad}"; then
@IF:run@
echo "KaOS run @run@: bad ${kaos_bad}"
@END@
@IF:card@
while true; do echo "KaOS cannot start: kaos/${kaos_bad} is missing or damaged"; sleep a; done
@END@
else

@IF:fresh@
mw.l @panic@ 0 4
@END@

# The memory (LLD-12.3 §4.3): the bytes of the firmware's own tree, put into ours.
setenv kaos_ram 0
setenv n 0
setenv from2 0
fdt addr ${fdtcontroladdr}
if fdt get addr from @memory@ reg; then fdt get size n @memory@ reg; fi
if fdt get addr from2 @memory2@ reg; then true; else setenv from2 0; fi
fdt addr @tree@
fdt resize 1000
fdt get addr to @memory@ reg
if itest ${n} == 20; then cp.b ${from} ${to} 20; setenv kaos_ram 1; fi
if itest ${n} == 10; then cp.b ${from} ${to} 10; setenv kaos_ram 1; if itest ${from2} != 0; then setexpr to2 ${to} + 10; cp.b ${from2} ${to2} 10; fi; fi
if test ${kaos_ram} = 0; then echo "KaOS: the firmware does not say how much memory there is"; fi
fdt print @memory@ reg

@IF:mac0@
setenv mac @mac0@
setenv word @mac0_word@
run kaos_quiet
@END@
@IF:mac1@
setenv mac @mac1@
setenv word @mac1_word@
run kaos_quiet
@END@

setenv bootargs "@ARGS@ ${kaos_args}"
@IF:run@
setenv bootargs "@ARGS@"
@END@
setenv fdt_high ffffffffffffffff
setenv initrd_high ffffffffffffffff
@IF:run@
setenv kaos_time @limit@
run kaos_arm
@END@
booti @kernel@ @bootfs@:@SIZE:bootfs@ @tree@
echo "KaOS: booti came back"
@IF:card@
while true; do echo "KaOS cannot start: U-Boot refused the kernel"; sleep a; done
@END@
fi
