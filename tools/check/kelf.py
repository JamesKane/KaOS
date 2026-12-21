# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# A small ELF64 little-endian reader for the kernel checks (LLD-01.1 §8, LLD-12.6 §4.6):
# sections, program headers, symbols and RELA relocations of an executable or a relocatable
# object. Enough for RISC-V kernels; not a general ELF library.

import struct
from dataclasses import dataclass
from pathlib import Path

SHT_SYMTAB = 2
SHT_RELA = 4
SHT_NOBITS = 8
SHF_ALLOC = 0x2
SHN_UNDEF = 0
SHN_ABS = 0xFFF1
ET_REL = 1
ET_EXEC = 2
PT_DYNAMIC = 2
PT_INTERP = 3

# RISC-V relocation types (psABI).
R_RISCV = {
    0: "R_RISCV_NONE", 1: "R_RISCV_32", 2: "R_RISCV_64", 3: "R_RISCV_RELATIVE",
    16: "R_RISCV_BRANCH", 17: "R_RISCV_JAL", 18: "R_RISCV_CALL", 19: "R_RISCV_CALL_PLT",
    20: "R_RISCV_GOT_HI20", 23: "R_RISCV_PCREL_HI20", 24: "R_RISCV_PCREL_LO12_I",
    25: "R_RISCV_PCREL_LO12_S", 26: "R_RISCV_HI20", 27: "R_RISCV_LO12_I", 28: "R_RISCV_LO12_S",
    29: "R_RISCV_TPREL_HI20", 30: "R_RISCV_TPREL_LO12_I", 31: "R_RISCV_TPREL_LO12_S",
    32: "R_RISCV_TPREL_ADD", 33: "R_RISCV_ADD8", 34: "R_RISCV_ADD16", 35: "R_RISCV_ADD32",
    36: "R_RISCV_ADD64", 37: "R_RISCV_SUB8", 38: "R_RISCV_SUB16", 39: "R_RISCV_SUB32",
    40: "R_RISCV_SUB64", 43: "R_RISCV_ALIGN", 44: "R_RISCV_RVC_BRANCH", 45: "R_RISCV_RVC_JUMP",
    51: "R_RISCV_RELAX", 52: "R_RISCV_SUB6", 53: "R_RISCV_SET6", 54: "R_RISCV_SET8",
    55: "R_RISCV_SET16", 56: "R_RISCV_SET32", 57: "R_RISCV_32_PCREL", 58: "R_RISCV_IRELATIVE",
    59: "R_RISCV_PLT32", 60: "R_RISCV_SET_ULEB128", 61: "R_RISCV_SUB_ULEB128",
}


@dataclass
class Section:
    index: int
    name: str
    type: int
    flags: int
    addr: int
    offset: int
    size: int
    link: int
    info: int
    entsize: int


@dataclass
class Symbol:
    name: str
    value: int
    size: int
    info: int
    shndx: int

    @property
    def bind(self) -> int:
        return self.info >> 4


@dataclass
class Reloc:
    section: Section      # the section the relocation applies to
    offset: int
    type: str
    symbol: Symbol
    addend: int


class Elf:
    def __init__(self, path: Path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        d = self.data
        if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 1:
            raise ValueError(f"{path}: not a little-endian ELF64 file")
        (self.type, _machine, _version, self.entry, phoff, shoff, _flags, _ehsize, phentsize,
         phnum, shentsize, shnum, shstrndx) = struct.unpack_from("<HHIQQQIHHHHHH", d, 16)
        raw = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * shentsize) for i in range(shnum)]
        strtab = raw[shstrndx]
        self.sections = [Section(i, self._str(strtab[4], r[0]), r[1], r[2], r[3], r[4], r[5], r[6],
                                 r[7], r[9]) for i, r in enumerate(raw)]
        self.segments = [struct.unpack_from("<IIQQQQQQ", d, phoff + i * phentsize)
                         for i in range(phnum)]
        self.symbols: list[Symbol] = []
        for s in self.sections:
            if s.type == SHT_SYMTAB:
                names = self.sections[s.link]
                for i in range(s.size // 24):
                    n, info, _other, shndx, value, size = struct.unpack_from(
                        "<IBBHQQ", d, s.offset + i * 24)
                    self.symbols.append(Symbol(self._str(names.offset, n), value, size, info, shndx))
                break

    def _str(self, base: int, off: int) -> str:
        end = self.data.index(b"\0", base + off)
        return self.data[base + off:end].decode()

    def section(self, name: str) -> Section | None:
        return next((s for s in self.sections if s.name == name), None)

    def section_bytes(self, s: Section) -> bytes:
        return b"" if s.type == SHT_NOBITS else self.data[s.offset:s.offset + s.size]

    def symbol(self, name: str) -> Symbol | None:
        return next((s for s in self.symbols if s.name == name and s.shndx != SHN_UNDEF), None)

    def relocs(self):
        for s in self.sections:
            if s.type != SHT_RELA:
                continue
            target = self.sections[s.info]
            for i in range(s.size // 24):
                off, info, addend = struct.unpack_from("<QQq", self.data, s.offset + i * 24)
                t = info & 0xFFFFFFFF
                yield Reloc(target, off, R_RISCV.get(t, f"R_RISCV_{t}"), self.symbols[info >> 32],
                            addend)

    def symbol_section(self, sym: Symbol) -> Section | None:
        """The section a defined symbol lies in: by index, or (for an absolute symbol in a linked
        file, such as a linker-script label) by address."""
        if 0 < sym.shndx < len(self.sections):
            return self.sections[sym.shndx]
        if sym.shndx == SHN_ABS and self.type == ET_EXEC:
            for s in self.sections:
                if s.flags & SHF_ALLOC and s.size and s.addr <= sym.value < s.addr + s.size:
                    return s
        return None
