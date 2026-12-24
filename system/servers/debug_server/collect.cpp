// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The collector's and the writer's work (LLD-03.7 §4.2 to §4.5). Where a report cannot be a file,
// the sections that §4.5 names go to the log.
#include "server.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/version.h>
#include <kaos/crash/crash.hpp>
#include <kaos/fs/protocol.h>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/lock.hpp>
#include <stdlib.h>
#include <string.h>

namespace kaos::debug {

namespace {

using service::Hold;
using service::kcall;
using service::Text;

constexpr uint32_t kThreadsMax = 64; // in a report
constexpr uint32_t kSeenMax = 4096;  // that are stopped
constexpr uint32_t kReportMax = 512 * 1024, kShortMax = 4096;
constexpr uint32_t kTailMax = 4096; // for the last sections
constexpr uint32_t kWaiting = 8;    // reports for the writer
constexpr uint64_t kStopWait = 50'000'000;
constexpr uint32_t kStorm = 5;
constexpr uint64_t kStormSpan = 60'000'000'000;
constexpr uint32_t kLogLines = 20;
constexpr uint32_t kPriority =
    3U << KAOS_LOG_FACILITY_SHIFT | uint32_t{KAOS_LOG_LEVEL_ERROR}; // a daemon's

kaos_sysret debug(uint64_t op, uint64_t a1, uint64_t a2 = 0, uint64_t a3 = 0, uint64_t a4 = 0)
{
	return kcall(KAOS_SYS_DEBUG, op, a1, a2, a3, a4);
}
uint64_t now()
{
	return service::now(*service::self().support);
}

bool read_team(void* domain, uint64_t at, uint64_t* out, uint32_t words)
{
	return debug(KAOS_DEBUG_OP_MEM_READ, *static_cast<kaos_handle_t*>(domain), at,
	             reinterpret_cast<uint64_t>(out), words)
	           .status == KAOS_OK;
}

// ---- The other threads --------------------------------------------------------------------------

// The team's threads, stopped. The handles are of the first kThreadsMax, the faulting one first.
class Threads
{
  public:
	Threads(kaos_handle_t domain, kaos_koid_t faulting) : until_(now() + kStopWait)
	{
		handles_[0] = debug(KAOS_DEBUG_OP_OPEN, domain, faulting).r1;
		koids_[0] = faulting;
		count_ = 1;
		bool more = true;
#ifdef KAOS_DEBUG_FLAW_ONE_PASS
		(void)pass(domain, faulting, false); // who is there, once; and then stop them
		service::sleep_until(now() + 5'000'000);
		for (uint32_t i = 0; i < seen_; i++) {
			stop(domain, known_[i]);
		}
		until_ = 0;
#endif
		while (more && now() < until_) { // one that runs may make another
			more = pass(domain, faulting, true) != 0;
		}
		missed_ = more ? pass(domain, faulting, false) : 0;
	}
	~Threads()
	{
		for (kaos_handle_t& h : handles_) {
			service::close(h);
		}
	}
	Threads(const Threads&) = delete;
	Threads& operator=(const Threads&) = delete;

	uint32_t all() const { return seen_ + 1; }
	// That run still, or do so again: there was not enough time.
	uint32_t missed() const { return missed_; }
	uint32_t count() const { return count_; }
	kaos_koid_t koid(uint32_t i) const { return koids_[i]; }
	kaos_handle_t handle(uint32_t i) const { return handles_[i]; }

