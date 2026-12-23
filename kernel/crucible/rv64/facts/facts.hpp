// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Boot facts (LLD-01.6 §2, §3): what the kernel learns about the machine from the devicetree,
// before probes. boot::parse is a pure function of the blob's bytes: the kernel calls it on the
// early window, host tests and the fuzzer call it directly. Built for the host too, like
// crucible/rv64/sv (LLD-01.8).
#pragma once

#include <cstdint>
#include <kaos/fdt/fdt.hpp>
#include <kstd/str_view.hpp>
#include <span>

namespace kaos::boot {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// ---- §2.2 limits ---------------------------------------------------------------------------
inline constexpr u32 MAX_HARTS = 64;
inline constexpr u32 MAX_CORES = 64; // LLD-01.1 §2
inline constexpr u32 MAX_RAM_RANGES = 32;
inline constexpr u32 MAX_RESERVED = 32;
inline constexpr u32 CMDLINE_MAX = 1024;
inline constexpr u32 RNG_SEED_MAX = 64;
inline constexpr u32 MAX_IMSIC_GROUPS = 4;
inline constexpr u32 MAX_OWNED = 16;    // LLD-02.6 §4.1
inline constexpr u32 MAX_FW_RANGES = 2; // LLD-02.6 §4.11.1
inline constexpr u32 MAX_IRQ_SPECS = 512;

// ---- §2.3 extensions -----------------------------------------------------------------------
enum class Ext : u8 {
	i,
	m,
	a,
	f,
	d,
	c,
	v,
	h,
	zicsr,
	zifencei,
	zba,
	zbb,
	zbc,
	zbs,
	zicbom,
	zicboz,
	zicbop,
	zicntr,
	zihpm,
	zicond,
	zihintpause,
	zawrs,
	zacas,
	zalasr,
	zfh,
	zfhmin,
	zfa,
	zkr,
	zkt,
	zvkt,
	sstc,
	svpbmt,
	svinval,
	svnapot,
	svadu,
	svade,
	sscofpmf,
	ssaia,
	smaia,
	zic64b,
	zaamo,
	zalrsc,
	count_,
};
inline constexpr u32 EXT_COUNT = u32(Ext::count_);
const char* ext_name(Ext e);
// Case-insensitive; false for a name the kernel does not know.
bool ext_from_name(kstd::StrView name, Ext& out);

struct ExtSet {
	u64 w[2] = {0, 0};
	constexpr void add(Ext e) { w[u32(e) / 64] |= u64(1) << (u32(e) % 64); }
	constexpr void remove(Ext e) { w[u32(e) / 64] &= ~(u64(1) << (u32(e) % 64)); }
	constexpr bool has(Ext e) const { return (w[u32(e) / 64] >> (u32(e) % 64)) & 1; }
	constexpr ExtSet operator&(ExtSet o) const { return {{w[0] & o.w[0], w[1] & o.w[1]}}; }
	constexpr ExtSet operator|(ExtSet o) const { return {{w[0] | o.w[0], w[1] | o.w[1]}}; }
	constexpr ExtSet minus(ExtSet o) const { return {{w[0] & ~o.w[0], w[1] & ~o.w[1]}}; }
	constexpr bool contains(ExtSet o) const
	{
		return (o.w[0] & ~w[0]) == 0 && (o.w[1] & ~w[1]) == 0;
	}
	constexpr bool operator==(const ExtSet&) const = default;
	constexpr bool empty() const { return w[0] == 0 && w[1] == 0; }
};
static_assert(sizeof(ExtSet) == 16);

template <typename... E> constexpr ExtSet ext_set(E... e)
{
	ExtSet s;
	(s.add(e), ...);
	return s;
}
// The floor (KD-2) and the P1 class mask (§2.3).
inline constexpr ExtSet FLOOR = ext_set(Ext::i, Ext::m, Ext::a, Ext::f, Ext::d, Ext::c, Ext::zicsr,
                                        Ext::zifencei, Ext::zba, Ext::zbb);
inline constexpr ExtSet CLASS = ext_set(Ext::v, Ext::h, Ext::zicbom, Ext::zicboz, Ext::svpbmt,
                                        Ext::sstc, Ext::svinval, Ext::svadu, Ext::zacas, Ext::zfh);

// Adds the extension(s) a name stands for: `g` and `b` expand (§2.3). Returns false (and adds
// nothing) for an unknown name.
bool ext_add_name(kstd::StrView name, ExtSet& set);
// §4.4.1: a `riscv,isa` string. False when unparsable (the hart is rejected IsaUnparsable).
bool parse_isa(kstd::StrView isa, ExtSet& out, u32& unknown_names);

// ---- §3.1 harts ----------------------------------------------------------------------------
enum class HartReject : u8 {
	None,
	Disabled,
	IsaUnparsable,
	BelowFloor,
	NoSv39,
	ClassMismatch,
	OverLimit
};
const char* hart_reject_name(HartReject r);

struct HartFacts {              // 96 bytes
	u64 hartid{};               // 0
	u32 node{};                 // 8
	u32 intc_phandle{};         // 12
	ExtSet ext{};               // 16
	ExtSet ext_dt{};            // 32
	u8 mmu{};                   // 48  0, 39, 48, 57
	u8 status{};                // 49  0 okay, 1 disabled, 2 fail
	u8 usable{};                // 50
	HartReject reason{};        // 51
	u16 cbom{}, cboz{}, cbop{}; // 52
	u16 class_index{};          // 58
	u32 vlenb{};                // 60
	u32 core{};                 // 64  ~0u = none
	u32 plic_s_context{};       // 68  ~0u = none
	u64 imsic_s_file_pa{};      // 72
	u64 reserved[2]{};          // 80
};
static_assert(sizeof(HartFacts) == 96);

// ---- §3.2, §3.3 ----------------------------------------------------------------------------
struct MemRange {
	u64 base, size;
	u32 flags;
	u32 pad;
};
inline constexpr u32 MEM_NO_MAP = 1;
inline constexpr u32 MEM_MEMRESERVE = 2;

enum class IntcKind : u8 { None, Plic, AiaMsi };
enum IntcReject : u32 {
	PlicHartUnrouted = 1,
	AplicDirect = 2,
	ImsicIncomplete = 4,
	AplicNoMsiParent = 8,
	ImsicGroupsOverLimit = 16,
};
struct IntcFacts {
	IntcKind kind;
	bool plic_present, aia_present;
	u32 plic_node, aplic_node, imsic_node; // struct offsets, for the interrupt walk
	u32 plic_phandle, aplic_phandle;
	u64 plic_base, plic_size;
	u32 plic_ndev;
	u64 aplic_base, aplic_size;
	u32 aplic_sources;
	u64 imsic_base[MAX_IMSIC_GROUPS], imsic_size[MAX_IMSIC_GROUPS];
	u32 imsic_groups;
	u32 imsic_ids;
	u8 guest_bits, hart_bits, group_bits, group_shift;
	u32 rejected; // IntcReject bits
};
enum class ConsoleKind : u8 { None, Ns16550 };
struct ConsoleFacts {
	ConsoleKind kind;
	u8 reg_shift, io_width, pad;
	u64 base, size;
	u32 clock_hz, baud;
	u32 irq; // its source at the chosen controller; 0 = none given
};

struct IrqSpec {
	u32 source;
	u8 dt_type; // the devicetree's IRQ_TYPE_* (1, 2, 4, 8), or 0
	u8 pad[3];
};

// §4.7, the command line.
enum class ConsoleChoice : u8 { Default, Uart, Sbi, None };
enum class IntcChoice : u8 { Default, Plic, Aia };
inline constexpr u32 LEASE_QUIESCE_MS = 1000; // LLD-02.6 §4.3
inline constexpr u32 NO_CONTIG = ~u32{0};
struct Options {
	ConsoleChoice console{};
	u8 vm{};          // 0 = default, 39, 48
	u8 panic_reset{}; // 0 or 1; 0xFF = not given
	u8 pad{};
	IntcChoice intc{};
	u32 maxcpus{};             // 0 = not given
	u32 watchdog_s{};          // 0 = not given
	u32 lease_quiesce_ms{};    // 0 = not given: LEASE_QUIESCE_MS
	u32 contig_mb = NO_CONTIG; // NO_CONTIG = not given; the contiguous pool (LLD-02.4 §4.4)
	u16 cbom{};                // 0 = not given
	ExtSet isa_add{};          // kaos.isa=
	u32 isa_unknown{};         // names in kaos.isa= the kernel does not know
};

struct BootFacts {
	u64 boot_hart{};
	u64 dtb_pa{}, dtb_size{};
	u64 dtb_copy_pa{};
	u64 timebase_hz{};
	MemRange ram[MAX_RAM_RANGES]{};
	u32 ram_count{};
	MemRange reserved[MAX_RESERVED]{};
	u32 reserved_count{};
	MemRange initrd{};      // size 0 = none
	bool initrd_rejected{}; // given but invalid (§6)
	u64 ram_dropped_bytes{};
	u64 panic_record_pa{}; // /reserved-memory kaos,panic-record, else panic_record_place's; 0 =
	                       // none
	bool qemu_virt{};      // the root node is compatible with riscv-virtio
	bool srst_broken{};    // the board's firmware has SBI SRST, and it hangs (HLD-01 §4.16)
	MemRange owned[MAX_OWNED]{}; // §4.15: registers only the kernel may use, whole pages
	u32 owned_count{};
	MemRange fw_ranges[MAX_FW_RANGES]{}; // §4.15: registers only firmware reaches
	u32 fw_range_count{};
	char cmdline[CMDLINE_MAX]{};
	u32 cmdline_len{};
	bool cmdline_truncated{};
	u8 rng_seed[RNG_SEED_MAX]{};
	u32 rng_seed_len{};
	HartFacts harts[MAX_HARTS]{};
	u32 hart_count{};
	u32 harts_over_limit{};
	u32 boot_index{}; // index of the boot hart in harts[]
	u32 cores{};      // usable harts given core numbers
	IntcFacts intc{};
	ConsoleFacts console{};
	u32 unknown_ext_names{};
	u32 bad_block_sizes{};  // §4.4 step 5
	u32 duplicate_harts{};  // §6
	u32 ignored_props{};    // §6: a property with the wrong length
	u32 reserved_ignored{}; // §4.3: dynamic /reserved-memory children
	bool has_pcie{};        // for §4.10's AIA line
	u32 device_nodes{};     // okay nodes with reg or interrupts: LLD-02.3 §4.15's D
	Options opt{};
	IrqSpec irq_specs[MAX_IRQ_SPECS]{};
	u32 n_irq_specs{};
	u32 irq_specs_dropped{};
	u32 irq_type_conflicts{};
};

// ---- §5 ------------------------------------------------------------------------------------
enum class Error : u8 {
	Ok,
	DtbInvalid, // + fdt error in `detail`
	BootHartNotInDt,
	BootHartUnusable, // + HartReject in `detail`
	NoTimebase,
	NoRam,
	NoIntc,
	ReservedOverLimit, // more reservations than MAX_RESERVED: refusing beats ignoring one
	OwnedOverLimit,    // the same for MAX_OWNED
};
const char* error_name(Error e);

struct ParseResult {
	Error error;
	u8 detail; // fdt::Error or HartReject
};

class Report;

// Everything §4.3–§4.8, §4.11, §4.12 says, from the blob alone. `report`, when given,
// receives the entries for what is found along the way (RESERVED_IGNORED, PROP_IGNORED,
// IRQ_TYPE_CONFLICT...). `out` is fully overwritten.
ParseResult parse(std::span<const u8> dtb, u64 boot_hart, BootFacts& out, Report* report = nullptr);

// §4.6 step 5: the span rule, once the VM mode is chosen (LLD-01.1 §4.4). Cuts RAM above
// dmap_base + span(mode), reports each cut as RAM_DROPPED, returns the direct map's base.
u64 apply_span(BootFacts& f, u8 vm_mode, Report* report = nullptr);
inline constexpr u64 span_bytes(u8 vm_mode)
{
	return vm_mode == 48 ? u64(1) << 40 : u64(128) << 30;
}

// §6: an initrd overlapping the kernel image or the blob is cleared.
void check_initrd_overlap(BootFacts& f, u64 image_base, u64 image_size);

// HLD-01 §4.15: a page for the panic record when the devicetree gives none: at or below 112 MiB
// above the RAM's start on QEMU, at or below the last page of the first RAM bank elsewhere, clear
// of everything in use. After check_initrd_overlap.
void panic_record_place(BootFacts& f, u64 image_base, u64 image_size);

// LLD-02.6 §4.1: whether [base, base + size) touches a page of `owned` or the panic record's. A
// range that wraps does. RAM the direct map covers is the caller's to refuse.
bool kernel_owned(const BootFacts& f, u64 base, u64 size);

// §4.8: zero the value bytes of /chosen/rng-seed in a writable copy of the blob. The property
// and its length stay. Returns the number of bytes zeroed.
u32 wipe_rng_seed(std::span<u8> copy);

// §4.7: parse `kaos.*` keys of a command line into `opt`.
void parse_options(kstd::StrView cmdline, Options& opt);

} // namespace kaos::boot
