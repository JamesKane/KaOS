// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The system log (LLD-03.7 §3.4, §4.9). One thread takes the records and never waits; one reads the
// kernel's ring; and one takes the lines from memory to the files, when there is a volume.
#include "logfile.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/version.h>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <kaos/service/service.hpp>
#include <kaos/service/table.hpp>
#include <stdlib.h>
#include <string.h>

namespace kaos::log {

namespace {

using service::Ask;
using service::Hold;
using service::kcall;

constexpr uint8_t kReceiver = 100, kWriter = 17; // LLD-03.6 §4.3
constexpr uint64_t kKernelEvery = 250'000'000;
constexpr uint64_t kSecond = 1'000'000'000;
constexpr uint64_t kAgain = kSecond, kAgainMost = 5 * kSecond; // for a volume that is not there
constexpr uint64_t kStopWait = 2 * kSecond;
constexpr uint32_t kBadgesMax = 4;     // of one team
constexpr uint32_t kStartedMax = 1024; // by one caller that is not trusted
constexpr uint32_t kSweep = 16;
constexpr uint32_t kServices = 48;
constexpr uint32_t kSenderMax = 2 * KAOS_LOG_NAME_MAX + 2;
constexpr kstd::StrView kOwn = "syslog> ";

// By koid, or by a service's badge value, which stays the same over its restarts.
struct Team {
	uint64_t key = 0;
	uint64_t starter = 0; // the record that asked for it, whose `started` counts it
	kaos_handle_t domain = 0;
	uint32_t flags = 0, badges = 0, started = 0, lost = 0;
	Rate rate;
	char* pieces = nullptr; // a line whose end has not come yet, of kTextMax
	uint32_t pieces_size = 0;
	uint8_t name_size = 0, root_size = 0;
	char name[kSenderMax]{};
};

constinit service::Lock g_lock; // everything here
constinit service::Table<Team> g_teams;
constinit Ring g_ring;
constinit uint32_t g_swept = 0;
constinit KernelLog g_kernel;
// The writer sleeps on the first, main on the second.
constinit uint32_t g_puts = 0, g_written = 0;
constinit bool g_stop = false;
#ifdef KAOS_LOG_FLAW_WAITS
constinit service::Lock g_file_lock;
#endif

void wake(uint32_t& word)
{
	(void)__atomic_fetch_add(&word, 1, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&word), 1);
}

// The lock is held, for as long as senders have to wait: who has let go of it wakes the writer,
// once for all of its lines. An error goes to the console as well: the disk may be what is wrong.
void keep(uint64_t when, uint32_t level, kstd::StrView sender, uint64_t team, kstd::StrView text,
          uint64_t kernel = 0)
{
	static constinit char memory[sizeof(kOwn) + size_t{4} * kTextMax + 1024]{};
	Text line(memory, sizeof memory);
	line << kOwn;
	write_line(line, clock_of(*service::self().support), when, level, sender, team, text);
	const kstd::StrView all = line.view();
	g_ring.put(level, all.substr(kOwn.size()), kernel);
	if (level <= KAOS_LOG_LEVEL_ERROR && !(sender == "kernel")) {
		(void)kcall(KAOS_SYS_LOG_WRITE, reinterpret_cast<uint64_t>(all.data()),
		            all.size() < KAOS_LOG_WRITE_MAX ? all.size() : KAOS_LOG_WRITE_MAX);
	}
}

void append(Team& t, kstd::StrView s)
{
	for (const char c : s) {
		if (t.name_size < kSenderMax) {
			t.name[t.name_size++] = c;
		}
	}
}

void drop(Team* t)
{
	if (Team* const starter = g_teams.find(t->starter); starter != nullptr) {
		starter->started -= starter->started != 0 ? 1 : 0;
	}
	service::close(t->domain);
	free(t->pieces);
	g_teams.remove(t);
}

void sweep()
{
	for (uint32_t i = 0; i < kSweep && g_teams.places() != 0; i++) {
		Team* const t = g_teams.place(g_swept++ % g_teams.places());
		if (t != nullptr && t->domain != 0 && !service::domain_lives(t->domain)) {
			drop(t);
		}
	}
}

// ---- What the receiver answers ----------------------------------------------------------------

void open(Ask& ask)
{
	const uint64_t* const w = ask.words;
	const uint64_t koid = ask.count > 3 ? w[1] : 0, size = ask.count > 3 ? w[2] : 0;
	if (koid == 0 || (koid & KAOS_BADGE_INIT) != 0 || size > KAOS_LOG_NAME_MAX ||
	    ask.count != 3 + (size + 7) / 8 + 1 ||
#ifndef KAOS_LOG_FLAW_NO_PROOF
	    !ask.proves(koid, KAOS_RIGHT_INSPECT)
#else
	    false
#endif
	) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	const kstd::StrView given{reinterpret_cast<const char*>(&w[3]), size};
	const auto flags = static_cast<uint32_t>(w[0]);
	const uint32_t may = uint32_t{KAOS_LOG_READ} | KAOS_LOG_NAMES;
	const Hold hold(g_lock);
	sweep();
	Team* from = g_teams.find(ask.badge);
	const uint32_t has = from != nullptr ? from->flags : 0;
	if ((flags & may & ~has) != 0 || (flags & ~(may | KAOS_LOG_RECORD_ONLY)) != 0) {
		return ask.answer(KAOS_REPLY_NOT_ALLOWED);
	}
	if (from != nullptr && (has & KAOS_LOG_NAMES) == 0 && from->started >= kStartedMax) {
		return ask.answer(KAOS_REPLY_LIMIT);
	}
	Team* t = g_teams.find(koid);
	if (t == nullptr) {
		t = g_teams.add(koid);
		if (t == nullptr) {
			return ask.answer(KAOS_REPLY_NO_MEMORY);
		}
		from = g_teams.find(ask.badge); // the table may have moved
		t->flags = flags & may;
		t->domain = ask.got[0];
		ask.got[0] = 0;
		if (from != nullptr) {
			t->starter = from->key;
			from->started++;
		}
		// Only who has NAMES may call it anything; else it is seen to be its starter's.
		if ((has & KAOS_LOG_NAMES) == 0) {
			append(*t, from != nullptr ? kstd::StrView{from->name, from->root_size} : "?");
			t->root_size = t->name_size;
			append(*t, "/");
			append(*t, given);
		} else {
			append(*t, given);
			t->root_size = t->name_size;
		}
	}
	if ((flags & KAOS_LOG_RECORD_ONLY) != 0) {
		return ask.answer(KAOS_REPLY_DONE);
	}
	if (t->badges >= kBadgesMax) {
		return ask.answer(KAOS_REPLY_LIMIT);
	}
	const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, service::self().endpoint, koid);
	if (r.status != KAOS_OK) {
		return ask.answer(KAOS_REPLY_NO_MEMORY);
	}
	t->badges++;
	ask.give(KAOS_REPLY_DONE, r.r1, 0);
}

