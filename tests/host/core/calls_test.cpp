// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Call dispatch on Crucible-Host (M5.calls: LLD-02.1 §2.3, §4.1, §4.2). Each status and pointer
// case runs from U-mode in the kernel's own self-test (calls_selftest.cpp); here are the order of
// the checks, a copy that faults part way, and random calls: a refused call answers zeros and a
// status its table lists, and nothing is lost whatever was called.
#include "calls_rig.hpp"

#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>

using namespace kaos;
using namespace kaos::hosttest;

// Every argument of each call is wrong at once; the first check in §2.3's order answers.
KAOS_HOST_TEST(calls, check_order, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m, 0);
	struct Case {
		UserStep step;
		uint32_t want;
		const char* what;
	};
	std::vector<Case> cases;
	uint64_t weak = 0;
	size_t at = 0;
	r.run([&](const Frame& f) -> UserStep {
		if (cases.empty()) {
			const uint32_t i = KAOS_RIGHT_INSPECT;
			r.give(r.d->header, i, weak);
			cases = {
			    {user_call(KAOS_SYS_SCHED, 77, 0, kUnmapped), KAOS_UNSUPPORTED, "op, handle"},
			    {user_call(KAOS_SYS_THREAD_CREATE, 0, kUnmapped), KAOS_BAD_HANDLE,
				 "handle, pointer"},
			    {user_call(KAOS_SYS_THREAD_CREATE, weak, kUnmapped), KAOS_NO_RIGHTS,
				 "right, pointer"},
			    {user_call(KAOS_SYS_THREAD_CREATE, r.self, kUnmapped), KAOS_BAD_ADDRESS, "pointer"},
			    {user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_CONFIGURE, r.self, kUnmapped),
				 KAOS_BAD_HANDLE, "kind, pointer"},
			    {user_call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_SET_NAME, 0, kUnmapped, 99),
				 KAOS_BAD_HANDLE, "handle, length"},
			    {user_call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_SET_NAME, r.me, kUnmapped, 99),
				 KAOS_INVALID, "length, pointer"},
			    {user_call(KAOS_SYS_CAP_COPY, 0, 1 << 5, 1), KAOS_BAD_HANDLE, "handle, rights"},
			    {user_call(KAOS_SYS_CAP_CLOSE, 0, 2), KAOS_BAD_HANDLE, "handle, flags"},
			    {user_call(KAOS_SYS_LOG_WRITE, kUnmapped, 5000), KAOS_NO_RIGHTS,
				 "authority, length"},
			    {user_call(KAOS_SYS_DOMAIN_CREATE, KAOS_AUTH_LOG, 1), KAOS_INVALID,
				 "flags, authority"},
			    {user_call(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_FIXED, 200, 1), KAOS_NO_RIGHTS,
				 "authority, quantum"},
			};
		} else {
			CHECK_MSG(f.x[crucible::rv64::reg(10)] == cases[at].want, cases[at].what);
			at++;
		}
		if (at == cases.size()) {
			r.over = true;
			return leave();
		}
		return cases[at].step;
	});
	CHECK(at == cases.size());
	(void)m.run_until([&] { return r.d->live_threads == 0; }, 1000);
	CHECK(r.all_back());
}

