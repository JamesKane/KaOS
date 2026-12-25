// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The Kernel Kit's calls on KaOS (LLD-04.4 §8): sync.beos through the numbers, sync.shared by two
// mappings of one page, sync.kill in every kind of wait, threads and their mailboxes.
#include <OS.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <semaphore.h>
#include <unistd.h>

namespace {

int g_bad;

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		__atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED);
		std::printf("kernelkit: wrong: %s (line %d)\n", what, line);
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)

template <class F> bool until(F there)
{
	const bigtime_t end = system_time() + 20'000'000;
	while (!there()) {
		if (system_time() > end) {
			return false;
		}
		snooze(500);
	}
	return true;
}
thread_id run(thread_func f, void* data = nullptr)
{
	const thread_id t = spawn_thread(f, "helper", B_NORMAL_PRIORITY, data);
	CHECK(t > 0 && resume_thread(t) == B_OK);
	return t;
}
status_t result(thread_id t)
{
	status_t s = 1;
	CHECK(wait_for_thread(t, &s) == B_OK);
	return s;
}
bool sleeps(thread_id t)
{
	thread_info i;
	return until([&] { return get_thread_info(t, &i) == B_OK && i.state == B_THREAD_WAITING; });
}

// ---- Semaphores ---------------------------------------------------------------------------------

sem_id g_sem;

void semaphores()
{
	CHECK(create_sem(-1, "bad") == B_BAD_VALUE);
	CHECK(acquire_sem(0) == B_BAD_SEM_ID && acquire_sem(-7) == B_BAD_SEM_ID);
	g_sem = create_sem(1, "a name that is longer than thirty-one bytes");
	CHECK(g_sem > 0);
	CHECK(acquire_sem_etc(g_sem, 2, B_RELATIVE_TIMEOUT, 0) == B_WOULD_BLOCK);
	CHECK(acquire_sem_etc(g_sem, 2, B_RELATIVE_TIMEOUT, 2000) == B_TIMED_OUT);
	CHECK(acquire_sem_etc(g_sem, 2, B_ABSOLUTE_TIMEOUT, 5) == B_TIMED_OUT);
	CHECK(acquire_sem_etc(g_sem, 2, B_ABSOLUTE_REAL_TIME_TIMEOUT, real_time_clock_usecs() + 2000) ==
	      B_TIMED_OUT);
	CHECK(acquire_sem(g_sem) == B_OK);
	sem_info i{};
	CHECK(get_sem_info(g_sem, &i) == B_OK && i.count == 0 && std::strlen(i.name) == 31 &&
	      i.latest_holder == find_thread(nullptr) && i.sem == g_sem);
	const thread_id t = run([](void*) { return acquire_sem(g_sem); });
	int32 count = 0;
	CHECK(until([&] { return get_sem_count(g_sem, &count) == B_OK && count == -1; }));
	CHECK(set_sem_owner(g_sem, i.team + 1) == B_NOT_ALLOWED);
	CHECK(delete_sem(g_sem) == B_OK && delete_sem(g_sem) == B_BAD_SEM_ID);
	CHECK(result(t) == B_BAD_SEM_ID);
	int32 cookie = 0;
	CHECK(get_next_sem_info(B_CURRENT_TEAM, &cookie, &i) == B_BAD_VALUE);

	sem_t s;
	CHECK(sem_init(&s, 0, 1) == 0 && sem_wait(&s) == 0);
	CHECK(sem_trywait(&s) == -1 && errno == EAGAIN);
	timespec now{};
	clock_gettime(CLOCK_REALTIME, &now);
	CHECK(sem_timedwait(&s, &now) == -1 && errno == ETIMEDOUT);
	int value = 9;
	CHECK(sem_post(&s) == 0 && sem_getvalue(&s, &value) == 0 && value == 1);
	CHECK(sem_destroy(&s) == 0 && sem_wait(&s) == -1 && errno == EINVAL);
}

struct Two {
	sem_id ping = 0, pong = 0;
};
constexpr int32 kHandovers = 3000;

