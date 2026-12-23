// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The core's interrupt side (LLD-01.4): the IPI kinds word (§4.6), wired lines with one holder
// each, routed to the least-loaded core (§4.7), masked when delivered and armed again by the
// holder's ACK (§4.4, §4.5), and the bounded claim loop with one timestamp per entry (§4.2, §4.8).
// Portable over a platform `P`; the kernel binds it to the PLIC and SBI or to AIA, Crucible-Host to
// its model. A PLIC is claimed and completed by source. With AIA a core claims identities, of its
// own numbering: 1 is every IPI, and the core's map names the source of a line's (§2.4, §4.3).
//
// P provides:
//   using W = ...;                 a sync::BitWorld
//   CoreIntc& intc(u32 core);      u32 self();        u64 started();       (a CoreMask)
//   u64 now_ns();                  void lock();  void unlock();   (g_line_table_lock, a leaf)
//   u32 claim();                   the next source for this core, or with AIA identity; 0: none
//   void line_complete(u32 s);     void line_mask(u32 s);  void line_unmask(u32 s);
//   void line_route(u32 s, u32 core, u16 eiid);   void line_unroute(u32 s, u32 core);
//   void bad_source(u32 s);        a claimed source the facts do not know: does not return
//   void line_fired(LineSlot&, u64 stamp);   the holder's side (LLD-02.6): under its lock, fire()
//   void raise_ipi(u64 mask);      the hardware's interrupt, after every earlier write
//   void clear_ipi();              this core's, before every later read
//   and with AIA, for message interrupts, which only the identity's own core can turn on and off:
//   void msi_mask(u32 core, u32 id);    asks for it off; at once if `core` is this one
//   void msi_unmask(u32 core, u32 id);  on, soon if it is another
//   void msi_sync();                    this core's as they have been asked for (IpiKind::Msi)
//   u64 msi_address(u32 core);          where a device writes an identity
//   void answer_remote();  void note_kick();  void stop_core();
#pragma once

#include <cstddef>
#include <cstdint>
#include <kaos/sync/world.hpp>

