// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The system log (LLD-02.7 §4.10): one overwrite ring for the whole machine, over the pages
// kaos/abi/ring.h describes. There is one writer at a time (the console path, under its lock; or a
// panic, when every other core has stopped), it never waits, and it reads nothing a reader could
// write: readers have the pages read-only.
#pragma once

#include <cstdint>
#include <kaos/abi/ring.h>
#include <kaos/sync/world.hpp>

namespace kaos::core::debug {

using std::uint32_t;
using std::uint64_t;

template <sync::World W> class LogRing
{
  public:
	using Order = sync::Order;
	static constexpr uint32_t kText = KAOS_LOG_TEXT_MAX, kSlots = KAOS_LOG_SLOTS;

	LogRing() = default;
	// `pages`: KAOS_LOG_PAGES zeroed pages.
	explicit LogRing(void* pages)
	    : head_(static_cast<kaos_log_header*>(pages)),
	      slots_(reinterpret_cast<kaos_log_slot*>(static_cast<char*>(pages) + 4096))
	{
		head_->magic = KAOS_LOG_MAGIC;
		head_->nslots = kSlots;
		head_->slot_size = KAOS_LOG_SLOT_SIZE;
		W::store(&head_->next_seq, 1, Order::release);
	}
	explicit operator bool() const { return head_ != nullptr; }

	// `text` in records of at most 40 bytes, each ending at a newline or when full.
	void append(uint32_t core, uint64_t now, const char* text, uint32_t n)
	{
		while (n != 0) {
			uint32_t k = 0;
			while (k < n && k < kText && (k == 0 || text[k - 1] != '\n')) {
				k++;
			}
			record(core, now, text, k);
			text += k;
			n -= k;
		}
	}

	// All that is in it is on the kernel's console too: a driver that takes it goes on from here.
	void on_console()
	{
		W::store(&reinterpret_cast<kaos_log_front*>(head_)->console_seq,
		         W::load(&head_->next_seq, Order::relaxed), Order::release);
	}

	// The end of the log, whole records, at most `cap` bytes; its length. The writer's own.
	uint32_t tail(char* out, uint32_t cap) const
	{
		const uint64_t next = W::load(&head_->next_seq, Order::relaxed);
		uint64_t first = next;
		uint32_t room = cap;
		while (first > 1 && next - (first - 1) <= kSlots) {
			const kaos_log_slot& s = slot(first - 1);
			if (W::load(&s.seq, Order::relaxed) != first - 1 || s.len > room) {
				break;
			}
			room -= s.len;
			first--;
		}
		uint32_t at = 0;
		for (; first != next; first++) {
			const kaos_log_slot& s = slot(first);
			for (uint32_t i = 0; i < s.len; i++) {
				out[at++] = s.text[i];
			}
		}
		return at;
	}

  private:
	static constexpr uint32_t kWords = KAOS_LOG_SLOT_SIZE / 8;

	kaos_log_slot& slot(uint64_t seq) const { return slots_[seq % kSlots]; }

	void record(uint32_t core, uint64_t now, const char* text, uint32_t n)
	{
		const uint64_t seq = W::load(&head_->next_seq, Order::relaxed);
		if (seq == 1) {
			W::store(&head_->boot_ns, now, Order::relaxed);
		}
		union {
			kaos_log_slot s;
			uint64_t words[kWords];
		} r{};
		r.s.time_ns = now;
		r.s.core = std::uint16_t(core);
		r.s.len = std::uint8_t(n);
		r.s.kind = KAOS_LOG_KIND_TEXT;
		for (uint32_t i = 0; i < n; i++) {
			r.s.text[i] = text[i];
		}
		auto* to = reinterpret_cast<uint64_t*>(&slot(seq));
#ifndef KAOS_LOG_FLAW_NO_MARK // the host test's control
		W::store(&to[0], KAOS_LOG_SEQ_WRITING, Order::relaxed);
#endif
		W::fence(Order::release); // the mark before the new text
		for (uint32_t i = 1; i < kWords; i++) {
			W::store(&to[i], r.words[i], Order::relaxed);
		}
		W::store(&to[0], seq, Order::release);
		W::store(&head_->next_seq, seq + 1, Order::release);
	}

	kaos_log_header* head_ = nullptr;
	kaos_log_slot* slots_ = nullptr;
};

} // namespace kaos::core::debug
