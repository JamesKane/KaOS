// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "children.hpp"

#include "../signal/signal.hpp"
#include "../sync/sys.hpp"
#include "outside.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/crash.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace kaos::root;

namespace kaos::root {

namespace {

using Table = ChildTable<sync::Sys>;

constexpr uint32_t kWatchedMax = 60;                         // of a Wait_Set's 63 places
[[maybe_unused]] constexpr uint64_t kLookEvery = 50'000'000; // ns, at the others
constexpr uint32_t kGroupShift = 32;                         // the group form of a signal's bit

constinit Table g_table;
constinit uint32_t g_watched = 0; // under the table's lock, as are the next
constinit Child g_last;
constinit uint64_t g_cpu_ns = 0;

constinit TeamPage g_no_page{};
constinit TeamPage* g_page = &g_no_page;
constinit int64_t g_group = 0, g_session = 0;

void close_handle(uint64_t& h)
{
	if (h != 0) {
		(void)call(KAOS_SYS_CAP_CLOSE, h);
		h = 0;
	}
}

void free_record(Child* c)
{
	close_handle(c->domain);
	close_handle(c->control);
	if (c->page != nullptr) {
		(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, to_word(c->page), 1);
	}
	free(c);
}

bool watch(Child& c, kaos_handle_t wait_set)
{
	c.watched = g_watched < kWatchedMax && call(KAOS_SYS_WAITSET_WATCH, wait_set, c.domain,
	                                            KAOS_WS_ENDED, static_cast<uint64_t>(c.pid))
	                                               .status == KAOS_OK;
	g_watched += c.watched ? 1 : 0;
	return c.watched;
}

// Under the lock. True: nobody will ask for it, and the record is the caller's to free.
bool end_child(Child& c, const kaos_domain_info& info, kaos_handle_t wait_set)
{
	const Disposition* const d = action_of(SIGCHLD);
	if (c.watched) {
		(void)call(KAOS_SYS_WAITSET_WATCH, wait_set, c.domain, 0);
		c.watched = false;
		g_watched--;
#ifndef KAOS_ROOT_FLAW_LIST_FORGOTTEN
		for (Child* o = g_table.first(); o != nullptr; o = o->next) {
			if (!o->watched && o != &c && o->state != ChildState::Ended) {
				(void)watch(*o, wait_set);
				break;
			}
		}
#endif
	}
	c.code = info.exit_code;
	c.cpu_ns = __atomic_load_n(&c.page->cpu_time_ns, __ATOMIC_RELAXED);
	c.children_cpu_ns = __atomic_load_n(&c.page->children_cpu_ns, __ATOMIC_RELAXED);
	c.peak_pages = __atomic_load_n(&c.page->peak_frames, __ATOMIC_RELAXED);
	close_handle(c.domain);
	close_handle(c.control);
	c.state = ChildState::Ended;
	c.changed = true;
	g_last = c;
	if (d->is_ignored() || (d->flags & SA_NOCLDWAIT) != 0) {
		g_table.unlink(c);
		return true;
	}
	return false;
}

bool has_ended(const Child& c, kaos_domain_info& info)
{
	return call(KAOS_SYS_DOMAIN_INFO, c.domain, to_word(&info)).status == KAOS_OK &&
	       info.state == KAOS_DOMAIN_DEAD;
}

// Under the lock.
void send(const Child& c, int n, bool group)
{
	if (c.state == ChildState::Ended) {
		return;
	}
	const auto end = [&] {
		(void)call(KAOS_SYS_DOMAIN_KILL, c.domain, KAOS_EXIT_SIGNALED + static_cast<uint64_t>(n));
	};
	if (n == SIGKILL) { // its own children end with it
		return end();
	}
	// The bit first, then the question whether it listens. One that begins to at this moment
	// finds the bit; then both act on it, and do the same.
	const bool mine = is_mine_to_do<sync::Sys>(*c.page, bit_of(n), [&] {
		(void)call(KAOS_SYS_SIGNAL_RAISE, c.control, bit_of(n) << (group ? kGroupShift : 0));
	});
	if (mine && ends_a_team(n)) {
		end();
	}
}

int code_to_status(int64_t code)
{
	const uint64_t c = static_cast<uint64_t>(code);
	if (c > KAOS_EXIT_SIGNALED && c < KAOS_EXIT_SIGNALED + kSignals) {
		return static_cast<int>(c - KAOS_EXIT_SIGNALED);
	}
	if (c == KAOS_EXIT_FAULT) {
		return SIGSEGV;
	}
	// Below zero are the kernel's other reasons.
	return code < 0 ? SIGKILL : static_cast<int>(c & 0xff) << 8;
}

int status_of(const Child& c)
{
	return c.state == ChildState::Stopped   ? c.stop_signal << 8 | 0x7f
	       : c.state == ChildState::Running ? 0x13
	                                        : code_to_status(c.code);
}

struct Events {
	Seen first = event_now();
	static Seen now() { return event_now(); }
	bool over() const { return firm_handler_ran(first); }
	static void wait(const Seen& seen) { event_wait(seen, UINT64_MAX); }
};

} // namespace

void children_start()
{
	const kaos_startup_header& h = g_team.startup.header();
	if (const kaos_startup_slot* const s = g_team.startup.find("team-page"); s != nullptr) {
		const kaos_sysret at = call(KAOS_SYS_VM_MAP, g_team.domain, s->handle, 0, 1, 0,
		                            uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE);
		if (at.status == KAOS_OK) {
			g_page = reinterpret_cast<TeamPage*>(at.r1);
		}
	}
	const auto own = static_cast<int64_t>(g_team.koid);
	const kaos_startup_slot* const s = g_team.startup.find("signal");
	g_group = h.process_group != 0 ? h.process_group : own;
	g_session = s != nullptr && s->aux != 0 ? static_cast<int64_t>(s->aux) : own;
}

TeamPage& team_page()
{
	return *g_page;
}
int64_t my_group()
{
	return g_group;
}
int64_t my_session()
{
	return g_session;
}

void child_add(Child* child, kaos_handle_t wait_set)
{
	bool more = false;
	{
		const Table::Held held(g_table.lock());
		g_table.add(*child);
		more = !watch(*child, wait_set); // one that has ended already is reported at once
	}
	if (more) {
		look_again(); // it has a time to wake up by now
	}
}

void child_ended(int64_t pid, kaos_handle_t wait_set)
{
	Child* gone = nullptr;
	{
		const Table::Held held(g_table.lock());
		Child* const c = g_table.find(pid);
		kaos_domain_info info{};
		if (c == nullptr || c->state == ChildState::Ended || !has_ended(*c, info)) {
			return;
		}
		gone = end_child(*c, info, wait_set) ? c : nullptr;
	}
	if (gone != nullptr) {
		free_record(gone);
	}
	child_changed();
}

uint64_t children_look(kaos_handle_t wait_set)
{
#ifdef KAOS_ROOT_FLAW_LIST_FORGOTTEN
	(void)wait_set;
	return UINT64_MAX;
#else
	for (;;) {
		Child* gone = nullptr;
		bool ended = false, more = false;
		{
			const Table::Held held(g_table.lock());
			for (Child* c = g_table.first(); c != nullptr; c = c->next) {
				kaos_domain_info info{};
				if (c->watched || c->state == ChildState::Ended) {
					continue;
				}
				if (has_ended(*c, info)) {
					ended = true;
					gone = end_child(*c, info, wait_set) ? c : nullptr;
					break;
				}
				more = true;
			}
		}
		if (gone != nullptr) {
			free_record(gone);
		}
		if (!ended) {
			return more ? monotonic_ns() + kLookEvery : UINT64_MAX;
		}
		child_changed();
	}
#endif
}

bool last_child(int64_t& pid, int& code, int& status)
{
	const Table::Held held(g_table.lock());
	const int s = status_of(g_last);
	pid = g_last.pid;
	code = g_last.state == ChildState::Stopped   ? CLD_STOPPED
	       : g_last.state == ChildState::Running ? CLD_CONTINUED
	       : WIFEXITED(s)                        ? CLD_EXITED
	                                             : CLD_KILLED;
	status = WIFEXITED(s) ? WEXITSTATUS(s) : WIFSTOPPED(s) ? WSTOPSIG(s) : WTERMSIG(s);
	return pid != 0;
}

int signal_child(int64_t pid, int n)
{
	const Table::Held held(g_table.lock());
	const Child* const c = g_table.find(pid);
	if (c == nullptr) {
		return ESRCH;
	}
	if (n == SIGSTOP) {
		return ENOSYS; // P2.shell
	}
	if (n != 0) {
		send(*c, n, false);
	}
	return 0;
}

int signal_group(int64_t group, int n)
{
	const Table::Held held(g_table.lock());
	int r = ESRCH;
	for (const Child* c = g_table.first(); c != nullptr; c = c->next) {
		if (c->group == group) {
			r = 0;
			if (n != 0) {
				send(*c, n, true);
			}
		}
	}
	return r;
}

bool group_exists(int64_t group)
{
	return group == my_group() || signal_group(group, 0) == 0;
}

uint64_t children_cpu_ns()
{
	const Table::Held held(g_table.lock());
	return g_cpu_ns;
}

void write_usage()
{
	TeamPage& page = team_page();
	kaos_domain_info info{};
	(void)call(KAOS_SYS_DOMAIN_INFO, g_team.domain, to_word(&info));
	__atomic_store_n(&page.cpu_time_ns, team_cpu_ns(), __ATOMIC_RELAXED);
	__atomic_store_n(&page.children_cpu_ns, __atomic_load_n(&g_cpu_ns, __ATOMIC_RELAXED),
	                 __ATOMIC_RELAXED);
	__atomic_store_n(&page.peak_frames, info.frames_used, __ATOMIC_RELAXED);
}

} // namespace kaos::root

