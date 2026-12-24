// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The device_manager (LLD-05.1): the main thread has the drivers' states and answers, and calls
// nobody but `init`; four workers start drivers and call them; a prober finds the one that hangs.
#pragma once

#include <kaos/devicegraph/graph.hpp>
#include <kaos/devicegraph/stdout.hpp>
#include <kaos/devices/device.h>
#include <kaos/devices/manager.h>
#include <kaos/devices/provider.h>
#include <kaos/launch/launch.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <kaos/service/service.hpp>
#include <kaos/service/table.hpp>
#include <kaos/service/text.hpp>

namespace kaos::devices {

using service::Ask;
using service::Hold;
using service::kcall;

inline constexpr uint64_t kSecond = 1'000'000'000, kMs = 1'000'000;
inline constexpr uint64_t kCallMax = 5 * kSecond, kProbeWait = 1 * kSecond,
                          kProbeEvery = 10 * kSecond, kReadyMax = 8 * kSecond,
                          kAttachDefault = 10 * kSecond, kStopDriver = 2 * kSecond,
                          kFailureWindow = 60 * kSecond, kPowerWait = 5 * kSecond,
                          kAskAgain = 100 * kMs;
inline constexpr uint32_t kFailures = 3, kWorkers = 4, kHangTries = 3, kServicesMax = 64;
inline constexpr uint8_t kMainPriority = 168, kWorkerPriority = 100;

enum class Job : uint8_t { None, Start, Adopt, Time, Power };

// What a part has beside its place in the graph. The manager's lock guards it all.
struct Driver {
	launch::Team team;
	kaos_handle_t claim = 0;               // the Part, for every start
	kaos_handle_t lease = 0;               // INSPECT alone: the driver's handle is the last
	kaos_handle_t control = 0;             // STOP
	kaos_handle_t endpoint = 0, badge = 0; // to mint on; to call it with
	uint32_t start_number = 0;
	uint64_t attach_by = 0, stop_by = 0, start_at = 0; // 0: none
	uint64_t ends[kFailures - 1]{};                    // the last ones that count
	uint64_t last_serial = 0;                          // of the badges on its endpoint
	uint64_t asked = 0;                                // the job's place in the queue
	uint32_t failures = 0, detail = 0;
	uint32_t fed = 0; // a bit for each feed that is on
	Job job = Job::None;
	bool working = false; // a worker has it
	uint8_t why = 0;      // it gave up, or a start did: KAOS_WHY_*
	uint8_t misses = 0;   // PROBEs in a row
	bool timed = false;   // the system has its time
};

struct Node {        // published
	uint32_t id = 0; // 0: a free place
	uint32_t part = 0, access = 0;
	uint16_t device_class = 0;
	uint8_t index = 0;
	uint8_t length[4]{};
	char text[KAOS_DEVICES_TEXT_MAX]{};
};

struct Session {
	uint64_t key = 0; // the badge's value
	uint32_t classes = 0, access = 0;
	kaos_handle_t bell = 0;
};

// A call that a worker or the prober is in.
struct Calling {
	uint32_t part = kNone;
	uint64_t since = 0; // 0: none
	uint64_t number = 0;
	uint32_t tries = 0;  // times that the prober found nobody who hangs
	bool exempt = false; // POWER: it does not come back
};

class Manager
{
  public:
	int run();

  private:
	enum class End : uint8_t { Done, Back, Refused }; // of a job's step

	// ---- main.cpp: the main thread
	bool open();
	void open_log();
	void watch(kaos_handle_t source, uint64_t bits, uint32_t what, uint32_t part);
	uint64_t tick();
	void start_ready(uint64_t now);
	void ended(uint32_t part);
	void cleared(uint32_t part);
	void begin_stop(uint64_t bits);
	bool stop_step(uint64_t now); // true: all is over
	void look_at_calls(uint64_t now, uint64_t& next);
	uint32_t live() const;
	// The lock is held.
	void fail(uint32_t part, uint8_t why, uint32_t detail);
	void count_end(uint32_t part, uint8_t why, uint32_t detail);
	void kill(uint32_t part, const char* why);
	void report_stuck();
	// syslog's levels. An error is on the console too.
	static constexpr uint32_t kError = 3, kNotice = 5;
	void say(uint32_t part, kstd::StrView text, uint32_t level = kNotice);
	void name_part(service::Text& to, uint32_t part) const;

