// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Waits that a signal's handler ends (LLD-04.4 §4.3, `B_CAN_INTERRUPT`; LLD-10.2 §4.6). They are in
// one list. After a handler, a waiter's own word is made kInterrupted, and nothing can be missed. A
// count that teams share is not ours to change: who sleeps on it is woken until it has seen it.
#pragma once

#include "../sync/waiters.hpp"

namespace kaos::root {

class Interrupt // the wait's own, on its stack
{
  public:
	enum class By : uint8_t { Nothing, Handler, FirmHandler }; // firm: without SA_RESTART
	explicit Interrupt(By by);
	Interrupt(const Interrupt&) = delete;
	Interrupt& operator=(const Interrupt&) = delete;

	void begin(uint32_t* word);
	void begin_shared(uint32_t* count);
	void end();
	bool over();

	// After a handler.
	static void wake_all();
	// Of a thread that was killed.
	static void forget(Interrupt* one);

  private:
	bool ran() const;
	void link(uint32_t* word);
	void tell();
	void unlink();

	const By by_;
	bool shared_ = false, seen_ = false;
	uint32_t handled_, firm_; // the counts when the wait began
	uint32_t* word_ = nullptr;
	Interrupt* next_ = nullptr;
};

} // namespace kaos::root