void shared()
{
	uint64 memory[2] = {};
	Two here{create_shared_sem(0, "ping", &memory[0]), create_shared_sem(0, "pong", &memory[1])};
	CHECK(here.ping > 0 && here.pong > 0);
	Two there{open_shared_sem(memory[0]), open_shared_sem(memory[1])}; // the pages, mapped again
	CHECK(there.ping > 0 && there.pong > 0 && there.ping != here.ping);
	const thread_id t = run(
	    [](void* d) -> status_t {
		    const auto* const two = static_cast<const Two*>(d);
		    for (int32 i = 0; i < kHandovers; i++) {
			    if (acquire_sem(two->ping) != B_OK || release_sem(two->pong) != B_OK) {
				    return B_ERROR;
			    }
		    }
		    return B_OK;
	    },
	    &there);
	for (int32 i = 0; i < kHandovers; i++) {
		if (release_sem(here.ping) != B_OK ||
		    acquire_sem_etc(here.pong, 1, B_RELATIVE_TIMEOUT, 20'000'000) != B_OK) {
			CHECK(!"a handover");
			break;
		}
	}
	CHECK(result(t) == B_OK);
	CHECK(acquire_sem_etc(here.ping, 2, 0, 0) == B_UNSUPPORTED);
	CHECK(release_sem_etc(here.ping, 1, B_RELEASE_ALL) == B_UNSUPPORTED);
	for (const sem_id id : {here.ping, here.pong, there.ping, there.pong}) {
		CHECK(delete_sem(id) == B_OK);
	}
}

// ---- Ports --------------------------------------------------------------------------------------

port_id g_port;

void ports()
{
	CHECK(create_port(0, "p") == B_BAD_VALUE && create_port(4097, "p") == B_BAD_VALUE);
	g_port = create_port(2, "first");
	const port_id second = create_port(1, "first");
	CHECK(find_port("first") == g_port && find_port("none") == B_NAME_NOT_FOUND);
	CHECK(delete_port(second) == B_OK);
	char text[8];
	int32 code = 0;
	CHECK(read_port_etc(g_port, &code, text, sizeof text, B_RELATIVE_TIMEOUT, 0) == B_WOULD_BLOCK);
	CHECK(write_port(g_port, 11, "hello, port", 12) == B_OK);
	CHECK(write_port(g_port, 12, nullptr, 0) == B_OK);
	CHECK(write_port_etc(g_port, 13, nullptr, 0, B_RELATIVE_TIMEOUT, 1000) == B_TIMED_OUT);
	CHECK(port_count(g_port) == 2 && port_buffer_size(g_port) == 12);
	const thread_id t = run([](void*) { return write_port(g_port, 13, "x", 1); });
	CHECK(sleeps(t));
	CHECK(read_port(g_port, &code, text, sizeof text) == 8 && code == 11 &&
	      std::memcmp(text, "hello, p", 8) == 0);
	CHECK(result(t) == B_OK);
	port_info i{};
	CHECK(get_port_info(g_port, &i) == B_OK && i.capacity == 2 && i.queue_count == 2 &&
	      i.total_count == 1);
	CHECK(close_port(g_port) == B_OK && write_port(g_port, 1, nullptr, 0) == B_BAD_PORT_ID);
	CHECK(read_port(g_port, &code, text, sizeof text) == 0 && code == 12);
	CHECK(read_port(g_port, &code, text, sizeof text) == 1 && code == 13);
	CHECK(read_port(g_port, &code, text, sizeof text) == B_BAD_PORT_ID);
	uint64 badge = 0;
	CHECK(get_port_handle(g_port, &badge) == B_UNSUPPORTED); // libbe's
	CHECK(delete_port(g_port) == B_OK && port_count(g_port) == B_BAD_PORT_ID);
}

// ---- Threads ------------------------------------------------------------------------------------

int32 g_called;