extern "C" {

pid_t wait4(pid_t pid, int* status, int options, struct rusage* usage) noexcept
{
	if ((options & ~(WNOHANG | WUNTRACED | WCONTINUED)) != 0) {
		return fail(EINVAL);
	}
	const WaitFor w{.pid = pid,
	                .my_group = my_group(),
	                .stopped = (options & WUNTRACED) != 0,
	                .continued = (options & WCONTINUED) != 0};
	Events events;
	Child news;
	Child* ended = nullptr;
	switch (wait_child(g_table, w, (options & WNOHANG) != 0, events, news, ended)) {
	case Waited::NoChild:
		return fail(ECHILD);
	case Waited::NothingNew:
		return 0;
	case Waited::Interrupted:
		return fail(EINTR);
	case Waited::Child:
		break;
	}
	if (ended != nullptr) {
		{
			const Table::Held held(g_table.lock());
			g_cpu_ns += news.cpu_ns + news.children_cpu_ns;
		}
		free_record(ended);
	}
	if (status != nullptr) {
		*status = status_of(news);
	}
	if (usage != nullptr) {
		const uint64_t us = (news.cpu_ns + news.children_cpu_ns) / 1000;
		*usage = {};
		usage->ru_utime.tv_sec = static_cast<time_t>(us / 1'000'000);
		usage->ru_utime.tv_usec = static_cast<suseconds_t>(us % 1'000'000);
		usage->ru_maxrss = static_cast<long>(news.peak_pages * (kPage / 1024));
	}
	return static_cast<pid_t>(news.pid);
}
pid_t wait3(int* status, int options, struct rusage* usage) noexcept
{
	return wait4(-1, status, options, usage);
}
pid_t waitpid(pid_t pid, int* status, int options) noexcept
{
	return wait4(pid, status, options, nullptr);
}
pid_t wait(int* status) noexcept
{
	return wait4(-1, status, 0, nullptr);
}

// ---- Groups and sessions ------------------------------------------------------------------------

pid_t getpgrp(void) noexcept
{
	return static_cast<pid_t>(my_group());
}
pid_t getpgid(pid_t pid) noexcept
{
	if (pid == 0 || pid == getpid()) {
		return getpgrp();
	}
	const Table::Held held(g_table.lock());
	const Child* const c = g_table.find(pid);
	return c != nullptr ? static_cast<pid_t>(c->group) : fail(ESRCH);
}
pid_t getsid(pid_t pid) noexcept
{
	if (pid == 0 || pid == getpid()) {
		return static_cast<pid_t>(my_session());
	}
	const Table::Held held(g_table.lock());
	const Child* const c = g_table.find(pid);
	return c != nullptr ? static_cast<pid_t>(c->session) : fail(ESRCH);
}
// A group is chosen at the spawn (§4.5): this only agrees with what is so already.
int setpgid(pid_t pid, pid_t group) noexcept
{
	const pid_t who = pid == 0 ? getpid() : pid;
	if (group < 0) {
		return fail(EINVAL);
	}
	const pid_t is = getpgid(who);
	if (is < 0) {
		return -1;
	}
	return is == (group == 0 ? who : group) ? 0 : fail(who == getpid() ? EPERM : EACCES);
}
pid_t setsid(void) noexcept
{
	return fail(EPERM); // POSIX_SPAWN_SETSID
}

} // extern "C"