	// A thread that was running needs a moment until it has stopped.
	bool registers(uint32_t i, kaos_regs& out) const
	{
		for (;;) {
			const uint64_t s =
			    debug(KAOS_DEBUG_OP_REGS_GET, handles_[i], reinterpret_cast<uint64_t>(&out)).status;
			if (s == KAOS_OK) {
				return true;
			}
			const uint64_t t = now();
			if ((s != KAOS_BUSY && s != KAOS_NOT_STOPPED) || t >= until_) {
				return false;
			}
			service::sleep_until(t + 200'000);
		}
	}

  private:
	// Those that were not seen before, how many.
	uint32_t pass(kaos_handle_t domain, kaos_koid_t faulting, bool stops)
	{
		uint32_t found = 0;
		uint64_t cursor = 0;
		for (;;) {
			kaos_koid_t some[32];
			const kaos_sysret r =
			    debug(KAOS_DEBUG_OP_THREADS, domain, cursor, reinterpret_cast<uint64_t>(some), 32);
			for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
				if (some[i] != faulting && remember(some[i])) {
					found++;
					if (stops) {
						stop(domain, some[i]);
					}
				}
			}
			cursor = r.r2;
			if (r.status != KAOS_OK || cursor == 0) {
				return found;
			}
		}
	}
	bool remember(kaos_koid_t koid)
	{
		if (seen_ == kSeenMax) {
			return false;
		}
		uint32_t low = 0, high = seen_;
		while (low != high) {
			const uint32_t mid = (low + high) / 2;
			if (known_[mid] < koid) {
				low = mid + 1;
			} else {
				high = mid;
			}
		}
		if (low != seen_ && known_[low] == koid) {
			return false;
		}
		memmove(&known_[low + 1], &known_[low], (seen_ - low) * sizeof known_[0]);
		known_[low] = koid;
		seen_++;
		return true;
	}
	void stop(kaos_handle_t domain, kaos_koid_t koid)
	{
		kaos_handle_t h = debug(KAOS_DEBUG_OP_OPEN, domain, koid).r1;
		if (h == 0) {
			return; // it has ended
		}
		(void)debug(KAOS_DEBUG_OP_STOP, h);
		if (count_ == kThreadsMax) {
			return service::close(h);
		}
		koids_[count_] = koid;
		handles_[count_++] = h;
	}

	static inline constinit kaos_koid_t known_[kSeenMax]{}; // there is one collector
	uint64_t until_;
	uint32_t seen_ = 0, count_ = 0, missed_ = 0;
	kaos_koid_t koids_[kThreadsMax]{};
	kaos_handle_t handles_[kThreadsMax]{};
};

struct Info : kaos_thread_info {
	explicit Info(kaos_handle_t thread) : kaos_thread_info{}
	{
		(void)kcall(KAOS_SYS_THREAD_INFO, thread,
		            reinterpret_cast<uint64_t>(static_cast<kaos_thread_info*>(this)));
	}
	kstd::StrView name_view() const { return {name, strnlen(name, sizeof name)}; }
};

void write_threads(Text& out, const crash::Reader& read, const crash::Images& images,
                   const Threads& threads)
{
	static constexpr const char* kStates[] = {"CREATED", "READY",  "RUNNING",
	                                          "BLOCKED", "PARKED", "EXITED"};
	out << "== threads\n";
	for (uint32_t i = 1; i < threads.count() && !out.full(); i++) {
		const Info info(threads.handle(i));
		out << threads.koid(i) << " ";
		out.quoted(info.name_view())
		    << " " << (info.state < sizeof kStates / sizeof kStates[0] ? kStates[info.state] : "?")
		    << " priority " << uint32_t{info.priority} << "\n";
		kaos_regs regs{};
		if (threads.registers(i, regs)) {
			crash::write_frames(out, read, images, regs, crash::kFramesMax, "\t");
			crash::write_stack(out, read, regs, crash::kStackBytesOther, threads.koid(i));
		}
	}
	if (threads.all() > threads.count()) {
		out << threads.all() - threads.count() << " more\n";
	}
	if (threads.missed() != 0) {
		out << threads.missed() << " not stopped\n";
	}
}

// ---- Whose fault it is ----------------------------------------------------------------------

// A service is not in the records; `init` knows it.
bool ask_init(uint64_t badge, Known& out)
{
	const Caller me = service::me();
	me.words[0] = badge & KAOS_BADGE_INIT_HOLDER;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
	                                         KAOS_INIT_SERVICE_DOMAIN, kaos_meta(1, 0), 0, 0);
	const uint32_t n = kaos_meta_words(r.r2);
	if (r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE || n < 3 || kaos_meta_recv_caps(r.r2) != 1) {
		return false;
	}
	out.koid = me.words[0];
	const uint64_t size = me.words[1];
	out.names.set(
	    {reinterpret_cast<const char*>(&me.words[2]), size <= uint64_t{n - 3} * 8 ? size : 0}, {});
	out.domain = me.words[n - 1];
	return true;
}

// Five reports in a minute for one program; then the header alone.
bool storm(kstd::StrView name, uint64_t when)
{
	static constinit struct {
		uint64_t hash, since;
		uint32_t count;
	} programs[16]{};
	uint64_t hash = 0xCBF2'9CE4'8422'2325;
	for (const char c : name) {
		hash = (hash ^ static_cast<uint8_t>(c)) * 0x100'0000'01B3;
	}
	auto* at = &programs[0];
	for (auto& p : programs) {
		if (p.hash == hash) {
			at = &p;
			break;
		}
		at = p.since < at->since ? &p : at;
	}
	if (at->hash != hash || when - at->since > kStormSpan) {
		*at = {.hash = hash, .since = when, .count = 0};
	}
	return ++at->count > kStorm;
}

void answer(uint64_t token, uint32_t signal)
{
	service::me().words[0] = crash::exit_code(signal);
	(void)kcall(KAOS_SYS_IPC_REPLY, token, KAOS_VERDICT_KILL_DOMAIN, kaos_meta(1, 0));
}

// ---- The writer's queue ---------------------------------------------------------------------

constinit service::Lock g_lock;
constinit Report g_reports[kWaiting]{};
constinit uint32_t g_in = 0, g_out = 0;

// Its last lines in the system log.
void write_log(Text& out)
{
	const Caller me = service::me();
	const kaos_handle_t domain = service::self().startup.slot(KAOS_SLOT_DOMAIN);
	static constinit uint64_t serial = 0; // what is far behind need not come again
	me.words[0] = serial;
	me.words[1] = 7;
	const uint64_t t = now();
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().startup.slot(KAOS_SLOT_SYSLOG),
		                   KAOS_LOG_TAIL, kaos_meta(2, 0), t + 1'000'000'000, 0);
	if (r.status != KAOS_OK || r.r1 != KAOS_REPLY_DONE || kaos_meta_recv_caps(r.r2) != 1) {
		return;
	}
	serial = me.words[0] > kLogLines ? me.words[0] - kLogLines : 0;
	const uint64_t size = me.words[1], pages = (size + 4095) / 4096;
	kaos_handle_t m = me.words[2];
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, domain, m, 0, pages, 0, KAOS_PROT_READ).r1;
	service::close(m);
	if (at == 0) {
		return;
	}
	const kstd::StrView all{reinterpret_cast<const char*>(at), size};
	size_t from = size;
	for (uint32_t lines = 0; from != 0; from--) {
		if (all[from - 1] == '\n' && from != size && ++lines == kLogLines) {
			break;
		}
	}
	out << "== log\n" << all.substr(from);
	(void)kcall(KAOS_SYS_VM_UNMAP, domain, at, pages);
}