bool g_stop;
status_t spin(void*)
{
	while (!__atomic_load_n(&g_stop, __ATOMIC_RELAXED)) {
	}
	return B_OK;
}
// How much of a second or so each of two threads gets.
void together(int32 one, int32 other, bigtime_t (&used)[2])
{
	__atomic_store_n(&g_stop, false, __ATOMIC_RELAXED);
	const thread_id t[2] = {spawn_thread(spin, "one", B_NORMAL_PRIORITY, nullptr),
	                        spawn_thread(spin, "other", other, nullptr)};
	CHECK(set_thread_priority(find_thread(nullptr), 99) == B_NORMAL_PRIORITY);
	CHECK(resume_thread(t[0]) == B_OK && resume_thread(t[1]) == B_OK);
	CHECK(set_thread_priority(t[0], one) == B_NORMAL_PRIORITY); // while it may run
	snooze(1'000'000);
	for (int i = 0; i < 2; i++) {
		thread_info info;
		CHECK(get_thread_info(t[i], &info) == B_OK);
		used[i] = info.user_time;
	}
	__atomic_store_n(&g_stop, true, __ATOMIC_RELAXED);
	CHECK(set_thread_priority(find_thread(nullptr), B_NORMAL_PRIORITY) == 99);
	CHECK(result(t[0]) == B_OK && result(t[1]) == B_OK);
	std::printf("kernelkit: %d and %d share %lld and %lld ms\n", int(one), int(other),
	            static_cast<long long>(used[0] / 1000), static_cast<long long>(used[1] / 1000));
}
void shares()
{
	bigtime_t used[2];
	together(15, 10, used); // 5.66 to 1, within a tenth
	check_at(used[0] * 10 > 51 * used[1] && used[0] * 10 < 62 * used[1], "a priority has no effect",
	         __LINE__);
	together(10, 10, used);
	CHECK(used[0] < 2 * used[1] && used[1] < 2 * used[0]);
	together(30, 10, used);
	CHECK(used[0] > 700'000 && used[1] > 30'000);
}

void threads()
{
	CHECK(resume_thread(1) == B_BAD_THREAD_ID && wait_for_thread(1, nullptr) == B_BAD_THREAD_ID);
	CHECK(wait_for_thread(find_thread(nullptr), nullptr) == B_WOULD_DEADLOCK);
	thread_id t = spawn_thread([](void* d) { return *static_cast<status_t*>(d) + 1; }, "adder",
	                           B_LOW_PRIORITY, &g_called);
	thread_info i;
	CHECK(find_thread("adder") == t && get_thread_info(t, &i) == B_OK &&
	      i.state == B_THREAD_SUSPENDED && i.priority == B_LOW_PRIORITY);
	CHECK(wait_for_thread_etc(t, B_RELATIVE_TIMEOUT, 0, nullptr) != B_BAD_THREAD_ID);
	g_called = 41;
	t = spawn_thread([](void* d) { return *static_cast<status_t*>(d) + 1; }, "adder", 10,
	                 &g_called);
	CHECK(rename_thread(t, "other") == B_OK && set_thread_priority(t, 15) == 10);
	CHECK(result(t) == 42); // it is started by who waits
	// Its end is known for a while after nobody waited.
	t = run([](void*) -> status_t {
		(void)on_exit_thread([](void* d) { atomic_add(static_cast<int32*>(d), 100); }, &g_called);
		exit_thread(7);
	});
	CHECK(until([&] { return get_thread_info(t, &i) == B_BAD_THREAD_ID; }));
	(void)result(run([](void*) { return B_OK; })); // frees those that have ended
	CHECK(result(t) == 7 && g_called == 141);

	// Priorities. On one core a thread gets what its level weighs, and one from 20 on leaves a
	// tenth.
	CHECK(set_thread_priority(find_thread(nullptr), 12) == B_NORMAL_PRIORITY &&
	      set_thread_priority(find_thread(nullptr), 500) == 12 &&
	      set_thread_priority(find_thread(nullptr), B_NORMAL_PRIORITY) == B_REAL_TIME_PRIORITY &&
	      set_thread_priority(1, 5) == B_BAD_THREAD_ID);
	if (sysconf(_SC_NPROCESSORS_ONLN) == 1) {
		shares();
	}

	// Mailboxes.
	const thread_id main = find_thread(nullptr);
	CHECK(!has_data(main) && send_data(1, 0, nullptr, 0) == B_BAD_THREAD_ID);
	t = run(
	    [](void* d) -> status_t {
		    const thread_id to = *static_cast<const thread_id*>(d);
		    return send_data(to, 1, "one", 4) == B_OK && send_data(to, 2, "two", 4) == B_OK
		               ? B_OK
					   : B_ERROR;
	    },
	    const_cast<thread_id*>(&main));
	thread_id sender = 0;
	char text[4] = {};
	CHECK(until([&] { return has_data(main); }));
	CHECK(receive_data(&sender, text, sizeof text) == 1 && sender == t &&
	      std::strcmp(text, "one") == 0);
	CHECK(receive_data(&sender, text, sizeof text) == 2 && std::strcmp(text, "two") == 0);
	CHECK(result(t) == B_OK);
	// A thread that ends tells those that wait to send to it.
	static thread_id target;
	static int32 go;
	target = run([](void*) -> status_t {
		return until([] { return atomic_get(&go) != 0; }) ? B_OK : B_ERROR;
	});
	CHECK(send_data(target, 1, nullptr, 0) == B_OK);
	t = run([](void*) { return send_data(target, 2, nullptr, 0); });
	CHECK(sleeps(t));
	atomic_set(&go, 1);
	CHECK(result(t) == B_BAD_THREAD_ID && result(target) == B_OK);
}