// A child gets what its maker both has and names, and its table's frames are its own (D-94).
KAOS_HOST_TEST(calls, domain_create, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m, KAOS_AUTH_LOG | KAOS_AUTH_MINT_EXEC);
	constexpr uint32_t kCopies = 200; // two leaves
	uint32_t at = 0;
	uint64_t child = 0, frames = 0;
	r.run([&](const Frame& f) -> UserStep {
		const uint64_t* a = &f.x[crucible::rv64::reg(10)];
		const auto& info = r.at<kaos_domain_info>(kOut);
		switch (at++) {
		case 0:
			return user_call(KAOS_SYS_DOMAIN_CREATE, KAOS_AUTH_LOG, 1);
		case 1:
			CHECK(a[0] == KAOS_INVALID);
			return user_call(KAOS_SYS_DOMAIN_CREATE, 1 << 1); // retired
		case 2:
			CHECK(a[0] == KAOS_INVALID);
			return user_call(KAOS_SYS_DOMAIN_CREATE, KAOS_AUTH_LOG | KAOS_AUTH_REALTIME);
		case 3:
			CHECK(a[0] == KAOS_OK);
			child = a[1];
			CHECK(Threads::domain_at(r.d->first_child).header.koid == a[2]);
			return user_call(KAOS_SYS_CAP_INFO, child);
		case 4:
			CHECK(a[2] == (uint32_t{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_KILL));
			return user_call(KAOS_SYS_DOMAIN_INFO, child, kOut);
		case 5:
			if (info.authorities != KAOS_AUTH_LOG) {
				CHECK_MSG(false, "a child with an authority its maker lacks");
				r.over = true;
				return leave();
			}
			frames = info.frames_used;
			break;
		case 6 + kCopies:
			CHECK(a[0] == KAOS_OK);
			return user_call(KAOS_SYS_DOMAIN_INFO, child, kOut);
		case 7 + kCopies:
			CHECK(info.frames_used == frames + 2);
			return user_call(KAOS_SYS_CAP_CLOSE, child);
		case 8 + kCopies:
			r.over = true;
			return leave();
		default:
			CHECK(a[0] == KAOS_OK);
			break;
		}
		return user_call(KAOS_SYS_CAP_COPY, r.ctx, KAOS_RIGHT_INSPECT, child);
	});
	(void)m.run_until([&] { return r.d->live_threads == 0; }, 1000);
	CHECK(r.all_back());
}

// The user memory goes away in the middle of a copy: BAD_ADDRESS, and the call did nothing.
// `calls.backlog` (LLD-02.3 §4.7): a thread makes and closes far more objects than there are slots
// for, beside a reclaim thread that gets nowhere. It ends the dead ones itself, on its own time;
// one that goes before the reclaim thread is not made to.
KAOS_HOST_TEST(calls, backlog, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m, KAOS_AUTH_LOG);
	constexpr uint32_t kRounds = 3000, kMore = 200;
	uint32_t at = 0, most = 0;
	bool refused = false;
	r.run([&](const Frame& f) -> UserStep {
		const uint64_t* a = &f.x[crucible::rv64::reg(10)];
		refused = refused || (at != 0 && a[0] != KAOS_OK);
		const uint32_t dead = r.k.kernel.reclaim_count(0);
		if (at < 2 * kRounds) {
			most = dead > most ? dead : most;
		} else if (at == 2 * kRounds) {
			r.k.current[0]->eff_prio = 200;
		}
		if (at == 2 * (kRounds + kMore) || refused) {
			CHECK_MSG(!refused, "whoever closes much uses up the slots of all");
			CHECK(most > core::kReclaimBacklog / 2 && most <= core::kReclaimBacklog + 1);
			CHECK(refused || dead >= kMore);
			r.over = true;
			return leave();
		}
		return at++ % 2 == 0 ? user_call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER)
		                     : user_call(KAOS_SYS_CAP_CLOSE, a[1]);
	});
	(void)m.run_until([&] { return r.d->live_threads == 0; }, 1000);
	CHECK(r.all_back());
}

KAOS_HOST_TEST(calls, copy_faults, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint32_t step = 0;
	const auto fault = [&](uint64_t va) { m.faults().user_copy_fault_at = va; };
	r.run([&](const Frame& f) -> UserStep {
		const uint64_t a0 = f.x[crucible::rv64::reg(10)];
		switch (step++) {
		case 0:
			r.args();
			fault(kArgs + 64);
			return user_call(KAOS_SYS_THREAD_CREATE, r.self, kArgs);
		case 1:
			CHECK(a0 == KAOS_BAD_ADDRESS && r.k.slots_out(obj::Kind::thread) == 1);
			fault(kData + 100);
			return user_call(KAOS_SYS_LOG_WRITE, kData, 200);
		case 2:
			CHECK(a0 == KAOS_BAD_ADDRESS && r.k.log.empty());
			fault(kOut + 8);
			return user_call(KAOS_SYS_THREAD_INFO, r.me, kOut);
		case 3:
			CHECK(a0 == KAOS_BAD_ADDRESS);
			std::memcpy(&r.at<char>(kOut), "hello", 5);
			return user_call(KAOS_SYS_LOG_WRITE, kOut, 5);
		default:
			CHECK(a0 == KAOS_OK && r.k.log == "hello");
			r.over = true;
			return leave();
		}
	});
	CHECK(step == 5);
	(void)m.run_until([&] { return r.d->live_threads == 0; }, 1000);
	CHECK(r.all_back());
}