void write(Ask& ask)
{
	const uint64_t head = ask.words[0];
	const auto size = static_cast<uint32_t>(head >> KAOS_LOG_LENGTH_SHIFT & 0xFF);
	if (ask.count < 2 || ask.caps != 0 || size > KAOS_LOG_RECORD_MAX ||
	    ask.count != 2 + (size + 7) / 8) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	ask.answer(KAOS_REPLY_DONE);
	const uint64_t now = service::now(*service::self().support);
	const uint64_t when = ask.words[1] < now ? ask.words[1] : now;
	const auto level = static_cast<uint32_t>(head & 7);
	const kstd::StrView text{reinterpret_cast<const char*>(&ask.words[2]), size};
#ifdef KAOS_LOG_TEST_ORDERS // only in a test's build
	if (text == "die!") {
		(void)kcall(KAOS_SYS_DOMAIN_KILL, service::self().startup.slot(KAOS_SLOT_DOMAIN), 9);
	}
#endif
#ifdef KAOS_LOG_FLAW_WAITS
	const Hold with_the_disk(g_file_lock);
#endif
	const Hold hold(g_lock);
	Team* t = g_teams.find(ask.badge);
	if (t == nullptr) { // from before a restart
		t = g_teams.add(ask.badge);
		if (t == nullptr) {
			return;
		}
		append(*t, "?");
	}
	t->lost += static_cast<uint32_t>(head >> KAOS_LOG_LOST_SHIFT);
	if (!t->rate.take(now)) {
		t->lost++;
		return;
	}
	const kstd::StrView sender{t->name, t->name_size};
	const uint64_t koid = (t->key & KAOS_BADGE_INIT) != 0 ? 0 : t->key;
	if (t->lost != 0) {
		service::TextOf<64> lost;
		lost << t->lost << " records of this program are lost";
		t->lost = 0;
		keep(when, 4, sender, koid, lost.view());
	}
	const bool more = (head & KAOS_LOG_MORE) != 0;
	if (more || t->pieces_size != 0) {
		if (t->pieces == nullptr) {
			t->pieces = static_cast<char*>(malloc(kTextMax));
		}
		const uint32_t n = t->pieces == nullptr               ? 0
		                   : size < kTextMax - t->pieces_size ? size
		                                                      : kTextMax - t->pieces_size;
		if (n != 0) {
			memcpy(t->pieces + t->pieces_size, text.data(), n);
			t->pieces_size += n;
		}
		if (!more || n < size) {
			keep(when, level, sender, koid, {t->pieces, t->pieces_size});
			t->pieces_size = 0;
		}
		return;
	}
	keep(when, level, sender, koid, text);
}

