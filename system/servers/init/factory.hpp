// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The domains that `init` made or was shown (LLD-03.2 §4.7): their records, swept and not watched,
// and who has to go when memory is short. `Kernel` asks about a domain, kills it and closes it:
//   bool info(kaos_handle_t, kaos_domain_info&)
//   void kill(kaos_handle_t, uint64_t code)
//   void close(kaos_handle_t)
// The caller holds a lock.
#pragma once

#include <kaos/abi/structs.h>
#include <kaos/crash.h>
#include <kaos/service/protocol.h>

namespace kaos::init {

struct Record {
	kaos_koid_t koid = 0; // 0: free
	kaos_handle_t domain = 0;
	uint64_t since = 0;
	kaos_koid_t tool = 0; // made for this trusted tool, and not for a service
	uint32_t number = 0;  // of its fault badge, if this is a SESSION's (LLD-03.7 §4.1)
	uint8_t maker = 0;    // a service's index
	uint8_t kind = 0;     // KAOS_CLASS_*
};

template <class Kernel> class Factory
{
  public:
	static constexpr uint32_t kDomainsMax = 1024, kOthersMax = 768, kToolMax = 128;
	static constexpr uint32_t kSweep = 16;
	static constexpr uint64_t kThreadWait = 30'000'000'000; // for a first thread
	static constexpr uint64_t kKilled = KAOS_EXIT_SIGNALED + KAOS_CRASH_KILL;

	constexpr explicit Factory(Kernel& kernel) : kernel_(kernel) {}

	// Is there room for one more? `all`: the registrar's share too.
	bool room(bool all, kaos_koid_t tool, uint64_t now)
	{
		sweep(kSweep, now);
		if (full(all, tool)) {
			sweep(kDomainsMax, now);
		}
		return !full(all, tool);
	}
	Record* add(const Record& record)
	{
		for (Record& r : records_) {
			if (r.koid == 0) {
				r = record;
				count_++;
				return &r;
			}
		}
		return nullptr;
	}
	Record* find(kaos_koid_t koid)
	{
		for (Record& r : records_) {
			if (r.koid == koid && koid != 0) {
				return &r;
			}
		}
		return nullptr;
	}
	Record* numbered(uint32_t number)
	{
		for (Record& r : records_) {
			if (r.koid != 0 && r.number == number && number != 0) {
				return &r;
			}
		}
		return nullptr;
	}
	// The smallest koid above `after` that `maker` had made, and still lives; or 0.
	kaos_koid_t next(kaos_koid_t after, uint8_t maker, uint64_t now)
	{
		for (;;) {
			Record* least = nullptr;
			for (Record& r : records_) {
				if (r.koid > after && r.number == 0 && r.tool == 0 && r.maker == maker &&
				    (least == nullptr || r.koid < least->koid)) {
					least = &r;
				}
			}
			if (least == nullptr) {
				return 0;
			}
			const kaos_koid_t koid = least->koid;
			if (look(*least, now)) {
				return koid;
			}
			after = koid;
		}
	}

	// True when none is left.
	bool kill_all()
	{
		for (Record& r : records_) {
			kaos_domain_info i{};
			if (r.koid == 0) {
				continue;
			}
			if (!kernel_.info(r.domain, i) || i.state == KAOS_DOMAIN_DEAD) {
				drop(r);
			} else {
				kernel_.kill(r.domain, kKilled);
			}
		}
		return count_ == 0;
	}

	// The one to end when memory is short: of the first class of 2, 0, 1 that has any, the one with
	// the most frames; never a helper of a service.
	Record* victim(uint64_t& frames)
	{
		constexpr uint8_t kOrder[] = {KAOS_CLASS_BACKGROUND, KAOS_CLASS_APPLICATION,
		                              KAOS_CLASS_TOOL};
		for (const uint8_t kind : kOrder) {
			Record* most = nullptr;
			frames = 0;
			for (Record& r : records_) {
				kaos_domain_info i{};
				if (r.koid == 0 || !eligible(r, kind) || !kernel_.info(r.domain, i) ||
				    i.state != KAOS_DOMAIN_LIVE) {
					continue;
				}
				if (most == nullptr || i.frames_used > frames) {
					most = &r;
					frames = i.frames_used;
				}
			}
			if (most != nullptr) {
				return most;
			}
		}
		return nullptr;
	}
	uint32_t count() const { return count_; }

  private:
	static bool eligible(const Record& r, uint8_t kind)
	{
#ifdef KAOS_INIT_FLAW_VICTIM
		return r.kind == kind || r.kind == KAOS_CLASS_HELPER;
#else
		return r.kind == kind;
#endif
	}
	bool full(bool all, kaos_koid_t tool) const
	{
		if (count_ >= (all ? kDomainsMax : kOthersMax)) {
			return true;
		}
		uint32_t of_tool = 0;
		for (const Record& r : records_) {
			of_tool += tool != 0 && r.koid != 0 && r.tool == tool ? 1 : 0;
		}
		return of_tool >= kToolMax;
	}
	void drop(Record& r)
	{
		kernel_.close(r.domain);
		r = {};
		count_--;
	}
	// Does it live? One that is dead goes; so does one that never got a thread.
	bool look(Record& r, uint64_t now)
	{
		kaos_domain_info i{};
		const bool known = kernel_.info(r.domain, i);
		if (known && i.state == KAOS_DOMAIN_LIVE &&
		    (i.live_threads != 0 || now - r.since < kThreadWait)) {
			return true;
		}
		if (known && i.state == KAOS_DOMAIN_LIVE) {
			kernel_.kill(r.domain, kKilled);
		}
		drop(r);
		return false;
	}
	void sweep(uint32_t steps, uint64_t now)
	{
		while (steps-- != 0) {
			Record& r = records_[at_++ % kDomainsMax];
			if (r.koid != 0) {
				(void)look(r, now);
			}
		}
	}

	Kernel& kernel_;
	Record records_[kDomainsMax]{};
	uint32_t count_ = 0, at_ = 0;
};

} // namespace kaos::init