	// ---- jobs.cpp
	static void worker(uint64_t i);
	static void prober(uint64_t);
	void work(uint32_t i);
	void probe();
	void ask_for(uint32_t part, Job job); // the lock is held
	void wake_workers();
	void start(uint32_t part, Calling& c);
	End feeds(uint32_t part, Calling& c);
	End feed(uint32_t part, uint32_t f, bool adopt, Calling& c);
	End claim(uint32_t part, kaos_handle_t& lease);
	End launch_driver(uint32_t part, kaos_handle_t lease);
	void adopt(uint32_t part, Calling& c);
	void read_time(uint32_t part, Calling& c);
	void power(Calling& c);
	kaos_sysret call(uint32_t part, uint64_t tag, uint32_t words, Calling& c, uint64_t until = 0,
	                 bool exempt = false);
	uint32_t load(launch::Request& r, launch::Prepared& exe, uint32_t& detail);
	kaos_handle_t device_block(uint32_t part, uint32_t start_number);
	void below(uint32_t part, uint32_t* list, uint32_t& n) const;

	// ---- nodes.cpp
	void answer(Ask& ask);
	void from_driver(Ask& ask, uint32_t part);
	void attached(Ask& ask, uint32_t part);
	void publish(Ask& ask, uint32_t part);
	void withdraw(Ask& ask, uint32_t part);
	void peer(Ask& ask, uint32_t part);
	void from_client(Ask& ask);
	void session(Ask& ask, const Session& from);
	void list(Ask& ask);
	void open_node(Ask& ask, const Session& s);
	void watch_nodes(Ask& ask, const Session& s);
	void trusted(Ask& ask);
	void drivers(Ask& ask);
	// What the caller may do, also if it has no record yet.
	bool rights_of(uint64_t badge, Session& out);
	void drop_nodes(uint32_t part);
	void changed();

	friend int run_manager();

	service::Lock lock_;
	Graph graph_;
	drivertable::DriverTable table_;
	fdt::Blob tree_;
	Driver* drivers_ = nullptr;
	launch::Launcher launcher_;
	kaos_handle_t root_ = 0, set_ = 0, posted_ = 0, sched_ = 0, clock_ = 0;
	kaos_handle_t loader_ = 0;
	kaos_handle_t devicetree_ = 0, platform_ = 0, log_ring_ = 0;
	uint32_t console_ = kNone; // the part that has the port in stdout-path
	uint64_t ready_by_ = 0;
	bool ready_ = false;
	uint64_t stopping_ = 0; // the control signal's bits
	bool powered_ = false;  // POWER was asked of all who have it
	bool powering_ = false;
	uint64_t queue_ = 0, calls_ = 0;
	uint32_t work_ = 0;                           // changes with each job; workers wait on it
	Calling calling_[kWorkers + 1];               // the last is the prober's
	uint32_t suspect_ = kNone, suspect_call_ = 0; // for the prober
	uint32_t probe_word_ = 0;
	uint64_t probe_at_ = 0; // the next round
	log::Writer log_;
	service::Lock log_lock_;

	Node nodes_[KAOS_DEVICES_NODES_MAX];
	uint64_t generation_ = 1;
	uint32_t last_id_ = 0;
	uint64_t last_serial_ = 0; // of badges, on drivers' endpoints and this one's
	service::Table<Session> sessions_;
	struct Rights {
		bool known = false;
		uint32_t classes = 0;
	} services_[kServicesMax];
};

inline constexpr uint32_t kEndpoint = 1, kControl = 2, kPosted = 3, kEnded = 4, kLease = 5;
constexpr uint64_t cookie(uint32_t what, uint32_t part)
{
	return uint64_t{what} << 32 | part;
}
constexpr uint64_t badge_of(uint64_t kind, uint64_t serial)
{
	return kind << KAOS_DEVICE_BADGE_KIND_SHIFT | serial;
}

// The states in which a part's domain may live, or is about to.
constexpr bool counts_as_live(State s)
{
	return s == State::Feeding || s == State::Starting || s == State::Adopting ||
	       s == State::Running || s == State::Stopping;
}
uint64_t now();
void set_manager(Manager* m); // the threads' own

} // namespace kaos::devices
