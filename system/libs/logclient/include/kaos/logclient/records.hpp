// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's log ring (LLD-02.7 §4.10), read record by record while it is written: for
// syslog_daemon and the console's driver. Nothing wakes a reader, so it looks now and then.
#pragma once

#include <cstdint>
#include <kaos/abi/ring.h>

namespace kaos::log {

class Records
{
  public:
	enum class Got : uint8_t { Nothing, Record, Lost };

	// `pages` has KAOS_LOG_PAGES of them.
	bool open(const void* pages, uint64_t from = 1)
	{
		head_ = static_cast<const kaos_log_header*>(pages);
		slots_ = reinterpret_cast<const kaos_log_slot*>(static_cast<const char*>(pages) + 4096);
		next_ = from;
		return head_->magic == KAOS_LOG_MAGIC && head_->nslots == KAOS_LOG_SLOTS &&
		       head_->slot_size == KAOS_LOG_SLOT_SIZE;
	}
	uint64_t end() const { return __atomic_load_n(&head_->next_seq, __ATOMIC_ACQUIRE); }
	// The first one that the kernel has not written to its console itself.
	uint64_t console() const
	{
		return __atomic_load_n(&reinterpret_cast<const kaos_log_front*>(head_)->console_seq,
		                       __ATOMIC_ACQUIRE);
	}

	// The next one before `until`, which end() gave. Lost: `lost` of them went before they were
	// read, and the next call has what follows.
	Got next(uint64_t until, kaos_log_slot& out, uint64_t& lost)
	{
		lost = 0;
		if (until > next_ && until - next_ > KAOS_LOG_SLOTS) {
			lost = until - KAOS_LOG_SLOTS - next_;
			next_ = until - KAOS_LOG_SLOTS;
		}
		while (next_ < until && !copy(next_, out)) {
			lost++;
			next_++;
		}
		if (lost != 0) {
			return Got::Lost;
		}
		if (next_ >= until) {
			return Got::Nothing;
		}
		next_++;
		return Got::Record;
	}

  private:
	bool copy(uint64_t seq, kaos_log_slot& out) const
	{
		const kaos_log_slot& s = slots_[seq % KAOS_LOG_SLOTS];
		uint64_t w[KAOS_LOG_SLOT_SIZE / 8];
		const auto* const from = reinterpret_cast<const uint64_t*>(&s);
		if (__atomic_load_n(&from[0], __ATOMIC_ACQUIRE) != seq) {
			return false;
		}
		for (uint32_t i = 1; i < KAOS_LOG_SLOT_SIZE / 8; i++) {
			w[i] = __atomic_load_n(&from[i], __ATOMIC_RELAXED);
		}
		w[0] = seq;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&from[0], __ATOMIC_RELAXED) != seq) {
			return false;
		}
		__builtin_memcpy(&out, w, sizeof out);
		return out.len <= KAOS_LOG_TEXT_MAX;
	}

	const kaos_log_header* head_ = nullptr;
	const kaos_log_slot* slots_ = nullptr;
	uint64_t next_ = 1;
};

} // namespace kaos::log