namespace kaos::core::intc {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using sync::Order;

// ---- §2.5: IPIs ------------------------------------------------------------------------------

enum class IpiKind : u8 { Kick = 0, Shootdown = 1, IcacheSync = 2, Stop = 3, Msi = 4 };
constexpr u32 ipi_bit(IpiKind k)
{
	return 1u << u8(k);
}

struct IpiFlaws {
	bool exchange_then_clear = false; // ipi.kinds' flaw: loses a kind posted between the two
};
template <class W> constexpr IpiFlaws ipi_flaws()
{
	if constexpr (requires { W::ipi_flaws; }) {
		return W::ipi_flaws;
	} else {
		return {};
	}
}

// The sender sets the bit, then raises the interrupt. The receiver clears the interrupt, then
// takes the word: a bit it missed was followed by a raise its clear did not undo (§4.6.2).
template <class W> void ipi_post(u32* kinds, IpiKind k)
{
	(void)W::fetch_or32(kinds, ipi_bit(k), Order::release);
}
template <class W, class Clear> u32 ipi_collect(u32* kinds, Clear clear)
{
	if constexpr (ipi_flaws<W>().exchange_then_clear) {
		const u32 k = W::exchange32(kinds, 0, Order::acquire);
		clear();
		return k;
	}
	clear();
	return W::exchange32(kinds, 0, Order::acquire);
}

// ---- §3 --------------------------------------------------------------------------------------

inline constexpr u32 CLAIM_BUDGET = 32; // claims per kernel entry (Athanor K.7)
inline constexpr u16 NO_CORE = 0xFFFF;
inline constexpr u32 EIID_IPI = 1, EIID_PROBE = 2, EIID_FIRST = 3; // §2.4: the last is lines'
inline constexpr u32 EIID_COUNT = 256; // the identities a core's map has; the others stay off

enum class Trigger : u8 { Unknown = 0, EdgeRise = 4, EdgeFall = 5, LevelHigh = 6, LevelLow = 7 };
// §2.7: the devicetree's IRQ_TYPE_* to the APLIC's code; no type given is level-high.
constexpr Trigger trigger_of(u8 dt_type)
{
	return dt_type == 1   ? Trigger::EdgeRise
	       : dt_type == 2 ? Trigger::EdgeFall
	       : dt_type == 8 ? Trigger::LevelLow
	                      : Trigger::LevelHigh;
}

enum class LineState : u8 { Free = 0, Armed = 1, Fired = 2, Dying = 3 };

struct LineSlot {
	u32 source;
	u16 core; // NO_CORE when unbound
	u16 eiid; // AIA's identity; 0 on a PLIC
	Trigger trigger;
	u8 state; // LineState, atomic
	u16 pad;
	u32 owner; // arena index of the Line object, 0 = none
	u64 owner_gen;
};
static_assert(sizeof(LineSlot) == 24 && offsetof(LineSlot, owner_gen) == 16);

// Per core, a cache line of its own in the core record (senders write `ipi_kinds`).
struct CoreIntc {
	u32 ipi_kinds; // atomic
	u32 plic_ctx;  // ~0u on AIA
	u64 imsic_va;
	u32 hart_index;
	u32 lines_bound; // under the line table lock
	u16* eiid_map;   // AIA: identity -> source, 0 if free; the identities are 1..`eiids`
	u32 stray;       // claims with no armed line
	u32 claims;      // claims taken
	u32 eiids;       // 0 on a PLIC
	u32 pad[5];
};
static_assert(sizeof(CoreIntc) == 64 && offsetof(CoreIntc, eiid_map) == 24);

enum class Status : u8 { ok, out_of_range, busy, limit, unsupported };

// A line whose device writes its identity itself (§4.9). Its source number is none of the wired
// ones': kMsiSourceBase + (core << 11) + identity. In a core's map it is kMsiMark.
inline constexpr u32 kMsiSourceBase = 0x1'0000, kMsiCoreShift = 11;
inline constexpr u16 kMsiMark = 0x8000;
inline constexpr u32 kAnyCore = ~u32{0};
constexpr bool is_msi(u32 source)
{
	return source >= kMsiSourceBase;
}

// ---- The slot's state (§4.5), for its holder, under the holder's lock ------------------------

inline LineState line_state(const LineSlot& l)
{
	return LineState(__atomic_load_n(&l.state, __ATOMIC_ACQUIRE));
}
inline void set_line_state(LineSlot& l, LineState s)
{
	__atomic_store_n(&l.state, u8(s), __ATOMIC_RELEASE);
}
// A claim reached the holder. False: it was already fired (coalesced) or is dying.
inline bool fire(LineSlot& l)
{
	if (line_state(l) != LineState::Armed) {
		return false;
	}
	set_line_state(l, LineState::Fired);
	return true;
}

template <class P> class Intc
{
	using W = typename P::W;
	static_assert(sync::BitWorld<W>);

  public:
	constexpr Intc(P& p, LineSlot* slots) : p_(p), slots_(slots) {}

	// Step 12, before any line can fire: `slots` has max_source + 1 entries.
	void init(u32 max_source)
	{
		max_source_ = max_source;
		for (u32 s = 0; s <= max_source; s++) {
			slots_[s] = {s, NO_CORE, 0, Trigger::LevelHigh, u8(LineState::Free), 0, 0, 0};
		}
	}
	// AIA: EIID_COUNT slots a core for the message interrupts, by identity.
	void init_msi(LineSlot* slots) { msi_ = slots; }
	void set_trigger(u32 s, Trigger t)
	{
		if (s != 0 && s <= max_source_) {
			slots_[s].trigger = t;
		}
	}
	u32 max_source() const { return max_source_; }
	LineSlot& slot(u32 s)
	{
		const u32 at = s - kMsiSourceBase;
		return is_msi(s) && msi_ != nullptr
		           ? msi_slot(at >> kMsiCoreShift, at & ((1u << kMsiCoreShift) - 1))
				   : slots_[s];
	}

	// ---- §4.6 ----
	void send_ipi(u64 targets, IpiKind k)
	{
		for (u64 m = targets; m != 0; m &= m - 1) {
			ipi_post<W>(&p_.intc(u32(__builtin_ctzll(m))).ipi_kinds, k);
		}
		if (targets != 0) {
			p_.raise_ipi(targets);
		}
	}
	void take_ipi()
	{
		const u32 k = ipi_collect<W>(&p_.intc(p_.self()).ipi_kinds, [&] { p_.clear_ipi(); });
		if (k & (ipi_bit(IpiKind::Shootdown) | ipi_bit(IpiKind::IcacheSync))) {
			p_.answer_remote();
		}
		if constexpr (kHasMsi) {
			if (k & ipi_bit(IpiKind::Msi)) {
				p_.msi_sync();
			}
		}
		if (k & ipi_bit(IpiKind::Kick)) {
			p_.note_kick();
		}
		if (k & ipi_bit(IpiKind::Stop)) {
			p_.stop_core();
		}
	}

	// ---- §4.2: every claim this core can take, up to the budget. Holds no lock. ----
	void take_lines()
	{
		const u64 stamp = p_.now_ns(); // §4.8: once, so every line of this entry shares it
		for (u32 n = 0; n < CLAIM_BUDGET; n++) {
			u32 s = p_.claim();
			if (s == 0) {
				return;
			}
			CoreIntc& c = p_.intc(p_.self());
			if (c.eiids != 0) {
				if (s == EIID_IPI) {
					take_ipi();
					continue;
				}
				const u32 id = s;
				s = id <= c.eiids ? c.eiid_map[id] : 0;
				if (s == 0) { // of a line that ended, or a device's invention
					c.stray++;
					continue;
				}
				if constexpr (kHasMsi) {
					if (s == kMsiMark) {
						take_msi(c, id, stamp);
						continue;
					}
				}
			}
			if (s > max_source_) {
				p_.bad_source(s);
				return;
			}
			p_.line_mask(s);
			p_.line_complete(s);
			c.claims++;
			if (line_state(slots_[s]) != LineState::Armed) {
				c.stray++; // a claim that raced its line's end, or no line at all: stays masked
				continue;
			}
			p_.line_fired(slots_[s], stamp);
		}
	}

	// ---- §4.7: bind, for a new Line object ----
	Status bind(u32 s, u32 owner, u64 owner_gen, u32& core_out)
	{
		if (s == 0 || s > max_source_) {
			return Status::out_of_range;
		}
		p_.lock();
		LineSlot& l = slots_[s];
		if (line_state(l) != LineState::Free) {
			p_.unlock();
			return Status::busy;
		}
		const u32 c = least_loaded();
		const u16 id = c != NO_CORE ? free_identity(c) : u16(0);
		if (c == NO_CORE) {
			p_.unlock();
			return Status::limit;
		}
		l.core = u16(c);
		l.eiid = id;
		if (id != 0) {
			p_.intc(c).eiid_map[id] = u16(s);
			if constexpr (kHasMsi) {
				p_.msi_unmask(c, id); // the last line it was may have left it off
			}
		}
		l.owner = owner;
		l.owner_gen = owner_gen;
		p_.intc(c).lines_bound++;
		set_line_state(l, LineState::Armed); // before the unmask: the claim must see it
		p_.line_route(s, c, id);
		p_.line_unmask(s);
		p_.unlock();
		core_out = c;
		return Status::ok;
	}

	// §4.9. For a line of messages: LIMIT if no identity is left on `wanted`, or on any core.
	Status bind_msi(u32 wanted, u32 owner, u64 owner_gen, u32& core_out, u32& source_out)
	{
		if constexpr (!kHasMsi) {
			return Status::unsupported;
		} else {
			if (msi_ == nullptr) {
				return Status::unsupported;
			}
			if (wanted != kAnyCore && (wanted >= 64 || (p_.started() >> wanted & 1) == 0)) {
				return Status::out_of_range;
			}
			p_.lock();
			const u32 c = wanted != kAnyCore ? wanted : least_loaded();
			const u16 id = c != NO_CORE ? free_identity(c) : u16(0);
			if (id == 0) {
				p_.unlock();
				return Status::limit;
			}
			const u32 s = kMsiSourceBase + (c << kMsiCoreShift) + id;
			LineSlot& l = slot(s);
			l = {s, u16(c), id, Trigger::EdgeRise, u8(LineState::Free), 0, owner, owner_gen};
			p_.intc(c).lines_bound++;
			set_line_state(l, LineState::Armed);
			__atomic_store_n(&p_.intc(c).eiid_map[id], kMsiMark, __ATOMIC_RELEASE);
			p_.msi_unmask(c, id);
			p_.unlock();
			core_out = c;
			source_out = s;
			return Status::ok;
		}
	}

	// ACK, under the holder's lock. A line that has not fired is left alone. `open`: its holder has
	// no other reason to keep it masked.
	void ack(u32 s, bool open = true)
	{
		LineSlot& l = slot(s);
		if (line_state(l) == LineState::Fired) {
			set_line_state(l, LineState::Armed); // before the unmask, as above
			if (open) {
				unmask(s);
			}
		}
	}
	// Under the holder's lock: LINE_MASK's and LINE_MODERATE's.
	void mask(u32 s)
	{
		if constexpr (kHasMsi) {
			if (is_msi(s)) {
				p_.msi_mask(slot(s).core, slot(s).eiid);
				return;
			}
		}
		p_.line_mask(s);
	}
	void open(u32 s)
	{
		if (line_state(slot(s)) == LineState::Armed) {
			unmask(s);
		}
	}

	// Destroy: `kill` under the holder's lock, then `unbind` with no reader of the slot left.
	void kill(u32 s)
	{
		set_line_state(slot(s), LineState::Dying);
		mask(s);
	}
	void unbind(u32 s)
	{
		p_.lock();
		LineSlot& l = slot(s);
		mask(s);
		if (!is_msi(s)) {
			p_.line_unroute(s, l.core);
		}
		p_.intc(l.core).lines_bound--;
		if (l.eiid != 0) {
			__atomic_store_n(&p_.intc(l.core).eiid_map[l.eiid], u16(0), __ATOMIC_RELEASE);
			l.eiid = 0;
		}
		l.core = NO_CORE;
		l.owner = 0;
		l.owner_gen = 0;
		set_line_state(l, LineState::Free);
		p_.unlock();
	}

  private:
	static constexpr bool kHasMsi = requires(P& p) { p.msi_sync(); };

	LineSlot& msi_slot(u32 core, u32 id) { return msi_[core * EIID_COUNT + id]; }
	void unmask(u32 s)
	{
		if constexpr (kHasMsi) {
			if (is_msi(s)) {
				p_.msi_unmask(slot(s).core, slot(s).eiid);
				return;
			}
		}
		p_.line_unmask(s);
	}
	// The claim of a message, on the core it is for. What comes before the ACK is one more, held by
	// the interrupt file.
	void take_msi(CoreIntc& c, u32 id, u64 stamp)
	{
		LineSlot& l = msi_slot(p_.self(), id);
		p_.msi_mask(p_.self(), id);
		c.claims++;
		if (line_state(l) != LineState::Armed) {
			c.stray++;
			return;
		}
		p_.line_fired(l, stamp);
	}
	// The lowest one free; 0 on a PLIC, which has none.
	u16 free_identity(u32 core)
	{
		const CoreIntc& c = p_.intc(core);
		for (u32 id = EIID_FIRST; id <= c.eiids; id++) {
			if (c.eiid_map[id] == 0) {
				return u16(id);
			}
		}
		return 0;
	}
	// Fewest lines among the started cores; ties go to the lowest index. NO_CORE: none has room.
	u32 least_loaded()
	{
		u32 best = NO_CORE, least = ~0u;
		for (u64 m = p_.started(); m != 0; m &= m - 1) {
			const u32 c = u32(__builtin_ctzll(m));
			if (p_.intc(c).lines_bound < least &&
			    (p_.intc(c).eiids == 0 || free_identity(c) != 0)) {
				least = p_.intc(c).lines_bound;
				best = c;
			}
		}
#if defined(KAOS_INTC_FLAW_ROUTE) // intc_route_spread's control
		best = 0;
#endif
		return best;
	}

	P& p_;
	LineSlot* slots_;
	LineSlot* msi_ = nullptr;
	u32 max_source_ = 0;
};

} // namespace kaos::core::intc
