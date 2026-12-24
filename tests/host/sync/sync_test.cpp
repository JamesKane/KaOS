// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-04.4 §8's host tests of libroot's locks, semaphores and ports: BeOS's rules, and threads that
// do everything at once.
#include "host_sys.hpp"
#include "sync/port.hpp"
#include "sync/semaphore.hpp"
#include "sync/table.hpp"

#include <array>
#include <cstdlib>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace kaos::root::sync;
using namespace kaos::hosttest;
using enum Answer;

#ifndef KAOS_SYNC_FLAW
#define KAOS_SYNC_FLAW
#endif
using S = HostSys<Flaws{KAOS_SYNC_FLAW}>;

template <class F> void until(F&& there)
{
	const uint64_t end = in_ms(2000);
	while (!there() && now_ns() < end) {
		std::this_thread::sleep_for(std::chrono::microseconds(50));
	}
}

// Until a thread that `f` starts stands in line: it does so before it first sleeps.
template <class F> std::thread in_line(F&& f)
{
	const uint64_t before = S::calls;
	std::thread t(std::forward<F>(f));
	until([&] { return S::calls != before; });
	return t;
}

} // namespace

// The counts that a program sees, who is served, and each flag.
KTEST_CASE(sync, beos)
{
	Semaphore<S> s;
	s.init(2);
	CHECK(s.acquire(0, kPoll) == bad_value && s.acquire(-1, kPoll) == bad_value);
	CHECK(s.acquire(3, kPoll) == would_block && s.count() == 2);
	CHECK(s.acquire(2, kPoll) == ok && s.count() == 0);
	CHECK(s.acquire(1, in_ms(1)) == timed_out && s.count() == 0);
	CHECK(s.release(0) == bad_value && s.release(-1) == bad_value);
	CHECK(s.release(INT32_MAX) == ok && s.release(1) == bad_value && s.count() == INT32_MAX);
	CHECK(s.acquire(INT32_MAX, kPoll) == ok);

	// Three wait for 2, 1 and 1. What comes goes to the first until it has all.
	std::array<std::atomic<int>, 3> got{};
	const std::array<int32_t, 3> wants{2, 1, 1};
	std::vector<std::thread> threads;
	int32_t below = 0;
	for (std::size_t i = 0; i < 3; i++) {
		threads.emplace_back([&, i] { got[i] = s.acquire(wants[i], kNoLimit) == ok ? 1 : -1; });
		below -= wants[i];
		until([&] { return s.count() == below; });
	}
	CHECK(s.count() == -4);
	CHECK(s.release(1) == ok && s.count() == -3);
	std::this_thread::sleep_for(std::chrono::milliseconds(5));
	CHECK(got[0] == 0 && got[1] == 0 && got[2] == 0);
	CHECK(s.acquire(1, kPoll) == would_block);
	CHECK(s.release(1) == ok);
	until([&] { return got[0] != 0; });
	CHECK(got[0] == 1 && got[1] == 0 && s.count() == -2);
	// Only as many as wait, and then all of them.
	CHECK(s.release(1, false, true) == ok);
	until([&] { return got[1] != 0; });
	CHECK(got[1] == 1 && got[2] == 0 && s.count() == -1);
	CHECK(s.release(5, false, true) == ok);
	until([&] { return got[2] != 0; });
	CHECK(got[2] == 1 && s.count() == 0);
	CHECK(s.release(5, false, true) == ok);
	CHECK_MSG(s.count() == 0, "a release for waiters alone was kept");
	CHECK(s.release(0, true) == ok && s.count() == 0);
	for (std::thread& t : threads) {
		t.join();
	}
	threads.clear();

	// A part that was granted goes back, and to the next in line.
	std::atomic<int> second{};
	threads.emplace_back([&] { got[0] = s.acquire(3, in_ms(40)) == timed_out ? 2 : -1; });
	until([&] { return s.count() == -3; });
	threads.emplace_back([&] { second = s.acquire(1, kNoLimit) == ok ? 1 : -1; });
	until([&] { return s.count() == -4; });
	CHECK(s.release(2) == ok);
	threads[0].join();
	threads[1].join();
	CHECK(got[0] == 2 && second == 1 && s.count() == 1);
	threads.clear();

	threads.emplace_back([&] { got[0] = s.acquire(2, kNoLimit) == gone ? 3 : -1; });
	until([&] { return s.count() == -1; });
	s.close();
	threads[0].join();
	CHECK(got[0] == 3 && s.acquire(1, kPoll) == gone);
}

