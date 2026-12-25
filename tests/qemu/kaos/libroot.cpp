// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libroot's own layer (LLD-10.1 §8), as programs see it: error numbers and texts, mmap against a
// model in ordinary memory, threads in every order of their ends, wide and multibyte text, time,
// and what comes from FreeBSD.
#include "errors.h" // compiled in here: libroot does not export it

#include <OS.h>
#include <algorithm>
#include <cerrno>
#include <clocale>
#include <cmath>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cuchar>
#include <cwchar>
#include <fnmatch.h>
#include <getopt.h>
#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <kaos/startup.hpp>
#include <langinfo.h>
#include <pthread.h>
#include <regex.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <threads.h>
#include <unistd.h>
#include <vector>

namespace {

int g_bad;

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		__atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED);
		std::printf("libroot: wrong: %s (line %d)\n", what, line);
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)

// ---- Numbers ------------------------------------------------------------------------------------

void errors()
{
	constexpr int kKnown[] = {ENOMEM, EIO,    EACCES, EINVAL, ETIMEDOUT, EINTR,  EAGAIN,    EBUSY,
	                          EPERM,  EFAULT, ENOENT, ENOSYS, EILSEQ,    ERANGE, EOWNERDEAD};
	for (const int e : kKnown) {
		CHECK(e < 0 && std::strncmp(std::strerror(e), "Unknown", 7) != 0);
	}
	char text[64];
	CHECK(strerror_r(ENOENT, text, sizeof text) == 0 &&
	      std::strcmp(text, "No such file or directory") == 0);
	CHECK(strerror_r(ENOENT, text, 4) == ERANGE);
	// Every status is told from one that does not exist: only three are EIO.
	int unknown = 0;
	for (uint64_t s = 0; s <= KAOS_BAD_ADDRESS; s++) {
		const int e = kaos_root_status_to_errno(s);
		CHECK((e == 0) == (s == KAOS_OK) && kaos_root_error_text(e) != nullptr);
		unknown += e == EIO ? 1 : 0;
	}
	check_at(unknown == 3, "a status has no error number of its own", __LINE__);
	errno = 0;
	CHECK(close(77) == -1 && errno != 0);
}

// ---- Memory -------------------------------------------------------------------------------------

struct Random {
	uint32_t x = 12345;
	uint32_t below(uint32_t n)
	{
		x = x * 1664525 + 1013904223;
		return (x >> 8) % n;
	}
};

bool is(const char* have, const char* want)
{
	return have != nullptr && std::strcmp(have, want) == 0;
}

