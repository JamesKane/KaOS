// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The split virtqueue (virtio 1.2 §2.7) over libdriver: descriptors, the ring of what is offered
// and the ring of what is done, in one Shared region. One thread at a time.
#pragma once

#include <kaos/driver/dma.hpp>

namespace kaos::virtio {

using driver::DmaRegion;
using driver::Platform;
using driver::Shared;
using driver::Status;

struct Run { // of a buffer, as the device sees it
	uint64_t device = 0;
	uint32_t length = 0;
	bool device_writes = false; // all that it reads comes before all that it writes
};

struct Descriptor {
	uint64_t address;
	uint32_t length;
	uint16_t flags, next;
};
struct UsedElement {
	uint32_t id, length;
};
enum : uint16_t { kNext = 1, kWrite = 2, kNoNotify = 1 };

inline constexpr uint32_t kQueueMax = 256;

template <Platform P> class Queue
{
  public:
	static constexpr size_t used_at(uint32_t size)
	{
		return (size_t{size} * sizeof(Descriptor) + 6 + size_t{size} * 2 + 127) & ~size_t{127};
	}
	static constexpr size_t bytes(uint32_t size) { return used_at(size) + 6 + size_t{size} * 8; }

	// `size` is a power of two, at most kQueueMax. The region is of bytes(size), all zero.
	void open(const DmaRegion& m, uint32_t size)
	{
		driver::wrong(size > kQueueMax || (size & (size - 1)) != 0 || size == 0);
		size_ = size;
		free_ = size;
		offered_ = seen_ = 0;
		descriptors_ = {m, 0, size};
		const size_t avail = size * sizeof(Descriptor);
		avail_ = {m, avail, size + 2}; // flags, index, ring
		used_flags_ = {m, used_at(size), 2};
		used_ = {m, used_at(size) + 4, size};
		for (uint32_t i = 0; i < size; i++) {
			chain_[i] = static_cast<uint16_t>(i + 1);
			tokens_[i] = kFree;
		}
		first_ = 0;
	}
	uint32_t size() const { return size_; }
	uint32_t room() const { return free_; } // runs
	uint64_t descriptors() const { return descriptors_.device(); }
	uint64_t available() const { return avail_.device(); }
	uint64_t used() const { return used_flags_.device(); }

	// One request; `token` comes back with it. Busy: no room. The device may take it at once.
	Status add(std::span<const Run> runs, uint32_t token)
	{
		if (runs.empty() || runs.size() > size_ || token == kFree) {
			return Status::BadRequest;
		}
		if (runs.size() > free_) {
			return Status::Busy;
		}
		const uint16_t head = first_;
		uint16_t at = head;
		for (size_t i = 0; i < runs.size(); i++) {
			const bool more = i + 1 < runs.size();
			descriptors_.set(at, &Descriptor::address, runs[i].device);
			descriptors_.set(at, &Descriptor::length, runs[i].length);
			descriptors_.set(
			    at, &Descriptor::flags,
			    static_cast<uint16_t>((more ? uint32_t{kNext} : 0U) |
				                      (runs[i].device_writes ? uint32_t{kWrite} : 0U)));
			descriptors_.set(at, &Descriptor::next, more ? chain_[at] : uint16_t{0});
			last_[head] = at;
			at = chain_[at];
		}
		first_ = at;
		free_ -= static_cast<uint32_t>(runs.size());
		count_[head] = static_cast<uint16_t>(runs.size());
		tokens_[head] = token;
#ifdef KAOS_VIRTIO_FLAW_INDEX_FIRST
		avail_.set(1, static_cast<uint16_t>(offered_ + 1));
		P::fence_writes();
		avail_.set(2 + (offered_ & (size_ - 1)), head);
		offered_++;
#else
		avail_.set(2 + (offered_ & (size_ - 1)), head);
		Shared<P, Descriptor>::publish();
		avail_.set(1, ++offered_);
#endif
		return Status::Ok;
	}
	// After one add() or several: whether the device wants to be told.
	bool kick()
	{
		P::fence_memory(); // the index before a look at the flags
		return (used_flags_.get(0) & kNoNotify) == 0;
	}
	// One that the device is done with. `length`: the bytes that it wrote, by its own account.
	bool completed(uint32_t& token, uint32_t& length)
	{
		while (used_flags_.get(1) != seen_) {
			Shared<P, UsedElement>::consume();
			const uint32_t i = seen_ & (size_ - 1);
			const uint32_t head = used_.get(i, &UsedElement::id);
			length = used_.get(i, &UsedElement::length);
			seen_++;
			if (head >= size_ || tokens_[head] == kFree) {
				bad_++; // no request of ours: a device may not make us free what it has
				continue;
			}
			token = tokens_[head];
			tokens_[head] = kFree;
			chain_[last_[head]] = first_;
			first_ = static_cast<uint16_t>(head);
			free_ += count_[head];
			return true;
		}
		return false;
	}
	uint32_t bad() const { return bad_; }
	// Every request that the device had when it was reset: `f(token)`.
	template <class F> void abandon(F&& f)
	{
		for (uint32_t i = 0; i < size_; i++) {
			if (tokens_[i] != kFree) {
				f(tokens_[i]);
				tokens_[i] = kFree;
			}
		}
	}

  private:
	static constexpr uint32_t kFree = ~uint32_t{0};
	Shared<P, Descriptor> descriptors_;
	Shared<P, uint16_t> avail_, used_flags_;
	Shared<P, UsedElement> used_;
	uint32_t size_ = 0, free_ = 0, bad_ = 0;
	uint16_t offered_ = 0, seen_ = 0, first_ = 0;
	uint16_t chain_[kQueueMax]{}; // of the free ones, and in each request
	uint16_t last_[kQueueMax]{}, count_[kQueueMax]{};
	uint32_t tokens_[kQueueMax]{};
};

} // namespace kaos::virtio