void tail(Ask& ask)
{
	if (ask.count != 2 || ask.caps != 0) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	const uint64_t after = ask.words[0];
	const auto level = static_cast<uint32_t>(ask.words[1] < 7 ? ask.words[1] : 7);
	const kaos_handle_t domain = service::self().startup.slot(KAOS_SLOT_DOMAIN);
	const Hold hold(g_lock);
#ifndef KAOS_LOG_FLAW_READ
	const Team* const t = g_teams.find(ask.badge);
	if (t == nullptr || (t->flags & KAOS_LOG_READ) == 0) {
		return ask.answer(KAOS_REPLY_NOT_ALLOWED);
	}
#endif
	const uint64_t size = g_ring.size_after(after, level);
	ask.words[0] = g_ring.last();
	ask.words[1] = size;
	if (size == 0) {
		return ask.answer(KAOS_REPLY_DONE, 2); // and no memory
	}
	const uint64_t pages = (size + 4095) / 4096;
	kaos_handle_t m = kcall(KAOS_SYS_MEM_CREATE, pages, KAOS_MEM_EAGER).r1;
	const uint64_t at =
	    kcall(KAOS_SYS_VM_MAP, domain, m, 0, pages, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	        .r1;
	if (at == 0) {
		service::close(m);
		return ask.answer(KAOS_REPLY_NO_MEMORY);
	}
	g_ring.copy_after(after, level, reinterpret_cast<char*>(at));
	(void)kcall(KAOS_SYS_VM_UNMAP, domain, at, pages);
	(void)kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, m);
	(void)kcall(KAOS_SYS_CAP_ATTENUATE, m, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT);
	ask.give(KAOS_REPLY_DONE, m, 2);
}

void take(Ask& ask)
{
	if (ask.kernel) {
		(void)ask.take_token();
		if (ask.tag != KAOS_KMSG_BADGE_GONE) {
			return;
		}
		const Hold hold(g_lock);
		Team* const t = g_teams.find(ask.badge);
		if (t != nullptr && (t->key & KAOS_BADGE_INIT) == 0) {
			t->badges -= t->badges != 0 ? 1 : 0;
			if (t->domain == 0 ? t->badges == 0 : !service::domain_lives(t->domain)) {
				drop(t);
			}
		}
		return;
	}
	switch (ask.tag) {
	case KAOS_LOG_PROBE:
		ask.words[0] = KAOS_LOG_VERSION;
		return ask.answer(KAOS_REPLY_DONE, 1);
	case KAOS_LOG_SESSION:
		return open(ask);
	case KAOS_LOG_LOG:
		write(ask);
		return wake(g_puts);
	case KAOS_LOG_TAIL:
		return tail(ask);
	default:
		return;
	}
}

void receive(uint64_t /*argument*/)
{
	const Caller me = service::me();
	for (;;) {
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_RECV, service::self().endpoint, 0, 0, 0, 0);
		if (r.status != KAOS_OK) {
			return;
		}
		Ask ask(me.words, r, KAOS_REPLY_BAD_REQUEST);
		take(ask);
	}
}

// ---- The kernel's lines -------------------------------------------------------------------------

uint64_t last_line()
{
	const Hold hold(g_lock);
	return g_ring.last();
}

void read_kernel(uint64_t /*argument*/)
{
	uint64_t seen = 0;
	for (uint64_t next = service::now(*service::self().support);; next += kKernelEvery) {
		{
			const Hold hold(g_lock);
			g_kernel.read(
			    [](uint64_t when, kstd::StrView text, uint64_t seq) {
				    if (!(text.substr(0, kOwn.size()) == kOwn)) {
					    keep(when, 6, "kernel", 0, text, seq);
				    }
			    },
			    [](uint64_t n) {
				    service::TextOf<64> t;
				    t << n << " records lost";
				    keep(service::now(*service::self().support), 4, "kernel", 0, t.view());
			    });
		}
		if (const uint64_t last = last_line(); last != seen) {
			seen = last;
			wake(g_puts);
		}
		service::sleep_until(next + kKernelEvery);
	}
}

// ---- The files ----------------------------------------------------------------------------------