namespace {

// tests/abi/call-statuses.txt, by the numbers in the golden file.
std::map<std::pair<uint64_t, int>, std::set<uint64_t>> statuses()
{
	const std::string dir = KAOS_ABI_TESTS;
	std::map<std::string, uint64_t> num;
	std::map<std::pair<uint64_t, int>, std::set<uint64_t>> out;
	std::string line;
	for (std::ifstream in(dir + "/abi1.golden"); std::getline(in, line);) {
		std::istringstream w(line);
		std::string kind, name, value;
		if (w >> kind >> name >> value && kind == "const") {
			num[name] = std::stoull(value, nullptr, 0);
		}
	}
	for (std::ifstream in(dir + "/call-statuses.txt"); std::getline(in, line);) {
		std::istringstream w(line.substr(0, line.find('#')));
		std::string call, s;
		if (!(w >> call) || line.find(" waits ") != std::string::npos ||
		    line.find(" never") != std::string::npos) {
			continue; // not built, or without a result
		}
		const size_t dot = call.find('.');
		int op = -1;
		if (dot != std::string::npos) {
			const std::string group =
			    call.starts_with("THREAD_CTL") ? "THREAD" : call.substr(0, dot);
			op = int(num.at("KAOS_" + group + "_OP_" + call.substr(dot + 1)));
		}
		auto& set = out[{num.at("KAOS_SYS_" + call.substr(0, dot)), op}];
		while (w >> s) {
			set.insert(num.at("KAOS_" + s));
		}
	}
	return out;
}

} // namespace

