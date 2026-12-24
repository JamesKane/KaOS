// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A thread for a device that must be answered soon (LLD-05.2 §4.5): a loop of its own above all
// that serves requests. It never waits for another thread. The thread of run() gives it orders,
// one at a time, and waits until each is done; so what the line thread has needs no lock.
#pragma once

#include <kaos/driver/loop.hpp>

namespace kaos::driver {

inline constexpr uint8_t kLinePriority = 176; // LLD-03.6 §4.3

class LineThread
{
  public:
	// Sources are added before the start, or by an order.
	Loop loop;

	Status start();
	// `f` on the line thread. It is over when this returns. Not from the line thread itself.
	void order(Call<> f);
	// The loop ends, and with it the thread. Nothing if there is none.
	void stop();

  private:
	enum : uint64_t { kOrder = 1, kDone = 1, kOver = 2 };
	void body();

	kaos_handle_t orders_ = 0, answers_ = 0;
	Call<> f_;
	uint32_t given_ = 0, done_ = 0; // orders, counted on both sides
	bool runs_ = false;
};

} // namespace kaos::driver