void write_files(uint64_t most)
{
	const Caller me = service::me();
	uint64_t boot[2]{};
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
	                                         KAOS_INIT_PROBE, kaos_meta(0, 0), 0, 0);
	if (r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE && kaos_meta_words(r.r2) == 4) {
		boot[0] = me.words[2];
		boot[1] = me.words[3];
	}
	auto* const memory = malloc(sizeof(LogFile));
	LogFile* const file =
	    memory != nullptr ? new (memory) LogFile(g_ring, g_lock, most, boot) : nullptr;
	uint64_t again = 0, pause = kAgain; // when to look for the volume once more
	bool told = false;
	for (bool last = file == nullptr; !last;) {
		const uint32_t seen = __atomic_load_n(&g_puts, __ATOMIC_ACQUIRE);
		last = __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE);
		if (last || service::now(*me.support) >= again) {
#ifdef KAOS_LOG_FLAW_WAITS
			g_file_lock.acquire();
#endif
			const LogFile::Way way = file->step(me, last);
#ifdef KAOS_LOG_FLAW_WAITS
			g_file_lock.release();
#endif
			if (way == LogFile::Way::Never) {
				break;
			}
			if (way == LogFile::Way::Full && !told) {
				const Hold hold(g_lock);
				keep(service::now(*me.support), KAOS_LOG_LEVEL_ERROR, "syslog_daemon", 0,
				     "the volume of /var/log is full: lines will be lost");
				told = true;
			}
			const bool fine = way == LogFile::Way::Fine;
			told = told && !fine;
			pause = fine ? kAgain : pause;
			again = fine ? 0 : service::now(*me.support) + pause;
			pause = fine || 2 * pause > kAgainMost ? pause : 2 * pause;
		}
		if (!last) {
			// While it waits for the volume the lines need not wake it, but the stop does.
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&g_puts), seen,
			            again != 0 ? again : file->due());
		}
	}
	if (file != nullptr) { // without a vfs the daemon goes on, and needs it no more
		file->~LogFile();
		free(memory);
	}
	wake(g_written);
}

// The services' names, from `init`, which has the whole boot table before it starts anything. Only
// those two may give names and read the log.
void name_services()
{
	const Caller me = service::me();
	for (uint32_t i = 0; i < kServices; i++) {
		me.words[0] = i;
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
		                                         KAOS_INIT_SERVICE, kaos_meta(1, 0), 0, 0);
		if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE || kaos_meta_words(r.r2) < 6) {
			return;
		}
		const uint64_t size = me.words[5];
		if (size > uint64_t{kaos_meta_words(r.r2) - 6} * 8) {
			return;
		}
		Team* const t = g_teams.add(KAOS_BADGE_INIT | i);
		if (t == nullptr) {
			return;
		}
		append(*t, {reinterpret_cast<const char*>(&me.words[6]), size});
		t->root_size = t->name_size;
		const kstd::StrView name{t->name, t->name_size};
		if (name == "registrar") {
			t->flags = uint32_t{KAOS_LOG_READ} | KAOS_LOG_NAMES;
		} else if (name == "debug_server") {
			t->flags = KAOS_LOG_READ; // a report ends with the log's last lines
		}
	}
}

bool open_kernel_log()
{
	const uint64_t at =
	    kcall(KAOS_SYS_VM_MAP, service::self().startup.slot(KAOS_SLOT_DOMAIN),
		      service::self().named("log-ring"), 0, KAOS_LOG_PAGES, 0, KAOS_PROT_READ)
	        .r1;
	return at != 0 && g_kernel.open(reinterpret_cast<const void*>(at));
}

} // namespace

} // namespace kaos::log

int kaos::service::service_main()
{
	if (self().endpoint == 0) {
		return 1;
	}
	log::name_services();
	if (!spawn(log::receive, 0, log::kReceiver, "syslog.receiver")) {
		return 2;
	}
	ready();
	uint64_t most = log::kFileMax;
	for (uint32_t i = 1; i < self().startup.header().argc; i++) { // a test has smaller files
		const char* const a = self().startup.argument(i);
		most = strncmp(a, "file-max=", 9) == 0 ? strtoull(a + 9, nullptr, 10) : most;
	}
	const bool writes = spawn(log::write_files, most, log::kWriter, "syslog.writer");
	if (log::open_kernel_log()) {
		(void)spawn(log::read_kernel, 0, log::kWriter, "syslog.kernel");
	}
	wait_for_stop();
	if (writes) {
		__atomic_store_n(&log::g_stop, true, __ATOMIC_RELEASE);
		log::wake(log::g_puts);
		(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&log::g_written), 0,
		            now(*self().support) + log::kStopWait);
	}
	return 0;
}