KAOS_HOST_TEST(calls, random, MachineBuilder::qemu_virt().cores(1))
{
	constexpr uint32_t kCalls = 20'000;
	const auto table = statuses();
	Rig r(m, uint32_t{KAOS_AUTH_LOG} | KAOS_AUTH_REALTIME | KAOS_AUTH_HARDWARE);
	std::mt19937_64 rng(kt_.seed + 1);
	std::vector<uint64_t> handles;
	std::map<uint64_t, uint32_t> ok; // by call
	std::array<uint64_t, 3> hw{};    // the newest lease, window and line
	uint32_t calls = 0;
	UserStep last;
	const auto pick = [&](std::initializer_list<uint64_t> from) {
		return from.begin()[rng() % from.size()];
	};
	const auto handle = [&]() -> uint64_t {
		return handles.empty() || rng() % 16 == 0 ? rng() % 4 : handles[rng() % handles.size()];
	};
	const auto pointer = [&] {
		return pick({kArgs, kConfig, kOut, kOut, kOut, kReadOnly, kUnmapped, kOut + 4, 0, ~7ull,
		             kData + 4096 - 16});
	};
	const auto any = [&]() -> uint64_t {
		switch (rng() % 5) {
		case 0:
			return handle();
		case 1:
			return pointer();
		case 2:
			return rng() % 8;
		case 3:
			return rng() >> rng() % 64;
		default:
			return 0;
		}
	};
	r.run([&](const Frame& f) -> UserStep {
		if (calls == 0) {
			handles = {r.self, r.me, r.ctx};
		} else {
			const uint64_t* a = &f.x[crucible::rv64::reg(10)];
			const uint64_t number = last.args[0], op = last.args[1];
			const bool with_op = core::has_operation(number);
			const auto listed = table.find({number, with_op ? int(op < 64 ? op : 64) : -1});
			const bool known =
			    listed == table.end() ? a[0] == KAOS_UNSUPPORTED : listed->second.contains(a[0]);
			if (!known) {
				CHECK_MSG(false, ("call " + std::to_string(number) + "." + std::to_string(op) +
				                  " gave " + std::to_string(a[0]))
				                     .c_str());
			}
			if (a[0] != KAOS_OK) {
				CHECK((a[1] | a[2] | a[3] | a[4]) == 0);
			} else {
				ok[number]++;
				if (number == KAOS_SYS_CAP_COPY || number == KAOS_SYS_SCHED_CREATE ||
				    number == KAOS_SYS_THREAD_CREATE || number == KAOS_SYS_DOMAIN_CREATE ||
				    number == KAOS_SYS_ENDPOINT_CREATE || number == KAOS_SYS_SIGNAL_CREATE ||
				    number == KAOS_SYS_WAITSET_CREATE ||
				    (number == KAOS_SYS_LEASE && op <= KAOS_LEASE_OP_LINE)) {
					handles.push_back(a[1]);
				}
				if (number == KAOS_SYS_LEASE && op < hw.size()) {
					hw[op] = a[1];
				}
			}
			if (handles.size() > 200) { // forget some; the table's end closes them
				handles.erase(handles.begin() + 3, handles.begin() + 20);
			}
		}
		if (calls++ == kCalls) {
			r.over = true;
			return leave();
		}
		auto& t = r.args();
		t.sched = rng() % 4 == 0 ? handle() : r.ctx;
		t.flags = rng() % 8 == 0;
		t.pc = kExits + 4 * uint64_t{calls}; // a script is one thread's
		m.script_for_entry(t.pc,
		                   std::make_unique<LambdaThread>([](const Frame&) { return leave(); }));
		t.sp = pick({0, 0x20000, 0x20000, 0x20008});
		auto& c = r.at<kaos_sched_config>(kConfig) = {};
		c.kind = uint8_t(rng() % 4);
		c.priority = uint8_t(rng());
		const auto good = [&]() -> UserStep {
			switch (rng() % 22) {
			case 0:
				return user_call(KAOS_SYS_CAP_CLOSE, handles.back(), rng() % 3);
			case 1:
				return user_call(KAOS_SYS_CAP_ATTENUATE, handles.back(), rng() % 1024);
			case 2:
				return user_call(KAOS_SYS_CAP_COPY, handle(), rng() % 32, rng() % 2 ? r.self : 0);
			case 3:
				return user_call(KAOS_SYS_CAP_INFO, handle(), pointer());
			case 4:
				return user_call(KAOS_SYS_SCHED_CREATE, rng() % 3, rng() % 260);
			case 5:
			case 6:
				return user_call(KAOS_SYS_THREAD_CREATE, r.self, kArgs);
			case 7:
				return user_call(KAOS_SYS_THREAD_START, handle());
			case 8:
				return user_call(KAOS_SYS_THREAD_INFO, handle(), pointer());
			case 9:
				return user_call(KAOS_SYS_DOMAIN_INFO, r.self, pointer());
			case 10:
				return user_call(KAOS_SYS_LOG_WRITE, pointer(), rng() % 20);
			case 11:
				return user_call(KAOS_SYS_SCHED, rng() % 4, handle(),
				                 rng() % 2 ? kConfig : handle());
			case 12:
				return user_call(KAOS_SYS_THREAD_CTL, rng() % 2, handle(), kOut, rng() % 40);
			case 13:
				return user_call(KAOS_SYS_DOMAIN_CREATE, rng() % 16, rng() % 8 == 0);
			case 14:
				return user_call(KAOS_SYS_ENDPOINT_CREATE, rng() % 8192);
			case 15: {
				const uint64_t n = KAOS_SYS_IPC_CALL + rng() % 4;
				return user_call(n, handle(), rng() % 2, rng() % 4 != 0 ? 0 : any(), handle(), 1);
			}
			case 16:
				return user_call(KAOS_SYS_SIGNAL_CREATE, rng() % 16 == 0, rng() % 4);
			case 17:
				return user_call(KAOS_SYS_WAITSET_CREATE);
			case 18: {
				const uint64_t n = KAOS_SYS_SIGNAL_RAISE + rng() % 5;
				return n == KAOS_SYS_WAITSET_CREATE
				           ? user_call(KAOS_SYS_SIGNAL_RAISE, handle(), rng() % 4)
					   : n == KAOS_SYS_WAITSET_WATCH
				           ? user_call(n, handle(), handle(), rng() % 4, rng())
					   : n == KAOS_SYS_WAITSET_WAIT ? user_call(n, handle(), pointer(), rng() % 10)
						                            : user_call(n, handle(), rng() % 4);
			}
			case 19: {
				const uint64_t op = pick({0, 1, 1, 1, 2, 3, 4, 8, 9, 10, 11, 14});
				const uint64_t of =
				    op == KAOS_LEASE_OP_ACK || op == KAOS_LEASE_OP_INFO ? hw[2] : hw[0];
				return user_call(KAOS_SYS_LEASE, op, rng() % 4 == 0 ? handle() : of,
				                 pick({0, 1, rng() % 64, hw[1], 0x4000'0000, 0x8000'0000}),
				                 pick({1, 3, 700}), rng() % 16 == 0);
			}
			case 20: { // in eight places: the machine looks at every page there is, at every step
				const uint64_t at = 0x10'0000'0000 + rng() % 8 * 0x2000;
				return rng() % 3 == 0
				           ? user_call(KAOS_SYS_VM_UNMAP, r.self, at, 2)
						   : user_call(KAOS_SYS_VM_MAP, r.self, rng() % 4 == 0 ? handle() : hw[1],
						               rng() % 2, pick({1, 2}), at,
						               KAOS_PROT_READ | KAOS_MAP_FIXED);
			}
			default:
				return user_call(rng() % 70, any(), any(), any(), any(), any(), any());
			}
		};
		do {
			last = good();
			// Nobody would end its wait: every one is a poll.
			const uint64_t number = last.args[0];
			if (number == KAOS_SYS_IPC_CALL || number == KAOS_SYS_IPC_RECV) {
				last.args[number == KAOS_SYS_IPC_CALL ? 4 : 2] = 1;
			} else if (number == KAOS_SYS_IPC_REPLY_RECV) {
				last.args[5] = 1;
			} else if (number == KAOS_SYS_SIGNAL_WAIT || number == KAOS_SYS_WAITSET_WAIT ||
			           number == KAOS_SYS_ADDR_WAIT) {
				last.args[number == KAOS_SYS_WAITSET_WAIT ? 4 : 3] = 1;
			}
			// Not its own end, nor that of the domain or what it runs on.
		} while (last.args[0] == KAOS_SYS_THREAD_EXIT ||
		         (last.args[0] == KAOS_SYS_CAP_CLOSE &&
		          (last.args[1] == r.self || last.args[1] == r.me || last.args[1] == r.ctx)) ||
		         (last.args[0] == KAOS_SYS_CAP_CLOSE && last.args[2] != 0) ||
		         (last.args[0] == KAOS_SYS_CAP_ATTENUATE && last.args[1] == r.self));
		return last;
	});
	CHECK(calls == kCalls + 1);
	for (const uint64_t n :
	     {KAOS_SYS_CAP_CLOSE, KAOS_SYS_CAP_ATTENUATE, KAOS_SYS_CAP_COPY, KAOS_SYS_CAP_INFO,
	      KAOS_SYS_SCHED_CREATE, KAOS_SYS_THREAD_CREATE, KAOS_SYS_THREAD_START,
	      KAOS_SYS_THREAD_INFO, KAOS_SYS_DOMAIN_INFO, KAOS_SYS_DOMAIN_CREATE, KAOS_SYS_LOG_WRITE,
	      KAOS_SYS_SCHED, KAOS_SYS_THREAD_CTL, KAOS_SYS_ENDPOINT_CREATE, KAOS_SYS_LEASE,
	      KAOS_SYS_VM_MAP}) {
		if (ok[n] <= 20) {
			std::fprintf(stderr, "call %u: %u OK\n", uint32_t(n), ok[n]);
			CHECK_MSG(false, "a call that hardly ever succeeds");
		}
	}
	(void)m.run_until([&] { return false; }, 1000); // those that were started end
	CHECK(r.all_back());
}
