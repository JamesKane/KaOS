#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# make.sh <clang> <ld.lld> <source dir> <crt dir> <out>: rld_test's images, with the pinned Clang and
# LLD and what KaOS's driver would pass them.
set -e
cc=$1 ld=$2 src=$3 crt=$4 out=$5
target="--target=riscv64-unknown-elf -march=rv64gc_zba_zbb -mabi=lp64d"
mkdir -p "$out/other"
$cc $target -I"$crt" -c "$src/note.S" -o "$out/note.o"
image() { # name, output, options and libraries...
	name=$1 file=$2
	shift 2
	pic=-fPIC
	[ "$name" != prog ] || pic=-fPIE
	$cc $target $pic -O1 -ffreestanding -DIMAGE_"$name" -c "$src/images.c" -o "$out/$name.o"
	$ld --eh-frame-hdr --hash-style=gnu -z relro -z now -z separate-code -z nocopyreloc \
		-z max-page-size=4096 --pack-dyn-relocs=relr --defsym=__kaos_isa_need=7 \
		"$out/note.o" "$out/$name.o" -o "$out/$file" "$@"
}
lib() { # name, options and libraries...
	n=$1
	shift
	image "$n" "lib$n.so" -shared -soname "lib$n.so" "$@"
}
cd "$out"
lib b
lib v --version-script="$src/v.map"
image v1 libv1.so -shared -soname libv.so --version-script="$src/v1.map"
image self runtime_loader -shared -soname runtime_loader.so.1
lib ghost
lib a -z undefs
lib c liba.so
lib a libc.so -z undefs
image prog prog -T "$src/prog.lds" -pie --no-undefined --export-dynamic liba.so libb.so libc.so libv.so
lib helper
lib kit --version-script="$src/private.map"
lib user libkit.so
lib addon libhelper.so -z undefs
lib fixed
lib large
lib broken -z undefs
lib orphan libghost.so
rm -f libghost.so
