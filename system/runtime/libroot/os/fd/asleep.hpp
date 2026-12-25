// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A thread's sleep on pipes and terminals, in a Wait_Set of its own (LLD-10.4 §4.4). A signal's
// handler ends it, if it may, and so does kill_thread(): then the files it uses are given back.
#pragma once

#include "../signal/interrupt.hpp"
#include "open_file.hpp"
#include "round.hpp"

namespace kaos::root {

struct Source { // what can be watched, and the bits
	kaos_handle_t handle;
	uint64_t bits;
	bool is_signal;
};
inline constexpr uint32_t kSourcesMax = 60; // of a set's 63 places

class Asleep : sync::Blocked
{
  public:
	// `files`: what the caller holds a reference to for as long as this lives. `block`: free()d
	// with them if the thread is killed.
	Asleep(OpenFile* const* files, uint32_t count, void* block, Interrupt::By by);
	Asleep(const Asleep&) = delete;
	Asleep& operator=(const Asleep&) = delete;
	~Asleep() = default;

	// Inside a Critical, which it leaves for the sleep. False: the deadline came.
	template <class Look>
	bool round(const Source* sources, uint32_t count, bool all, uint64_t deadline, Look&& look)
	{
		sources_ = sources;
		watched_ = 0;
		if (!ready()) {
			count = 0;
			all = false;
		}
		return sleep_a_round(*this, sources, count, all, deadline, look);
	}
	bool interrupted() { return interrupt_.over(); }
#ifdef KAOS_ROOT_FLAW_LIMIT_SHOWN
	bool refused = false;
#endif

	// ---- For sleep_a_round() ----
	static void clear(const Source& s);
	bool watch(const Source& s);
	void unwatch(const Source& s);
	void sleep(uint64_t deadline);
	static uint64_t now() { return monotonic_ns(); }

  private:
	static void undo(sync::Blocked* self);
	bool ready();

	OpenFile* const* const files_;
	const uint32_t file_count_;
	void* const block_;
	Interrupt interrupt_;
	kaos_handle_t set_ = 0, signal_ = 0;
	const Source* sources_ = nullptr;
	uint32_t watched_ = 0;
};

} // namespace kaos::root
