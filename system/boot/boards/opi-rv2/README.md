<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Orange Pi RV2

| File | What |
|---|---|
| `board.toml` | Addresses and arguments for the boot script and for `tools/board-run` (LLD-12.3 §2, LLD-12.4 §3.2) |
| `opi-rv2.dtb` | The devicetree that the kernel gets (LLD-12.3 §4.3) |
| `opi-rv2.fixup.dtsi` | What is ours in it |

**The devicetree's source** is `arch/riscv/boot/dts/spacemit/k1-orangepi-rv2.dts` of Linux **v7.4**
(`87b69755cfd3`), GPL-2.0 OR MIT, taken under MIT, with the fixup after it. Of the headers that it
includes only numbers are in the blob. Made with `dtc` 1.7.2; to make it again after a change of the
fixup or of the version, which is then to be written here:

```
tools/make-test-dtbs --dtc <dtc> --linux <Linux at that tag> --only opi-rv2.dtb
```

`tree_test` compares it with what the kernel and the drivers need, and with `board.toml`.