// `path`: the file that has it; empty: none has.
void to_log(const Report& report, kstd::StrView path)
{
	log::Writer writer(service::self().startup.slot(KAOS_SLOT_SYSLOG));
	const Caller me = service::me();
	const kstd::StrView text{report.text, report.size};
	for (size_t at = 0; path.empty() && at < text.size();) {
		const size_t end =
		    text.find('\n', at) == kstd::StrView::npos ? text.size() : text.find('\n', at);
		const kstd::StrView line = text.substr(at, end - at);
		if (line.substr(0, 11) == "== possible" || line == "== end") {
			break; // §4.5: the crash, the registers and the backtrace
		}
		(void)writer.write(me, kPriority, line);
		at = end + 1;
	}
	service::TextOf<KAOS_FS_NAME_MAX + 256> last;
	last << "report of team " << report.koid << ": " << report.size << " bytes, " << report.threads
	     << " threads (" << report.missed << " not stopped), " << report.images << " images; ";
	if (path.empty()) {
		last << "there is no volume to keep it on";
	} else {
		last << path;
	}
	(void)writer.write(me, kPriority, last.view());
}

} // namespace

void hand_over(const Report& report)
{
	{
		const Hold hold(g_lock);
		if (g_in - g_out == kWaiting) {
			free(report.text);
			return;
		}
		g_reports[g_in % kWaiting] = report;
		__atomic_store_n(&g_in, g_in + 1, __ATOMIC_RELEASE);
	}
	(void)kcall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<uint64_t>(&g_in), 1);
}

#ifdef KAOS_DEBUG_FLAW_REPORT_FIRST
namespace {
constinit uint32_t g_done = 0;
void wait_written()
{
	while (__atomic_load_n(&g_done, __ATOMIC_ACQUIRE) != __atomic_load_n(&g_in, __ATOMIC_ACQUIRE)) {
		service::sleep_until(now() + 1'000'000);
	}
}
} // namespace
#endif

