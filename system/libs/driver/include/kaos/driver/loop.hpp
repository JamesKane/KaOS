// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One thread that waits for everything of a simple device (LLD-05.2 §4.5): lines, an endpoint,
// signals and times.
#pragma once

#include <kaos/abi/structs.h>
#include <kaos/driver/sys_platform.hpp>
#include <kaos/service/ask.hpp>
#include <new>
#include <type_traits>
#include <utility>

namespace kaos::driver {

// A function object in place: what a handler captures must fit, and needs no destructor.
template <class... Args> class Call
{
  public:
	Call() = default;
	template <class F>
	    requires(!std::is_same_v<std::remove_cvref_t<F>, Call>)
	Call(F f) // NOLINT(google-explicit-constructor)
	{
		static_assert(sizeof(F) <= sizeof(room_) && std::is_trivially_destructible_v<F> &&
		              std::is_trivially_copyable_v<F>);
		::new (static_cast<void*>(room_)) F(std::move(f));
		call_ = [](void* at, Args... args) { (*static_cast<F*>(at))(args...); };
	}
	explicit operator bool() const { return call_ != nullptr; }
	void operator()(Args... args) { call_(room_, args...); }

  private:
	alignas(8) std::byte room_[48]{};
	void (*call_)(void*, Args...) = nullptr;
};

inline constexpr uint64_t kStarvedNs = 10'000'000; // before it is asked for again
inline constexpr uint32_t kSourcesMax = 32, kTimersMax = 16, kAsksInARow = 16, kIdleMax = 1000;

class Loop
{
  public:
	Loop();
	Loop(const Loop&) = delete;
	Loop& operator=(const Loop&) = delete;
	bool good() const { return set_ != 0; }

	// Acks when the function returns: it has cleared the cause in the device, or it says in its
	// second argument that there was none.
	Status on(const SysLine& line, Call<uint64_t, bool&> f);
	// Each message, 16 in a row at most. `tag` answers what the function did not.
	Status on_endpoint(kaos_handle_t endpoint, Call<service::Ask&> f);
	// Bits of a signal, which this takes; of any other source with KAOS_WS_* bits, as they are.
	Status on_signal(kaos_handle_t signal, uint64_t bits, Call<uint64_t> f);
	Status on_source(kaos_handle_t source, uint64_t bits, Call<uint64_t> f);
	void off(kaos_handle_t source);
	// Once. False: 16 are waiting.
	bool at(uint64_t deadline, Call<> f);

	void run(); // until stop()
	void stop() { over_ = true; }
	// Lines that were slowed down: kIdleMax interrupts in a row without a cause.
	uint32_t slowed() const { return slowed_; }

  private:
	enum class Kind : uint8_t { None, Line, Endpoint, Signal, Source };
	struct Source {
		Kind kind = Kind::None;
		bool more = false; // an endpoint that was left with messages
		uint32_t idle = 0; // interrupts in a row without a cause
		kaos_handle_t handle = 0;
		uint64_t bits = 0;
		Call<uint64_t> call;
		Call<service::Ask&> ask;
		Call<uint64_t, bool&> line;
	};
	struct Timer {
		uint64_t when = 0; // 0: free
		Call<> call;
	};
	Status add(Kind kind, kaos_handle_t source, uint64_t bits, Source*& out);
	void handle(Source& s, const kaos_wait_event& e);
	void receive(Source& s);
	uint64_t timers();

	kaos_handle_t set_ = 0;
	bool over_ = false;
	bool starved_ = false; // a message is there that the kernel had no memory for
	uint32_t slowed_ = 0;
	Source sources_[kSourcesMax];
	Timer timers_[kTimersMax];
};

} // namespace kaos::driver
