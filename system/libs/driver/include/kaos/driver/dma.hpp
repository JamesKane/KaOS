// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Memory that a device uses (LLD-05.2 §4.3, §4.4). What both use at once is Shared<T>. What they
// use in turn is a Buffer; while the device has a part of it, that part is a Loan, which has no way
// to the bytes.
#pragma once

#include <kaos/driver/platform.hpp>
#include <span>
#include <type_traits>
#include <utility>

namespace kaos::driver {

// ---- The cache operations of LLD-01.3 §4.5 ------------------------------------------------------

template <Platform P> void blocks(const DmaRegion& m, Range r, Way way)
{
	for (size_t at = 0; at < r.length; at += m.block) {
		if (way == Way::BeforeRead) {
#ifndef KAOS_DRIVER_FLAW_NO_CLEAN
			P::clean(m.data + r.offset + at);
#endif
		} else {
			P::flush(m.data + r.offset + at); // never cbo.inval (HLD-01-D8)
		}
	}
}
template <Platform P> Status before(const DmaRegion& m, Range r, Way way)
{
	if (m.upkeep == Upkeep::User) {
		blocks<P>(m, r, way);
		P::fence_io();
	}
	return m.upkeep == Upkeep::Kernel ? P::kernel_sync(m, r, way) : Status::Ok;
}
template <Platform P> Status after_write(const DmaRegion& m, Range r)
{
	switch (m.upkeep) {
	case Upkeep::None:
		P::after_register();
		return Status::Ok;
	case Upkeep::User:
		P::fence_io();
#ifndef KAOS_DRIVER_FLAW_NO_FLUSH
		blocks<P>(m, r, Way::AfterWrite);
#endif
		P::fence_memory();
		return Status::Ok;
	default:
#ifdef KAOS_DRIVER_FLAW_NO_FLUSH
		return Status::Ok;
#endif
		return P::kernel_sync(m, r, Way::AfterWrite);
	}
}

// Whether a new region is what its device can use: the kernel knows the reach of the bus alone.
inline Status usable(const DmaRegion& m, const DmaLimits& l)
{
	for (size_t at = 0; at < m.size; at += kPageBytes) {
#ifndef KAOS_DRIVER_FLAW_HIGHEST
		if (m.device(at) > l.highest || l.highest - m.device(at) < kPageBytes - 1) {
			return Status::NoReach;
		}
#endif
		if (l.run > kPageBytes && at % l.run != 0 &&
		    m.device(at) != m.device(at - kPageBytes) + kPageBytes) {
			return Status::NoReach;
		}
	}
	return m.size != 0 && l.align != 0 && m.device(0) % l.align != 0 ? Status::NoReach : Status::Ok;
}

// ---- Lent memory --------------------------------------------------------------------------------

enum class Handover : uint8_t { DeviceReads, DeviceWrites, Both };

template <Platform P> class Loan
{
  public:
	Loan() = default;
	Loan(Loan&& o) noexcept
	    : m_(std::exchange(o.m_, nullptr)), r_(o.r_), how_(o.how_), status_(o.status_)
	{
	}
	Loan& operator=(Loan&& o) noexcept
	{
		wrong(m_ != nullptr);
		m_ = std::exchange(o.m_, nullptr);
		r_ = o.r_;
		how_ = o.how_;
		status_ = o.status_;
		return *this;
	}
	Loan(const Loan&) = delete;
	Loan& operator=(const Loan&) = delete;
	~Loan() { wrong(m_ != nullptr); } // dropped: the bytes stay the device's

	// Ok, or why the device must not be given it. take() is due all the same.
	Status status() const { return status_; }
	size_t size() const { return r_.length; }
	uint64_t device() const { return m_->device(r_.offset); }
	template <class F> void runs(F&& f) const
	{
		m_->runs(r_.offset, r_.length, [&](uint64_t at, size_t, size_t n) { f(at, n); });
	}
	// The device is done with it, and the CPU may read what is there.
	[[nodiscard]] std::span<std::byte> take() &&
	{
		const DmaRegion& m = *std::exchange(m_, nullptr);
		if (how_ != Handover::DeviceReads) {
			status_ = after_write<P>(m, r_);
		}
		return {m.data + r_.offset, r_.length};
	}

  private:
	template <Platform> friend class Buffer;
	template <Platform> friend class Batch;
	Loan(const DmaRegion& m, Range r, Handover how) : m_(&m), r_(r), how_(how)
	{
		wrong(r.length == 0 || r.offset % m.block != 0 || r.length % m.block != 0 ||
		      r.offset + r.length > m.size);
	}
	Way way() const { return how_ == Handover::DeviceReads ? Way::BeforeRead : Way::BeforeWrite; }

	const DmaRegion* m_ = nullptr;
	Range r_;
	Handover how_ = Handover::DeviceReads;
	Status status_ = Status::Ok;
};

template <Platform P> class Buffer
{
  public:
	Buffer() = default;
	explicit Buffer(const DmaRegion& m) : m_(m) { wrong(m.kind != DmaKind::Buffer); }
	const DmaRegion& region() const { return m_; }
	// What is not lent.
	std::span<std::byte> bytes(size_t offset, size_t length) const
	{
		wrong(offset + length > m_.size);
		return {m_.data + offset, length};
	}
	// Whole blocks of the cache.
	Loan<P> lend(size_t offset, size_t length, Handover how) const
	{
		Loan<P> l(m_, {.offset = offset, .length = length}, how);
		l.status_ = before<P>(m_, l.r_, l.way());
		return l;
	}

  private:
	DmaRegion m_;
};

// Several loans of one region with one fence, or one call if they lie side by side. The device may
// have them after done().
template <Platform P> class Batch
{
  public:
	explicit Batch(const Buffer<P>& b) : m_(b.region()) {}
	~Batch() { wrong(open_); }
	Batch(const Batch&) = delete;
	Batch& operator=(const Batch&) = delete;

	Loan<P> lend(size_t offset, size_t length, Handover how)
	{
		Loan<P> l(m_, {.offset = offset, .length = length}, how);
		if (m_.upkeep == Upkeep::User) {
			blocks<P>(m_, l.r_, l.way());
		} else if (m_.upkeep == Upkeep::Kernel) {
			if (r_.length != 0 && way_ == l.way() && r_.offset + r_.length == offset) {
				r_.length += length;
			} else {
				sync();
				r_ = l.r_;
				way_ = l.way();
			}
		}
		open_ = true;
		return l;
	}
	Status done()
	{
		if (m_.upkeep == Upkeep::User) {
			P::fence_io();
		}
		sync();
		open_ = false;
		return status_;
	}

  private:
	void sync()
	{
		if (r_.length != 0) {
			const Status s = P::kernel_sync(m_, r_, way_);
			status_ = status_ == Status::Ok ? s : status_;
			r_ = {};
		}
	}
	const DmaRegion& m_;
	Range r_;
	Way way_ = Way::BeforeRead;
	Status status_ = Status::Ok;
	bool open_ = false;
};

// ---- Shared memory ------------------------------------------------------------------------------

// `count` things of type T from `offset` on. Each access is one load or store of 1, 2, 4 or 8
// bytes.
template <Platform P, class T> class Shared
{
  public:
	Shared() = default;
	Shared(const DmaRegion& m, size_t offset, uint32_t count = 1)
	    : at_(reinterpret_cast<T*>(m.data + offset)),
	      device_(m.addresses != nullptr ? m.device(offset) : 0), count_(count)
	{
		wrong(m.kind != DmaKind::Shared || offset % alignof(T) != 0 ||
		      offset + sizeof(T) * count > m.size);
	}
	uint64_t device() const { return device_; }
	template <class M, class S>
	    requires std::is_same_v<S, T>
	M get(uint32_t i, M S::* member) const
	{
		return P::template get<M>(&(place(i)->*member));
	}
	template <class M, class S>
	    requires std::is_same_v<S, T>
	void set(uint32_t i, M S::* member, std::type_identity_t<M> v) const
	{
		P::template put<M>(&(place(i)->*member), v);
	}
	T get(uint32_t i) const
	    requires std::is_unsigned_v<T>
	{
		return P::template get<T>(place(i));
	}
	void set(uint32_t i, T v) const
	    requires std::is_unsigned_v<T>
	{
		P::template put<T>(place(i), v);
	}
	// What was set before is there before what is set after: a descriptor and its owner bit.
	static void publish() { P::fence_writes(); }
	// And for reading: the owner bit, then the descriptor.
	static void consume() { P::fence_reads(); }

  private:
	T* place(uint32_t i) const
	{
		wrong(i >= count_);
		return at_ + i;
	}
	T* at_ = nullptr;
	uint64_t device_ = 0;
	uint32_t count_ = 0;
};

} // namespace kaos::driver
