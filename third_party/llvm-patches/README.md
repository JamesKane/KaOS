<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Patches to LLVM

These add the target `riscv64-unknown-kaos` to the LLVM that `tools/versions.txt` pins
([LLD-10.5](../../docs/lld/10.5-clang-lld-port.md) §4.2). They are licensed as LLVM is, Apache-2.0 WITH
LLVM-exception, and written to be sent upstream. This file alone is BSD-2-Clause.

`tools/llvm-kaos build` applies them to a copy of `KAOS_LLVM_SRC` and builds Clang and LLD into a
cache; `check-llvm-patches` tests that they apply. `series` gives the order.

To change one: apply the series to a checkout of the pinned tag with `git am`, amend the commit,
and export with
`git format-patch --no-signature --zero-commit --no-numbered <tag>`. Patches 0001 to
0004 carry tests, which `tools/llvm-kaos build` runs; 0008 has one for hdrgen, which
the `sysroot` sub-build runs. The rest of 0008, and 0006, 0007, 0009 and 0010, change code that only a KaOS sysroot
compiles: the `sysroot` sub-build compiles it and its QEMU tests run it. 0005 is in a Clang for
KaOS alone (tracker D-106).