// ---- Kills --------------------------------------------------------------------------------------

benaphore g_lock;

struct Way {
	const char* name = nullptr;
	thread_func wait = nullptr;
};
constexpr Way kWays[] = {
    {"acquire_sem", [](void*) { return acquire_sem_etc(g_sem, 2, 0, 0); }},
    {"read_port", [](void*) { return status_t(read_port(g_port, nullptr, nullptr, 0)); }},
    {"port_buffer_size", [](void*) { return status_t(port_buffer_size(g_port)); }},
    {"receive_data", [](void*) { return receive_data(nullptr, nullptr, 0); }},
    {"benaphore",
	 [](void*) -> status_t {
	     benaphore_lock(&g_lock);
	     return B_OK;
     }},
    {"snooze", [](void*) { return snooze(B_INFINITE_TIMEOUT); }},
};

void kills()
{
	g_sem = create_sem(1, "kill");
	g_port = create_port(1, "kill");
	benaphore_lock(&g_lock);
	for (const Way& w : kWays) {
		const thread_id t = run(w.wait);
		CHECK(sleeps(t));
		CHECK(kill_thread(t) == B_OK);
		if (result(t) != B_INTERRUPTED) {
			std::printf("kernelkit: wrong: a thread killed in %s\n", w.name);
			g_bad++;
		}
	}
	benaphore_unlock(&g_lock);
	// The dead are out of every line, and the part that one had is back.
	int32 count = 0;
	CHECK(get_sem_count(g_sem, &count) == B_OK && count == 1);
	check_at(acquire_sem_etc(g_sem, 1, B_RELATIVE_TIMEOUT, 1'000'000) == B_OK &&
	             write_port(g_port, 5, nullptr, 0) == B_OK && port_count(g_port) == 1,
	         "a killed thread still stands in line", __LINE__);
	thread_id t = run([](void*) { return write_port(g_port, 6, nullptr, 0); });
	CHECK(sleeps(t) && kill_thread(t) == B_OK && result(t) == B_INTERRUPTED);
	int32 code = 0;
	CHECK(read_port(g_port, &code, nullptr, 0) == 0 && code == 5 && port_count(g_port) == 0);
	CHECK(benaphore_lock_etc(&g_lock, B_RELATIVE_TIMEOUT, 0) == B_OK);
	// One that never ran, and those that run all the time in the locks of libroot's own.
	t = spawn_thread([](void*) { return B_OK; }, "never", 10, nullptr);
	CHECK(kill_thread(t) == B_OK && result(t) == B_INTERRUPTED);
	for (int32 i = 0; i < 40; i++) {
		t = run([](void*) -> status_t {
			for (;;) {
				(void)release_sem_etc(g_sem, 1, B_RELEASE_IF_WAITING_ONLY);
				(void)acquire_sem_etc(g_sem, 5, B_RELATIVE_TIMEOUT, 1);
				(void)find_thread("nobody");
			}
		});
		snooze(300L * (i % 5));
		CHECK(kill_thread(t) == B_OK && result(t) == B_INTERRUPTED);
	}
	CHECK(get_sem_count(g_sem, &count) == B_OK && count == 0);
	CHECK(find_thread("nobody") == B_NAME_NOT_FOUND);
	CHECK(delete_sem(g_sem) == B_OK && delete_port(g_port) == B_OK);
}