KTEST_CASE(sync, crowd)
{
	Semaphore<S> s;
	s.init(3);
	std::atomic<int32_t> inside{}, most{};
	std::atomic<uint32_t> late{};
	std::vector<std::thread> threads;
	threads.reserve(6);
	for (uint32_t i = 0; i < 6; i++) {
		threads.emplace_back([&, i] {
			for (uint32_t n = 0; n < 3000; n++) {
				const auto want = int32_t(1 + (i + n) % 3);
				if (s.acquire(want, n % 5 == 0 ? now_ns() + 20'000 : kNoLimit) != ok) {
					late++;
					continue;
				}
				const int32_t now = inside.fetch_add(want) + want;
				for (int32_t m = most; now > m && !most.compare_exchange_weak(m, now);) {
				}
				inside.fetch_sub(want);
				(void)s.release(want);
			}
		});
	}
	for (std::thread& t : threads) {
		t.join();
	}
	CHECK(most <= 3 && s.count() == 3);
}

namespace {

PortMessage* message(int32_t code, std::size_t size)
{
	auto* const m = static_cast<PortMessage*>(std::malloc(sizeof(PortMessage) + size));
	*m = {.next = nullptr, .sender = 0, .size = size, .code = code};
	return m;
}
// The code of the message, or -1 with the answer.
int32_t read(Port<S>& p, uint64_t deadline, Answer& a)
{
	PortMessage* m = nullptr;
	a = p.read(m, deadline);
	if (a != ok || m == nullptr) {
		return -1;
	}
	const int32_t code = m->code;
	std::free(m);
	return code;
}
Answer write(Port<S>& p, int32_t code, uint64_t deadline)
{
	PortMessage* const m = message(code, 8);
	const Answer a = p.write(m, deadline);
	std::free(a == ok ? nullptr : m);
	return a;
}

} // namespace

KTEST_CASE(sync, port)
{
	Answer a{};
	for (const uint32_t capacity : {1u, 4096u}) {
		Port<S> p;
		p.init(capacity);
		CHECK(read(p, kPoll, a) == -1 && a == would_block);
		CHECK(read(p, in_ms(1), a) == -1 && a == timed_out);
		for (uint32_t i = 0; i < capacity; i++) {
			CHECK(write(p, int32_t(i), kPoll) == ok);
		}
		CHECK(write(p, -5, kPoll) == would_block && write(p, -5, in_ms(1)) == timed_out);
		uint64_t size = 0;
		CHECK(p.look(size, kPoll) == ok && size == 8 && p.numbers().count == capacity);
		// One that waits is next, and its message the last.
		std::atomic<int> wrote{};
		std::thread writer = in_line([&] { wrote = write(p, 99, in_ms(5000)) == ok ? 1 : -1; });
		CHECK(read(p, kPoll, a) == 0);
		writer.join();
		CHECK_MSG(wrote == 1, "a writer slept past the room that a read made");
		p.close();
		CHECK(write(p, 1, kNoLimit) == gone);
		int32_t last = -1;
		uint32_t left = 0;
		for (int32_t c = 0; (c = read(p, kNoLimit, a)) >= 0; left++) {
			last = c;
		}
		CHECK(a == gone && (wrote != 1 || (left == capacity && last == 99)));
	}
	// A reader that waits is given the message, past one that only looks.
	Port<S> p;
	p.init(1);
	std::atomic<uint64_t> saw{};
	std::atomic<int32_t> code{};
	std::thread looker = in_line([&] {
		uint64_t size = 0;
		saw = p.look(size, kNoLimit) == ok ? size : 1;
	});
	std::thread reader = in_line([&] {
		Answer b{};
		code = read(p, kNoLimit, b);
	});
	CHECK(write(p, 7, kPoll) == ok);
	looker.join();
	reader.join();
	CHECK(saw == 8 && code == 7 && p.numbers().count == 0 && p.numbers().total == 1);
}

KTEST_CASE(sync, port_crowd)
{
	Port<S> p;
	p.init(4);
	constexpr int32_t kWriters = 4, kEach = 3000, kWriter = 1 << 16;
	std::atomic<uint64_t> sum{};
	std::atomic<uint32_t> disorder{};
	std::vector<std::thread> writers, readers;
	for (int32_t w = 0; w < kWriters; w++) {
		writers.emplace_back([&, w] {
			for (int32_t i = 1; i <= kEach; i++) {
				while (write(p, w * kWriter + i, i % 7 == 0 ? now_ns() + 10'000 : kNoLimit) != ok) {
				}
			}
		});
	}
	for (uint32_t r = 0; r < 3; r++) {
		readers.emplace_back([&] {
			std::array<int32_t, kWriters> last{};
			for (;;) {
				Answer a{};
				const int32_t c = read(p, kNoLimit, a);
				if (c < 0) {
					return;
				}
				// What one reader gets of one writer is in the order in which it was written.
				int32_t& before = last[std::size_t(c / kWriter)];
				disorder += c % kWriter <= before ? 1 : 0;
				before = c % kWriter;
				sum += uint64_t(before);
			}
		});
	}
	for (std::thread& t : writers) {
		t.join();
	}
	p.close();
	for (std::thread& t : readers) {
		t.join();
	}
	CHECK(sum == uint64_t(kWriters) * kEach * (kEach + 1) / 2 && disorder == 0);
}

// One atomic instruction each while nobody waits, and again after a time that was over.
KTEST_CASE(sync, benaphore)
{
	using B = Benaphore<S>;
	uint32_t word = 0;
	uint64_t shared = 0;
	std::vector<std::thread> threads;
	threads.reserve(4);
	for (uint32_t i = 0; i < 4; i++) {
		threads.emplace_back([&] {
			for (uint32_t n = 0; n < 20'000; n++) {
				while (!B::lock(&word, n % 9 == 0 ? now_ns() + 5'000 : kNoLimit)) {
				}
				shared++;
				B::unlock(&word);
			}
		});
	}
	for (std::thread& t : threads) {
		t.join();
	}
	CHECK(shared == 80'000 && word == 0);
	CHECK(B::lock(&word));
	CHECK(!B::lock(&word, kPoll));
	std::thread([&] { CHECK(!B::lock(&word, in_ms(1))); }).join();
	B::unlock(&word);
	const uint64_t before = S::calls;
	for (uint32_t n = 0; n < 1'000'000; n++) {
		B::lock(&word);
		B::unlock(&word);
	}
	CHECK_MSG(S::calls == before, "a lock that nobody wants makes system calls");
}

// Old numbers are found out, and a place is not used again at once.
KTEST_CASE(sync, numbers)
{
	using T = Table<S, int>;
	const auto t = std::make_unique<T>();
	std::vector<std::unique_ptr<T::Chunk>> chunks;
	const auto more = [&] { return chunks.emplace_back(new T::Chunk).get(); };
	int object = 0;
	int* freed = nullptr;
	std::vector<int32_t> ids;
	for (uint32_t i = 0; i < 200; i++) {
		ids.push_back(t->add(&object, more));
		CHECK(ids.back() == int32_t(1u << 16 | i));
	}
	CHECK(t->enter(0, freed) == nullptr && t->enter(-3, freed) == nullptr);
	CHECK(t->enter((1 << 16) + 200, freed) == nullptr &&
	      t->enter((1 << 16) + 60000, freed) == nullptr);
	for (const int32_t id : ids) {
		CHECK(t->enter(id, freed) == &object && t->remove(id) && !t->remove(id));
		CHECK(t->leave(id) == &object && t->enter(id, freed) == nullptr && freed == nullptr);
	}
	int32_t id = 0;
	for (uint32_t i = 0; i < 200; i++) {
		id = t->add(&object, more);
		CHECK(id == int32_t(2u << 16 | i));
	}
	CHECK(t->at(0) == (2 << 16) && t->at(200) == -1);
	// The generation comes round, and is never 0.
	const auto one = std::make_unique<Table<S, int, 64, 1>>();
	Table<S, int, 64, 1>::Chunk chunk;
	int32_t first = 0;
	for (uint32_t i = 0; i <= T::kGenerations; i++) {
		id = one->add(&object, [&] { return &chunk; });
		first = i == 0 ? id : first;
		CHECK(id > 0 && one->add(&object, [&] { return &chunk; }) == 0);
		(void)one->enter(id, freed);
		(void)one->remove(id);
		(void)one->leave(id);
	}
	CHECK(id == first);
}