// Maps, unmaps and protects parts of one range at random; the model has each page's first byte and
// whether it may be touched.
void memory()
{
	constexpr uint32_t kPages = 48, kSteps = 3000;
	constexpr size_t kPage = 4096;
	auto* const base =
	    static_cast<char*>(mmap(nullptr, kPages * kPage, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0));
	CHECK(base != MAP_FAILED);
	struct Page {
		bool there = true;
		int prot = PROT_NONE;
		char byte = 0;
	} model[kPages];
	Random r;
	bool same = true;
	for (uint32_t step = 0; step < kSteps && same; step++) {
		const uint32_t first = r.below(kPages), n = 1 + r.below(std::min(kPages - first, 9u));
		char* const at = base + uint64_t{first} * kPage;
		const uint32_t what = r.below(8);
		const int prot = r.below(3) == 0   ? PROT_NONE
		                 : r.below(4) == 0 ? PROT_READ
		                                   : PROT_READ | PROT_WRITE;
		if (what == 0) {
			same = munmap(at, n * kPage) == 0;
			std::fill_n(model + first, n, Page{.there = false});
		} else if (what == 1) {
			same = mmap(at, n * kPage, prot, MAP_PRIVATE | MAP_ANON | MAP_FIXED, -1, 0) == at;
			std::fill_n(model + first, n, Page{.there = true, .prot = prot});
		} else if (what == 2) {
			const bool whole = std::all_of(model + first, model + first + n,
			                               [](const Page& p) { return p.there; });
			errno = 0;
			const int got = madvise(at, n * kPage, MADV_DONTNEED);
			same = whole ? got == 0 : got == -1 && errno == ENOMEM;
			for (uint32_t i = first; i < first + n && model[i].there; i++) {
				model[i].byte = 0;
			}
		} else {
			const bool whole = std::all_of(model + first, model + first + n,
			                               [](const Page& p) { return p.there; });
			errno = 0;
			const int got = mprotect(at, n * kPage, prot);
			same = whole ? got == 0 : got == -1 && errno == ENOMEM;
			for (uint32_t i = first; whole && i < first + n; i++) {
				model[i].prot = prot;
			}
		}
		for (uint32_t i = 0; i < kPages; i++) {
			Page& p = model[i];
			if (!p.there || p.prot == PROT_NONE) {
				continue;
			}
			same = same && base[uint64_t{i} * kPage] == p.byte;
			if ((p.prot & PROT_WRITE) != 0 && r.below(4) == 0) {
				base[uint64_t{i} * kPage] = p.byte = static_cast<char>(r.below(256));
			}
		}
	}
	check_at(same, "a page is not what the model says", __LINE__);
	CHECK(munmap(base, kPages * kPage) == 0);
	CHECK(mmap(nullptr, 0, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0) == MAP_FAILED &&
	      errno == EINVAL);

	// The allocator: sizes from a byte to a large block of its own, each keeping its contents.
	unsigned char* kept[200] = {};
	size_t size[200] = {};
	for (uint32_t step = 0; step < 4000; step++) {
		const uint32_t i = r.below(200);
		if (kept[i] != nullptr) {
			CHECK(kept[i][0] == static_cast<unsigned char>(i) &&
			      kept[i][size[i] - 1] == static_cast<unsigned char>(i));
			std::free(kept[i]);
		}
		size[i] = 1 + r.below(step % 50 == 0 ? 1000000 : 2000);
		kept[i] = static_cast<unsigned char*>(std::malloc(size[i]));
		CHECK(kept[i] != nullptr);
		std::memset(kept[i], static_cast<int>(i), size[i]);
	}
	for (unsigned char* p : kept) {
		std::free(p);
	}
	void* aligned = nullptr;
	CHECK(posix_memalign(&aligned, 4096, 100) == 0 &&
	      reinterpret_cast<uintptr_t>(aligned) % 4096 == 0);
	std::free(aligned);
}

// Frames that nobody can reach go back to the system while the rest of their mapping stays.
uint64_t frames()
{
	kaos::Startup s;
	kaos_domain_info i{};
	if (kaos::startup_open(__kaos_startup(), s) == kaos::StartupError::Ok) {
		(void)kaos_syscall(KAOS_SYS_DOMAIN_INFO, s.slot(KAOS_SLOT_DOMAIN),
		                   reinterpret_cast<uint64_t>(&i), 0, 0, 0, 0);
	}
	return i.frames_used;
}