// ---- Suspended ----------------------------------------------------------------------------------

// `qemu.dbg.suspend-resume` (LLD-02.7 §8): one that runs, one in a wait with a time, and one in
// libroot's locks all the time.
int64 g_turns, g_end;

bool suspended(thread_id t)
{
	thread_info i;
	return get_thread_info(t, &i) == B_OK && i.state == B_THREAD_SUSPENDED;
}
bool turns()
{
	const int64 from = atomic_get64(&g_turns);
	return until([&] { return atomic_get64(&g_turns) != from; });
}

void suspends()
{
	CHECK(suspend_thread(1) == B_BAD_THREAD_ID);
	thread_id t = run([](void*) -> status_t {
		while (atomic_get64(&g_end) == 0) {
			atomic_add64(&g_turns, 1);
		}
		return 5;
	});
	for (int32 i = 0; i < 20; i++) {
		CHECK(turns() && resume_thread(t) == B_BAD_THREAD_STATE);
		CHECK(suspend_thread(t) == B_OK && suspend_thread(t) == B_OK && suspended(t));
		const int64 at = atomic_get64(&g_turns);
		snooze(500);
		CHECK(atomic_get64(&g_turns) == at && resume_thread(t) == B_OK && !suspended(t));
	}
	atomic_set64(&g_end, 1);
	CHECK(result(t) == 5);

	// The time goes on, and the wait ends when it would have; or with the thread, if that is later.
	for (const bigtime_t stopped : {20'000, 150'000}) {
		static bigtime_t from, took;
		from = system_time();
		t = run([](void*) -> status_t {
			snooze_until(from + 100'000, B_SYSTEM_TIMEBASE);
			took = system_time() - from;
			return B_OK;
		});
		CHECK(sleeps(t) && suspend_thread(t) == B_OK);
		snooze_until(from + stopped, B_SYSTEM_TIMEBASE);
		CHECK(resume_thread(t) == B_OK && result(t) == B_OK);
		CHECK(took >= 100'000 && took >= stopped);
	}

	// Never in a lock that the others need.
	g_end = 0;
	t = run([](void*) -> status_t {
		while (atomic_get64(&g_end) == 0) {
			(void)find_thread("nobody");
			std::free(std::malloc(100'000));
			atomic_add64(&g_turns, 1);
		}
		return 6;
	});
	for (int32 i = 0; i < 100; i++) {
		CHECK(suspend_thread(t) == B_OK && find_thread("nobody") == B_NAME_NOT_FOUND);
		std::free(std::malloc(100'000));
		CHECK(resume_thread(t) == B_OK);
	}
	atomic_set64(&g_end, 1);
	CHECK(result(t) == 6);

	// By itself; waited for, which wakes it; and killed while it is stopped.
	t = run([](void*) -> status_t { return suspend_thread(find_thread(nullptr)); });
	CHECK(until([&] { return suspended(t); }) && resume_thread(t) == B_OK && result(t) == B_OK);
	t = run([](void*) -> status_t { return suspend_thread(find_thread(nullptr)); });
	CHECK(until([&] { return suspended(t); }) && result(t) == B_OK);
	t = run([](void*) { return snooze(B_INFINITE_TIMEOUT); });
	CHECK(sleeps(t) && suspend_thread(t) == B_OK && kill_thread(t) == B_OK &&
	      result(t) == B_INTERRUPTED);
}

} // namespace

int main()
{
	semaphores();
	shared();
	ports();
	threads();
	kills();
	suspends();
	std::printf("kernelkit: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad == 0 ? 0 : 1;
}
