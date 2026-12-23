# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Cards for the board `virt`, which are rehearsed on a real U-Boot in QEMU (LLD-12.3 §8.1): used by
# tools/qemu-run and tests/qemu/boards/boardrun_virt. The script and the card are mkimage's; here are
# the devicetrees, which come from QEMU's own, and the changes that a test's control makes.
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOARDS = ROOT / "system/boot/boards"
UBOOT = ROOT / "build/uboot/u-boot.bin"

RAM = 0x8000_0000
FIRST_BANK = 512 << 20      # what the card's own tree says, and the first of two banks
# In boot.cmd, everything above this line only defines names.
DEFINITIONS_END = "# ---- One file"

# A control's change to boot.cmd: what is there once, and what stands there instead.
CHANGES = {
    "no-copy": [("cp.b ${from} ${to} 20;", ""), ("cp.b ${from} ${to} 10;", ""),
                ("cp.b ${from2} ${to2} 10;", "")],
    "any-name": [("${filesize} kaos_args kaos_harness kaos_server kaos_ip;", "${filesize};")],
    "no-mask": [(' setexpr.l v ${v} "&" fffffffb;', "")],
    "no-clock": [("if itest ${v} == 3; then mw.l", "if true; then mw.l")],
    "no-if": [('if test -n "${kaos_bad}"; then', "if false; then")],
}
SPOILT = "spoilt-kernel"


class CardError(Exception):
    pass


def change(text, name):
    for old, new in CHANGES[name]:
        if text.count(old) != 1:
            raise CardError(f"boot.cmd has {old!r} {text.count(old)} times, want 1 (change {name})")
        text = text.replace(old, new)
    return text


# ---- Devicetrees ----

BEGIN, END, PROP, NOP, FDT_END = 1, 2, 3, 4, 9


def edit_memory(blob, banks, name=None, second=None):
    """The tree `blob` with other memory: /memory@80000000's reg is `banks`, [(address, size)];
    `name` is the node's new name, and `second` a bank with a node of its own."""
    def u32(o):
        return int.from_bytes(blob[o:o + 4], "big")

    def cells(some):
        return b"".join(struct.pack(">QQ", *b) for b in some)

    at, strings, rsv = u32(8), u32(12), u32(16)
    names = blob[strings:strings + u32(32)]
    old = f"memory@{RAM:x}"
    out = bytearray()
    path, in_memory, found = [], False, False
    others = b""            # the node's other properties, for a second node
    reg_name = 0
    while True:
        token, start = u32(at), at
        at += 4
        if token == BEGIN:
            end = blob.index(0, at)
            node = blob[at:end].decode()
            path.append(node)
            at = (end + 4) & ~3
            in_memory = path == ["", old]
            if in_memory:
                found = True
                n = (name or old).encode() + b"\0"
                out += struct.pack(">I", BEGIN) + n + b"\0" * (-len(n) % 4)
                continue
        elif token == END:
            path.pop()
            out += struct.pack(">I", END)
            if in_memory and second:
                n = f"memory@{second[0]:x}".encode() + b"\0"
                out += struct.pack(">I", BEGIN) + n + b"\0" * (-len(n) % 4) + others
                out += struct.pack(">III", PROP, 16, reg_name) + cells([second]) + struct.pack(">I", END)
            in_memory = False
            continue
        elif token == PROP:
            size, where = u32(at), u32(at + 4)
            at = (at + 8 + size + 3) & ~3
            if in_memory:
                if names[where:names.index(0, where)] == b"reg":
                    reg_name = where
                    value = cells(banks)
                    out += struct.pack(">III", PROP, len(value), where) + value
                    continue
                others += blob[start:at]
        out += blob[start:at]
        if token == FDT_END:
            break
        if token not in (BEGIN, PROP, NOP):
            raise CardError(f"a devicetree with the token {token}")
    if not found:
        raise CardError(f"QEMU's devicetree has no /{old}")
    reserved = blob[rsv:at_end(blob, rsv)]
    s = 40 + len(reserved)
    head = struct.pack(">10I", 0xD00DFEED, s + len(out) + len(names), s, s + len(out), 40, 17, 16,
                       u32(28), len(names), len(out))
    return head + reserved + bytes(out) + names


def at_end(blob, at):
    """The end of the memory reservations that begin at `at`."""
    while any(blob[at:at + 16]):
        at += 16
    return at + 16


def card_tree(dumped):
    """What a card for `virt` has: a first bank, and room for a second, as the RV2's (§4.3)."""
    return edit_memory(dumped, [(RAM, FIRST_BANK), (0, 0)])


def firmware_tree(dumped, how, ram):
    """The firmware's own tree with its memory said in another way, and `ram` bytes of it in all."""
    if how == "two":
        return edit_memory(dumped, [(RAM, FIRST_BANK)], second=(RAM + FIRST_BANK, ram - FIRST_BANK))
    if how == "none":       # U-Boot finds it by `/memory`; the script, by its whole name, does not
        return edit_memory(dumped, [(RAM, ram)], name="memory")
    raise CardError(f"firmware-memory: two or none, not {how!r}")


# ---- The card ----

def run_mkimage(mkimage, *args):
    r = subprocess.run([str(mkimage), *map(str, args)], capture_output=True, text=True)
    if r.returncode != 0:
        raise CardError(r.stderr.strip() or f"mkimage {args[0]}: exit {r.returncode}")


def make_card(mkimage, workdir, *, kernel, bootfs, tree, args="", env=(), board=None, script=None,
              changes=()):
    """Makes <workdir>/card.img and gives its path. `board`: a board.toml, else virt's. `script`: a
    file that takes the place of all that follows boot.cmd's definitions. `env`: board.env's
    lines. `changes`: of a control."""
    work = Path(workdir)
    text = (BOARDS / "boot.cmd").read_text()
    for name in changes:
        if name != SPOILT:
            text = change(text, name)
    if script:
        at = text.index(DEFINITIONS_END)
        text = text[:at] + Path(script).read_text()
    (work / "boot.cmd").write_text(text)
    (work / "virt.dtb").write_bytes(tree)
    # A person's editor may end its lines with CR (§6).
    (work / "board.env").write_bytes("".join(line + "\r\n" for line in env).encode())
    files = ["--file", f"kernel={kernel}", "--file", f"bootfs={bootfs}", "--file", f"tree={work / 'virt.dtb'}"]
    run_mkimage(mkimage, "script", "--board", board or BOARDS / "virt/board.toml", "--in", work / "boot.cmd",
             "--out", work / "boot.scr", "--text", work / "boot.txt", "--build", "rehearsal",
             "--args", args, *files)
    if SPOILT in changes:
        data = bytearray(Path(kernel).read_bytes())
        data[len(data) // 2] ^= 0x10
        kernel = work / "spoilt-kernel"
        kernel.write_bytes(data)
    (work / "card").write_text("card virt\nboot 256M\n")
    puts = {"boot.scr": work / "boot.scr", "kaos/kernel": kernel, "kaos/bootfs.img": bootfs,
            "kaos/virt.dtb": work / "virt.dtb"}
    if env:
        puts["kaos/board.env"] = work / "board.env"
    card = work / "card.img"
    run_mkimage(mkimage, "card", "--recipe", work / "card", "--root", work, "--out", card,
             *[x for name, path in puts.items() for x in ("--put", f"{name}={path}")])
    return card