void write_reports(uint64_t /*argument*/)
{
	for (;;) {
		const uint32_t in = __atomic_load_n(&g_in, __ATOMIC_ACQUIRE);
		if (in == g_out) {
			(void)kcall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<uint64_t>(&g_in), in);
			continue;
		}
		Report r;
		{
			const Hold hold(g_lock);
			r = g_reports[g_out % kWaiting];
			g_out++;
		}
		if (r.whole) {
			Text tail(r.text + r.size, kTailMax);
			tail.reserve(8);
			write_log(tail);
			tail.unreserve(8);
			tail << "== end\n";
			r.size += tail.size();
		}
		service::TextOf<KAOS_FS_NAME_MAX + 128> path;
		if (!to_file(r, path)) {
			path.cut(0);
		}
		to_log(r, path.view());
		free(r.text);
#ifdef KAOS_DEBUG_FLAW_REPORT_FIRST
		__atomic_store_n(&g_done, g_done + 1, __ATOMIC_RELEASE);
#endif
	}
}

void collect(const Fault& f)
{
	static constinit crash::Images images{};
	Known team;
	team.koid = f.badge & ~KAOS_BADGE_DEBUG_CLIENT;
	const bool found =
	    (f.badge & KAOS_BADGE_INIT) != 0 ? ask_init(f.badge, team) : known(team.koid, team);
	const kaos_koid_t faulting = f.words[KAOS_FAULT_W_KOID];
	const crash::Reader read{.read = read_team, .context = &team.domain};
	crash::Crash c;
	c.program = team.names.name_view();
	c.path = team.names.path_view();
	c.team = team.koid;
	c.uptime = f.when;
	if (const kaos_utc u = kaos_support_utc(service::self().support); u.seconds != 0) {
		c.utc = u.seconds +
		        (f.when - kaos_ticks_to_ns(service::self().support, u.ticks_at) + u.nanoseconds) /
		            1'000'000'000;
	}
	service::TextOf<64> system;
	system << "KaOS abi " << uint32_t{KAOS_ABI_VERSION >> 16} << "."
	       << uint32_t{KAOS_ABI_VERSION & 0xFFFF};
	c.system = system.view();
	__builtin_memcpy(c.fault, f.words, sizeof c.fault);

	const bool brief = !found || storm(c.program, f.when);
	Report report;
	report.koid = team.koid;
	report.names = team.names;
	report.utc = c.utc;
	report.uptime = f.when;
	report.whole = !brief;
	const uint32_t room = brief ? kShortMax : kReportMax;
	report.text = static_cast<char*>(malloc(room));
	Text out(report.text, report.text != nullptr ? room : 0);
	if (!brief) {
		out.reserve(kTailMax);
	}
	kaos_regs regs{};
	uint32_t signal = 0;
	if (brief) {
		kaos_handle_t h = found ? debug(KAOS_DEBUG_OP_OPEN, team.domain, faulting).r1 : 0;
		const bool has =
		    h != 0 &&
		    debug(KAOS_DEBUG_OP_REGS_GET, h, reinterpret_cast<uint64_t>(&regs)).status == KAOS_OK;
		service::close(h);
		c.regs = has ? &regs : nullptr;
		signal = crash::signal_of(c.fault, has ? crash::reg(regs, 17) : 0);
		crash::write_crash(out, read, c);
		out << "== end\n";
	} else {
		const Threads threads(team.domain, faulting);
#ifdef KAOS_DEBUG_TEST_DIES // a test's build: while it reads a team
		(void)kcall(KAOS_SYS_DOMAIN_KILL, service::self().startup.slot(KAOS_SLOT_DOMAIN), 6);
#endif
		const bool has = threads.registers(0, regs);
		c.regs = has ? &regs : nullptr;
		signal = crash::signal_of(c.fault, has ? crash::reg(regs, 17) : 0);
		crash::write_crash(out, read, c);
		if (has) {
			images.find(read, crash::reg(regs, 4));
			crash::write_registers(out, regs, faulting, Info(threads.handle(0)).name_view());
			out << "== backtrace thread " << faulting << "\n";
			crash::write_frames(out, read, images, regs, crash::kFramesMax, "");
			crash::write_returns(out, read, images, regs, faulting);
			crash::write_code(out, read, regs.pc);
			crash::write_stack(out, read, regs, crash::kStackBytes, faulting);
			write_threads(out, read, images, threads);
			crash::write_images(out, read, images);
			report.images = images.count();
		}
		report.threads = threads.all();
		report.missed = threads.missed();
	}
#ifndef KAOS_DEBUG_FLAW_REPORT_FIRST
	answer(f.token, signal);
#endif
	service::close(team.domain);
	if (report.text != nullptr) {
		report.size = out.size();
		hand_over(report);
	}
#ifdef KAOS_DEBUG_FLAW_REPORT_FIRST
	wait_written();
	answer(f.token, signal);
#endif
}

} // namespace kaos::debug
