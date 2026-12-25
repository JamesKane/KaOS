// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A file system server's transport (LLD-06.2 §3.2, §3.4, §4.8): the endpoint's calls and the
// sessions' ring pairs, in front of a Core. One thread. It waits in a wait set that may be the
// caller's own, so that a program with several volumes, or with more to wait for, has one loop.
#pragma once

#include <kaos/fsserver/core.hpp>
#include <kaos/ring/user_world.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/shared.hpp>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace kaos::fsserver {

class Service
{
  public:
	// The endpoint is the caller's to close. Two cookies of the wait set are this service's:
	// `cookie` and `cookie + 1`.
	// `me`: the thread that runs it.
	Service(Core& core, Volume& volume, kaos_handle_t endpoint, const Caller& me);
	~Service();
	Service(const Service&) = delete;
	Service& operator=(const Service&) = delete;

	bool watch(kaos_handle_t set, uint64_t cookie);
	// An event with one of its cookies.
	void fired(uint64_t cookie);
	// With a wait set of its own, until stop().
	void run();
	void stop() { over_ = true; }
	// The core's time and the notices' bells (LLD-06.6): after the events of a wait, and when
	// the time that it returns has come (0: nothing waits).
	uint64_t tend();
	// For a volume that takes part (Volume::begin()): the disk has answered, or a commit has
	// ended, and every call and request that waits for that is asked again.
	void resume();
	size_t parked() const { return parked_.size(); }

	// A badge of the endpoint, for the program's own use (the vfs's master).
	kaos_handle_t mint(uint64_t value) const;
	Core& core() { return core_; }
	// Called for a call that the library does not know (the vfs's own, on its volumes'
	// endpoints). True: it has answered.
	bool (*other)(void* self, service::Ask& ask) = nullptr;
	void* other_self = nullptr;

  private:
	using In = ring::Consumer<ring::UserWorld>;
	using Out = ring::Producer<ring::UserWorld>;
	struct Pair {
		service::Mapped mine, theirs;
		kaos_handle_t bell = 0, ringer = 0;
		std::optional<In> in;
		std::optional<Out> out;
		uint32_t depth = 0, filled = 0;
		uint64_t client_area = 0, client_bytes = 0, server_area = 0, server_bytes = 0;
		bool must_ring = false;
		uint32_t parked = 0; // requests that were taken and wait for the disk
		uint64_t serial = 0; // of this pair: another one may be in its place later
		std::span<const uint8_t> from() const
		{
			return {reinterpret_cast<const uint8_t*>(theirs.at) + client_area, client_bytes};
		}
		std::span<uint8_t> to() const
		{
			return {reinterpret_cast<uint8_t*>(mine.at) + server_area, server_bytes};
		}
	};
	struct Rings {
		uint64_t badge = 0;
		Pair pairs[KAOS_FS_PAIRS];
	};
	struct Notes { // a session's ring of notices (LLD-06.6 §3.1)
		uint64_t badge = 0;
		service::Mapped mine, theirs;
		kaos_handle_t ringer = 0;
	};
	struct Waiting { // a LOCK that could not be had yet
		uint64_t token = 0, badge = 0;
		uint64_t words[2]{};
	};

	// A call or a ring's request that missed: all that is needed to ask it again.
	struct Parked {
		uint64_t call = 0; // its number for the volume
		uint64_t token = 0, tag = 0, badge = 0;
		uint64_t words[8]{};
		uint32_t count = 0;
		std::vector<uint8_t> text;
		bool own_badge = false;
		uint64_t given = 0;
		// Of a ring: which, and the slot as it was copied out.
		uint64_t pair = 0; // its serial; 0: a call
		uint32_t at = 0;
		kaos_fs_request request{};
	};

	void receive();
	void serve(service::Ask& ask);
	void rings(service::Ask& ask);
	void notices(service::Ask& ask);
	void end(Notes& n);
	void send(service::Ask& ask, Answer& a, const Pair* zero, uint64_t place);
	void end(Pair& p);
	void drop(uint64_t badge);
	bool drain(uint64_t badge, uint32_t at, Pair& p);
	void bells();
	void retry_locks();
	Answer ask_core(uint64_t call, const Request& r);
	Done ask_core(uint64_t call, uint64_t badge, Pair& p, const kaos_fs_request& q);
	void answer(service::Ask& ask, Answer& a, const uint64_t* words);
	bool again(Parked& p); // false: it missed once more
	Pair* pair_of(uint64_t badge, uint32_t at, uint64_t serial);
	const Pair* zero_of(uint64_t badge) const;
	void publish(Pair& p);

	Core& core_;
	Volume& volume_;
	Caller me_;
	kaos_handle_t endpoint_, signal_ = 0, own_set_ = 0;
	uint64_t koid_ = 0, cookie_ = 0, seen_unlocks_ = 0;
	bool over_ = false, more_ = true;
	std::unordered_map<uint64_t, std::unique_ptr<Rings>> rings_; // by a session's place
	std::unordered_map<uint64_t, std::unique_ptr<Notes>> notes_; // the same
	std::vector<Waiting> waiting_;
	std::vector<Parked> parked_;
	uint64_t calls_ = 0, serials_ = 0;
	std::vector<uint8_t> text_;
};

} // namespace kaos::fsserver
