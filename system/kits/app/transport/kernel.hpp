// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The kernel's calls as the transport uses them (LLD-04.2 §4.1): each call to another team has a
// limit that covers the answer, and what came and was not taken is closed.
#pragma once

#include "../looper/system.hpp"
#include "../message/caps.hpp"
#include "wire.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>

namespace BPrivate {

struct TransportFlaws {
	bool unbounded = false;         // a call's deadline ends with its being taken
	bool no_probe = false;          // a new messenger's looper is not asked for
	bool cold_past_lock = false;    // a call is made while another thread has the ring
	bool drop_at_gone = false;      // a dead sender's ring is not emptied
	bool route_unheld = false;      // a route does not count for its grant
	bool checked_first = false;     // the bytes are read again after their check
	bool any_handles = false;       // the team's received handles have no limit
	bool port_late = false;         // a kept write's deadline is not looked at
	bool token_trusted = false;     // the message says which handler gets it
	bool keys_allowed = false;      // B_KEY_DOWN is no command
	bool badge_kept = false;        // the team keeps a badge that it gave away
	bool answers_deposited = false; // the looper waits for who asked
};
#ifdef KAOS_BE_FLAW_TRANSPORT
inline constexpr TransportFlaws kTransportFlaws{.KAOS_BE_FLAW_TRANSPORT = true};
#else
inline constexpr TransportFlaws kTransportFlaws{};
#endif

// The calling thread's message page, and the team's Domain. The host's tests have their own.
uint64* message_words();
kaos_handle_t own_domain();
kaos_handle_t own_thread(); // the calling one

inline uint64 now_ns()
{
	return uint64(system_time_nsecs());
}
constexpr uint64 ns_of(bigtime_t time)
{
	return uint64(time) * 1000;
}

class Handle
{
  public:
	constexpr Handle() = default;
	explicit Handle(kaos_handle_t handle) : handle_(handle) {}
	Handle(Handle&& other) noexcept : handle_(other.leave()) {}
	Handle& operator=(Handle&& other) noexcept
	{
		if (this != &other) {
			reset();
			handle_ = other.leave();
		}
		return *this;
	}
	~Handle() { reset(); }
	kaos_handle_t get() const { return handle_; }
	kaos_handle_t leave() { return std::exchange(handle_, 0); }
	void reset()
	{
		if (handle_ != 0) {
			close_handle(std::exchange(handle_, 0));
		}
	}
	explicit operator bool() const { return handle_ != 0; }

  private:
	kaos_handle_t handle_ = 0;
};

// Pages of a Memory in this team.
class Mapping
{
  public:
	Mapping() = default;
	Mapping(std::byte* at, uint64 pages) : at_(at), pages_(pages) {}
	Mapping(Mapping&& other) noexcept
	    : at_(std::exchange(other.at_, nullptr)), pages_(std::exchange(other.pages_, 0))
	{
	}
	Mapping& operator=(Mapping&& other) noexcept
	{
		std::swap(at_, other.at_);
		std::swap(pages_, other.pages_);
		return *this;
	}
	~Mapping();
	std::byte* at(size_t offset = 0) const { return at_ + offset; }
	explicit operator bool() const { return at_ != nullptr; }

  private:
	std::byte* at_ = nullptr;
	uint64 pages_ = 0;
};

// The words of a call, and then those of its answer. Received capabilities are its own until they
// are taken.
struct Letter {
	uint64 words[kCallWords] = {};
	uint32 count = 0; // capabilities included, which are last
	uint32 caps = 0;
	bool received = false;

	Letter() = default;
	Letter(const Letter&) = delete;
	Letter& operator=(const Letter&) = delete;
	~Letter() { clear(); }
	void clear();
	void add(uint64 word) { words[count++] = word; }
	void add_cap(kaos_handle_t handle) // after all words
	{
		add(handle);
		caps++;
	}
	uint32 plain() const { return count - caps; }
	Handle take(uint32 cap) { return Handle(std::exchange(words[plain() + cap], 0)); }
	// Out of the calling thread's page.
	void receive(uint64 meta);
	uint64 send() const; // into it; the meta word
};

// Of a call to another team that must be over by itself: not later than the program wants, and not
// before a peer that is in order can answer.
Deadline call_deadline(Deadline program);

struct Called {
	uint64 status;
	uint64 tag;
	bool ok() const { return status == KAOS_OK; }
};
// `letter` gets the answer. An endpoint that is full is tried again, unless `prompt`.
Called call(kaos_handle_t badge, uint64 tag, Letter& letter, Deadline until, bool prompt = false);

// What a call that did not get a DONE means to the program.
status_t status_of(const Called& called);

bool facts_of(kaos_handle_t handle, kaos_cap_info& info);
status_t copy_with(kaos_handle_t handle, uint32 rights, Handle& copy);
// Zeroed, mapped for reading and writing, and of this size for ever.
status_t make_memory(size_t bytes, Handle& memory, Mapping& mapping);
// Another team's: only if it is sealed and has exactly so many bytes, since its owner could take
// pages away otherwise.
status_t map_theirs(kaos_handle_t memory, size_t bytes, Mapping& mapping);
// Rings `signal`'s bits; for another team.
status_t make_bell(kaos_handle_t signal, uint64 bits, Handle& ringer);
void ring(const Handle& bell);

// INSPECT: who gets it looks at its size and its seal before anything else.
inline constexpr uint32 kReadOnlyGrant =
    uint32{KAOS_RIGHT_GRANT} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_MAP_READ;

} // namespace BPrivate