// When nothing goes back any more: what is unmapped, or was a dead thread's, does so a little
// later.
uint64_t settled()
{
	uint64_t before = frames();
	for (int same = 0; same < 4;) {
		usleep(50'000);
		const uint64_t now = frames();
		same = now == before ? same + 1 : 0;
		before = now;
	}
	return before;
}

// More mappings, one after another, than the kernel has objects for: each has a guard page before
// or behind it, and all of each goes back.
void many_in_turn()
{
	constexpr size_t kPage = 4096;
	const uint64_t before = settled();
	int bad = 0;
	for (int i = 0; i < 40'000 && bad == 0; i++) {
		auto* const p = static_cast<char*>(
		    mmap(nullptr, 2 * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
		const size_t guard = i % 2 == 0 ? 0 : kPage;
		if (p == MAP_FAILED || mprotect(p + guard, kPage, PROT_NONE) != 0) {
			std::printf("libroot: mapping %d: %s: %s\n", i, p == MAP_FAILED ? "mmap" : "mprotect",
			            std::strerror(errno));
			bad++;
			break;
		}
		p[kPage - guard] = 1;
		bad += munmap(p, 2 * kPage) != 0;
	}
	check_at(bad == 0, "mappings in turn use something up", __LINE__);
	const uint64_t after = settled();
	std::printf("libroot: mappings in turn leave %lld frames\n",
	            static_cast<long long>(after - before));
	CHECK(after < before + 50);
}

void giving_back()
{
	constexpr size_t kPage = 4096, kPages = 2000;
	const uint64_t before = settled();
	auto* const p = static_cast<char*>(
	    mmap(nullptr, kPages * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0));
	CHECK(p != MAP_FAILED);
	std::memset(p, 1, kPages * kPage);
	const uint64_t all = frames();
	CHECK(all >= before + kPages);
	CHECK(madvise(p + 10 * kPage, 500 * kPage, MADV_FREE) == 0 && p[9 * kPage] == 1 &&
	      p[510 * kPage] == 1 && frames() <= all - 500 && p[10 * kPage] == 0);
	CHECK(posix_madvise(p, kPage, POSIX_MADV_DONTNEED) == 0 && p[0] == 1);
	CHECK(munmap(p + 1000 * kPage, 1000 * kPage) == 0);
	const uint64_t part = frames();
	check_at(part <= all - 1490, "a part that was unmapped keeps its frames", __LINE__);
	CHECK(munmap(p, 1000 * kPage) == 0);

	// The allocator gives back what has been free for some seconds.
	std::vector<void*> small(200'000);
	for (void*& s : small) {
		s = std::malloc(100);
		std::memset(s, 1, 100);
	}
	const uint64_t full = frames();
	for (void* const s : small) {
		std::free(s);
	}
	sleep(6);
	for (void*& s : small) { // it looks when something is freed
		s = nullptr;
	}
	for (int i = 0; i < 1000; i++) {
		small[size_t(i)] = std::malloc(100);
	}
	for (void* const s : small) {
		std::free(s);
	}
	const uint64_t now = frames();
	std::printf("libroot: malloc has %llu frames after %llu\n",
	            static_cast<unsigned long long>(now), static_cast<unsigned long long>(full));
	CHECK(now + 3000 <= full);
}

// ---- Threads ------------------------------------------------------------------------------------

int g_run, g_keys;
pthread_key_t g_key;

void* body(void* how)
{
	__atomic_fetch_add(&g_run, 1, __ATOMIC_RELAXED);
	pthread_setspecific(g_key, how);
	const auto n = reinterpret_cast<uintptr_t>(how);
	if (n % 3 == 1) {
		sched_yield();
	}
	if (n % 2 == 0) {
		pthread_exit(how);
	}
	return how;
}

void threads()
{
	constexpr int kRounds = 100;
	CHECK(pthread_key_create(&g_key,
	                         [](void*) { __atomic_fetch_add(&g_keys, 1, __ATOMIC_RELAXED); }) == 0);
	for (uintptr_t round = 0; round < kRounds; round++) {
		pthread_t t[6];
		for (uintptr_t i = 0; i < 6; i++) {
			CHECK(pthread_create(&t[i], nullptr, body,
			                     reinterpret_cast<void*>(6 * round + i + 1)) == 0);
		}
		// Joined last to first, detached while they run, and detached when they may have ended.
		for (uintptr_t i = 6; i-- > 0;) {
			if (i % 3 == 2) {
				CHECK(pthread_detach(t[i]) == 0);
			} else {
				void* result = nullptr;
				CHECK(pthread_join(t[i], &result) == 0 &&
				      result == reinterpret_cast<void*>(6 * round + i + 1));
			}
		}
	}
	for (int i = 0; i < 1000 && __atomic_load_n(&g_keys, __ATOMIC_ACQUIRE) != 6 * kRounds; i++) {
		usleep(1000); // the detached
	}
	CHECK(g_run == 6 * kRounds && g_keys == 6 * kRounds);
	CHECK(pthread_key_delete(g_key) == 0);

	pthread_attr_t a;
	size_t size = 0;
	void* at = nullptr;
	pthread_t t;
	CHECK(pthread_attr_init(&a) == 0 && pthread_attr_setstacksize(&a, size_t{128} * 1024) == 0);
	CHECK(pthread_create(
	          &t, &a,
	          [](void*) -> void* {
		          pthread_attr_t mine;
		          void* low = nullptr;
		          size_t n = 0;
		          char here = 0;
		          const bool ok = pthread_getattr_np(pthread_self(), &mine) == 0 &&
				                  pthread_attr_getstack(&mine, &low, &n) == 0 && &here >= low &&
				                  &here < static_cast<char*>(low) + n && n >= size_t{128} * 1024;
		          return ok ? &g_run : nullptr;
	          },
	          nullptr) == 0);
	void* ok = nullptr;
	CHECK(pthread_join(t, &ok) == 0 && ok != nullptr);
	CHECK(pthread_getattr_np(pthread_self(), &a) == 0 &&
	      pthread_attr_getstack(&a, &at, &size) == 0 && size == size_t{8} * 1024 * 1024);

	mtx_t m;
	cnd_t c;
	CHECK(mtx_init(&m, mtx_timed) == thrd_success && cnd_init(&c) == thrd_success);
	mtx_lock(&m);
	timespec until{};
	timespec_get(&until, TIME_UTC);
	until.tv_nsec += 2'000'000;
	until.tv_sec += until.tv_nsec / 1'000'000'000;
	until.tv_nsec %= 1'000'000'000;
	CHECK(cnd_timedwait(&c, &m, &until) == thrd_timedout);
	mtx_unlock(&m);
}

// `thread.life` (LLD-10.1 §8): threads that are killed before they begin, while they run, while
// they sleep and when they end, and are waited for, joined or left alone. Nothing is left of them.
int32 lives(void* how)
{
	const auto n = reinterpret_cast<uintptr_t>(how);
	void* const some = std::malloc(100);
	if (n % 4 == 1) {
		snooze(1'000'000'000);
	}
	if (n % 4 == 2) {
		for (;;) { // until it is killed
			__asm__ volatile("");
		}
	}
	std::free(some);
	return int32(n);
}

bool g_living;

void lives_and_deaths()
{
	g_living = true;
	(void)std::atexit([] {
		check_at(!g_living, "the team ends while the first thread runs", __LINE__);
		std::fflush(stdout);
	});
	const auto round = [](uintptr_t seed) {
		thread_id ids[8];
		for (uintptr_t i = 0; i < 8; i++) {
			// Those that spin are below the others, who must get to kill them.
			ids[i] = spawn_thread(lives, "lives", i % 4 == 2 ? 5 : B_NORMAL_PRIORITY,
			                      reinterpret_cast<void*>(i));
			CHECK(ids[i] > 0);
			if (i % 4 != 3 || i / 4 == 0) { // 7 is never begun
				CHECK(resume_thread(ids[i]) == B_OK);
			}
		}
		if (seed % 3 != 0) {
			snooze(bigtime_t(seed % 3) * 300);
		}
		for (uintptr_t k = 0; k < 8; k++) {
			const uintptr_t i = (k * 3 + seed) % 8;
			status_t result = 0;
			if (i % 4 == 1 || i % 4 == 2 || i == 7) {
				CHECK(kill_thread(ids[i]) == B_OK);
			} else if (i == 4) {
				(void)kill_thread(ids[i]); // it ends meanwhile, or has
				continue;                  // and nobody waits for it
			}
			const status_t waited = wait_for_thread(ids[i], &result);
			// One that has ended before is not known any more.
			CHECK(waited == B_BAD_THREAD_ID ||
			      (waited == B_OK && (i % 4 != 0 && i != 3 ? result != B_OK : result == int32(i))));
		}
	};
	// One that is killed while it waits: another can wait for the same.
	thread_id sleeps = spawn_thread(lives, "sleeps", B_NORMAL_PRIORITY, reinterpret_cast<void*>(1));
	const thread_id waits = spawn_thread(
	    [](void* id) -> int32 { return wait_for_thread(*static_cast<thread_id*>(id), nullptr); },
	    "waits", B_NORMAL_PRIORITY, &sleeps);
	CHECK(resume_thread(sleeps) == B_OK && resume_thread(waits) == B_OK);
	usleep(20'000);
	status_t result = 0;
	CHECK(wait_for_thread(sleeps, nullptr) == B_BAD_THREAD_ID && kill_thread(waits) == B_OK &&
	      wait_for_thread(waits, &result) == B_OK && result == B_INTERRUPTED &&
	      kill_thread(sleeps) == B_OK && wait_for_thread(sleeps, &result) == B_OK &&
	      result == B_INTERRUPTED);
	for (uintptr_t i = 0; i < 50; i++) {
		round(i);
	}
	const uint64_t before = settled();
	for (uintptr_t i = 0; i < 300; i++) {
		round(i);
	}
	const uint64_t after = settled();
	std::printf("libroot: 2,400 threads leave %lld frames\n",
	            static_cast<long long>(after - before));
	g_living = false;
	check_at(after < before + 200, "threads leave something behind", __LINE__);
}

// ---- Text ---------------------------------------------------------------------------------------

void text()
{
	wchar_t w[100];
	char b[200];
	CHECK(std::swprintf(w, 100, L"%d|%5.2f|%ls|%s|%-4x|%lc", -7, 3.14159, L"wide", "gr\u00fc\u00df",
	                    255, L'\u20ac') == 25);
	CHECK(std::wcscmp(w, L"-7| 3.14|wide|gr\u00fc\u00df|ff  |\u20ac") == 0);
	int i = 0;
	float f = 0;
	wchar_t word[20];
	CHECK(std::swscanf(L"42 1.5 \u00e4rger", L"%d %f %ls", &i, &f, word) == 3 && i == 42 &&
	      f == 1.5f && std::wcscmp(word, L"\u00e4rger") == 0);
	std::snprintf(b, sizeof b, "%ls %.3s %+d %#o %e %a", L"\u20ac", "abcdef", 5, 8, 12345.678, 1.0);
	check_at(std::strcmp(b, "\u20ac abc +5 010 1.234568e+04 0x1p+0") == 0, b, __LINE__);
	char16_t c16[2];
	char32_t c32 = 0;
	std::mbstate_t s{};
	CHECK(std::mbrtoc16(&c16[0], "\U0001F600", 4, &s) == 4 && c16[0] == 0xD83D &&
	      std::mbrtoc16(&c16[1], "", 0, &s) == static_cast<size_t>(-3) && c16[1] == 0xDE00);
	s = {};
	CHECK(std::mbrtoc32(&c32, "\u20ac", 3, &s) == 3 && c32 == 0x20AC);
	s = {};
	CHECK(std::c16rtomb(b, 0xD83D, &s) == 0 && std::c16rtomb(b, 0xDE00, &s) == 4 &&
	      std::memcmp(b, "\U0001F600", 4) == 0);
	CHECK(wcwidth(L'a') == 1 && wcwidth(L'\u4e2d') == 2 && wcwidth(L'\u0301') == 0 &&
	      wcwidth(L'\n') == -1);
	CHECK(std::mbstowcs(w, "\xff", 5) == static_cast<size_t>(-1) && errno == EILSEQ);
	CHECK(std::setlocale(LC_ALL, "") != nullptr && std::setlocale(LC_ALL, "xx_YY") == nullptr);
	CHECK(std::strcmp(nl_langinfo(CODESET), "UTF-8") == 0);

	char* line = nullptr;
	size_t room = 0;
	std::FILE* const in = fmemopen(const_cast<char*>("first line\nsecond"), 17, "r");
	CHECK(in != nullptr && getline(&line, &room, in) == 11 &&
	      std::strcmp(line, "first line\n") == 0 && getline(&line, &room, in) == 6 &&
	      getline(&line, &room, in) == -1);
	std::fclose(in);
	std::free(line);
	char* out = nullptr;
	size_t size = 0;
	std::FILE* const m = open_memstream(&out, &size);
	std::fprintf(m, "%s-%d", "abc", 12);
	CHECK(std::fclose(m) == 0 && size == 6 && std::strcmp(out, "abc-12") == 0);
	std::free(out);
}

// ---- Time ---------------------------------------------------------------------------------------

void times()
{
	timespec a{}, b{};
	CHECK(clock_gettime(CLOCK_MONOTONIC, &a) == 0 && usleep(2000) == 0 &&
	      clock_gettime(CLOCK_MONOTONIC, &b) == 0);
	const int64_t ns = (b.tv_sec - a.tv_sec) * 1'000'000'000 + b.tv_nsec - a.tv_nsec;
	CHECK(ns >= 2'000'000 && ns < 2'000'000'000);
	const time_t t = 1'700'000'000; // 2023-11-14 22:13:20 UTC
	tm u{}, l{};
	char s[64];
	CHECK(gmtime_r(&t, &u) != nullptr && std::strftime(s, sizeof s, "%F %T %a %j", &u) > 0 &&
	      std::strcmp(s, "2023-11-14 22:13:20 Tue 318") == 0);
	setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
	tzset();
	CHECK(localtime_r(&t, &l) != nullptr && l.tm_hour == 23 && l.tm_isdst == 0 &&
	      std::strcmp(l.tm_zone, "CET") == 0 && std::mktime(&l) == t);
	const time_t summer = 1'690'000'000;
	CHECK(localtime_r(&summer, &l) != nullptr && l.tm_isdst == 1 && l.tm_gmtoff == 7200);
	tm p{};
	CHECK(strptime("2024-02-29 01:02:03", "%Y-%m-%d %H:%M:%S", &p) != nullptr && p.tm_yday == 59 &&
	      timegm(&p) == 1'709'168'523);
}

// The clock never goes back, whichever core reads it, and the time of day is whole while somebody
// sets it: it is set to two times in turn, and what is read is one of them and a little more.
uint64_t g_last;
uint32_t g_setting;

void* reads_clock(void*)
{
	const auto ns = [](clockid_t clock) {
		timespec t{};
		(void)clock_gettime(clock, &t);
		return uint64_t(t.tv_sec) * 1'000'000'000 + uint64_t(t.tv_nsec);
	};
	bool back = false, torn = false;
	do {
		for (int i = 0; i < 1000; i++) {
			uint64_t last = __atomic_load_n(&g_last, __ATOMIC_ACQUIRE);
			const uint64_t now = ns(CLOCK_MONOTONIC);
			back = back || now < last;
			while (last < now && !__atomic_compare_exchange_n(&g_last, &last, now, false,
			                                                  __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
			}
			if (__atomic_load_n(&g_setting, __ATOMIC_ACQUIRE) == 1) {
				const uint64_t day = ns(CLOCK_REALTIME), second = 1'000'000'000;
				const uint64_t past = day % second;
				// 1,000 s and nothing, or 2,000 s and a half.
				torn = torn || !((day / second == 1000 && past < second / 2) ||
				                 (day / second == 2000 && past >= second / 2));
			}
		}
	} while (__atomic_load_n(&g_setting, __ATOMIC_ACQUIRE) != 2);
	check_at(!back, "the clock goes back", __LINE__);
	check_at(!torn, "the time of day is torn", __LINE__);
	return nullptr;
}

void clocks()
{
	const auto lease = [](uint64_t op, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0,
	                      uint64_t d = 0) {
		return kaos_syscall(KAOS_SYS_LEASE, op, a, b, c, d, 0);
	};
	const kaos_handle_t root = lease(KAOS_LEASE_OP_ROOT).r1;
	const kaos_handle_t clock = lease(KAOS_LEASE_OP_TRAP, root, 1U << KAOS_TRAP_FN_CLOCK_SET).r1;
	CHECK(root != 0 && clock != 0);
	pthread_t t[4];
	for (pthread_t& each : t) {
		CHECK(pthread_create(&each, nullptr, reads_clock, nullptr) == 0);
	}
	timespec from{}, now{};
	(void)clock_gettime(CLOCK_MONOTONIC, &from);
	uint64_t sets = 0;
	do {
		const bool two = sets++ % 2 != 0;
		const uint64_t s = lease(KAOS_LEASE_OP_TRAP_CALL, clock, KAOS_TRAP_FN_CLOCK_SET,
		                         two ? 2000 : 1000, two ? 500'000'000 : 0)
		                       .status;
		if (s != KAOS_OK) {
			check_at(false, "the clock cannot be set", __LINE__);
			break;
		}
		__atomic_store_n(&g_setting, 1, __ATOMIC_RELEASE);
		(void)clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec < from.tv_sec + 3);
	__atomic_store_n(&g_setting, 2, __ATOMIC_RELEASE);
	for (const pthread_t each : t) {
		CHECK(pthread_join(each, nullptr) == 0);
	}
	std::printf("libroot: the clock was set %llu times\n", static_cast<unsigned long long>(sets));
}

// ---- FreeBSD's, and the rest --------------------------------------------------------------------

void others()
{
	regex_t r;
	regmatch_t m[3];
	CHECK(regcomp(&r, "([a-z]+)-([0-9]{2,})", REG_EXTENDED) == 0 &&
	      regexec(&r, "..abc-123..", 3, m, 0) == 0 && m[1].rm_so == 2 && m[1].rm_eo == 5 &&
	      m[2].rm_eo == 9 && regexec(&r, "abc-1", 0, nullptr, 0) == REG_NOMATCH);
	regfree(&r);
	CHECK(regcomp(&r, "^gr.\u00df [[:upper:]][^a-z]$", REG_NOSUB | REG_ICASE) == 0 &&
	      regexec(&r, "Gr\u00fc\u00df X1", 0, nullptr, 0) == 0 &&
	      regexec(&r, "Gr\u00fc\u00df XY", 0, nullptr, 0) == REG_NOMATCH);
	regfree(&r);
	CHECK(fnmatch("*.[ch]pp", "a.cpp", 0) == 0 && fnmatch("*/b", "a.b", 0) == FNM_NOMATCH);
	char a0[] = "p", a1[] = "--size=5", a2[] = "-v", a3[] = "rest";
	char* argv[] = {a0, a1, a2, a3, nullptr};
	const option options[] = {{"size", required_argument, nullptr, 's'}, {nullptr, 0, nullptr, 0}};
	CHECK(getopt_long(4, argv, "v", options, nullptr) == 's' && std::strcmp(optarg, "5") == 0 &&
	      getopt_long(4, argv, "v", options, nullptr) == 'v' &&
	      getopt_long(4, argv, "v", options, nullptr) == -1 && optind == 3);
	const volatile double x = 5.0;
	const volatile long double lx = 0.5L;
	CHECK(std::fabs(std::tgamma(x) - 24.0) < 1e-12 &&
	      std::fabs(std::erf(0.5) - 0.5204998778130465) < 1e-15);
	CHECK(std::fabs(std::sin(lx) - 0.479425538604203000273287935215571388L) < 1e-33L);
	CHECK(std::fabs(std::pow(x, 0.5) - 2.23606797749979) < 1e-14);
	CHECK(std::strtod("0x1.8p1", nullptr) == 3.0 && std::strtold("1e-4000", nullptr) > 0.0L);
	std::jmp_buf j;
	volatile int jumps = 0;
	if (setjmp(j) < 3) {
		jumps = jumps + 1;
		std::longjmp(j, jumps);
	}
	CHECK(jumps == 3);
	unsigned char k[2][32] = {};
	CHECK(getentropy(k[0], 32) == 0 && getrandom(k[1], 32, 0) == 32 &&
	      std::memcmp(k[0], k[1], 32) != 0);
	CHECK(setenv("A_NAME", "1", 0) == 0 && setenv("A_NAME", "2", 0) == 0 &&
	      is(getenv("A_NAME"), "1") && unsetenv("A_NAME") == 0 && getenv("A_NAME") == nullptr &&
	      setenv("EMPTY", "", 1) == 0 && is(getenv("EMPTY"), ""));
	CHECK(sysconf(_SC_PAGESIZE) == 4096 && sysconf(_SC_NPROCESSORS_ONLN) >= 1 && getpid() > 0);
	errno = 0;
	CHECK(isatty(1) == 0 && errno == ENOTTY);
}

} // namespace

int main()
{
	errors();
	memory();
	giving_back();
	threads();
	lives_and_deaths();
	text();
	times();
	clocks();
	others();
	many_in_turn(); // last: the libroot that forgets does not live through it
	std::printf("libroot: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad != 0;
}
