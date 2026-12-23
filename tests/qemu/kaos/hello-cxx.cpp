// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The first C++ program (LLD-10.5 §8 `hello`): exceptions across two shared libraries,
// thread_local in three modules from several threads, and the parts of libc++ that lean on libroot.
#include "hello.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace {

int g_bad;

void check(bool ok, const char* what)
{
	if (!ok) {
		g_bad++;
		std::printf("hello-cxx: wrong: %s\n", what);
	}
}

thread_local int t_counter = 300;
int g_ended;
std::mutex g_mutex;

struct ThreadEnd {
	int value = 7;
	~ThreadEnd()
	{
		const std::lock_guard lock(g_mutex);
		g_ended += value;
	}
};
thread_local ThreadEnd t_end;

void exceptions()
{
	static int destroyed;
	int left = 0;
	std::string caught;
	try {
		call_through([] { throw_one("across two libraries", destroyed); }, left);
	} catch (const std::runtime_error& e) {
		caught = e.what();
		check(dynamic_cast<const Thrown*>(&e) != nullptr, "the exception's type");
	}
	check(caught == "across two libraries" && destroyed == 1 && left == 1, "an exception");
	bool refused = false;
	try {
		(void)std::stoi("no number");
	} catch (const std::invalid_argument&) {
		refused = true;
	}
	check(refused, "stoi");
}

void threads()
{
	constexpr int kThreads = 4, kRounds = 1000;
	std::vector<std::thread> all;
	std::condition_variable go;
	bool ready = false;
	int wrong = 0;
	for (int i = 0; i < kThreads; i++) {
		all.emplace_back([&, i] {
			{
				std::unique_lock lock(g_mutex);
				go.wait(lock, [&] { return ready; });
			}
			const bool fresh = t_counter == 300 && counter_one() == 100 && counter_two() == 200;
			for (int n = 0; n < kRounds; n++) {
				t_counter += i;
				counter_one() += i;
				counter_two() += i;
			}
			const std::string text(static_cast<size_t>(i) * 100, 'a');
			const std::lock_guard lock(g_mutex);
			t_end.value = 7;
			if (!fresh || text.size() != static_cast<size_t>(i) * 100 ||
			    t_counter != 300 + i * kRounds || counter_one() != 100 + i * kRounds ||
			    counter_two() != 200 + i * kRounds) {
				wrong++;
			}
		});
	}
	{
		const std::lock_guard lock(g_mutex);
		ready = true;
	}
	go.notify_all();
	for (std::thread& t : all) {
		t.join();
	}
	check(wrong == 0, "a thread's variables");
	check(t_counter == 300 && counter_one() == 100 && counter_two() == 200,
	      "the first thread's variables");
	check(g_ended == 7 * kThreads, "the threads' destructors");
}

void library()
{
	std::map<std::string, int> m{{"b", 2}, {"a", 1}};
	std::ostringstream s;
	for (const auto& [k, v] : m) {
		s << k << '=' << v << ' ';
	}
	s << 1.5 << ' ' << std::hex << 255;
	check(s.str() == "a=1 b=2 1.5 ff", "a stream");
	const auto t0 = std::chrono::steady_clock::now();
	std::this_thread::sleep_for(std::chrono::milliseconds(5));
	check(std::chrono::steady_clock::now() - t0 >= std::chrono::milliseconds(5), "a sleep");
}

} // namespace

int main()
{
	exceptions();
	threads();
	library();
	std::cout << "hello-cxx: selftest=" << (g_bad == 0 ? "ok" : "FAIL") << '\n' << std::flush;
	return g_bad;
}
