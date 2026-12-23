// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Add-ons (LLD-10.5 §8 `dlopen`): loaded, used, closed and loaded again, one thread alone and
// then four at once; and one whose thread_local data must fit the threads' static blocks.
#include "addon.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <semaphore>
#include <thread>
#include <vector>

namespace {

std::atomic<int> g_bad, g_loads, g_unloads;

void check(bool ok, const char* what)
{
	if (!ok) {
		g_bad++;
		const char* const why = dlerror();
		std::printf("dlopen: wrong: %s: %s\n", what, why != nullptr ? why : "no error");
	}
}

using Data = int* (*)();

Data data_of(void* addon)
{
	return addon != nullptr ? reinterpret_cast<Data>(dlsym(addon, "addon_data")) : nullptr;
}

bool fresh(const int* d)
{
	int sum = 0;
	for (int i = 0; i < kAddonWords; i++) {
		sum += d[i];
	}
	return d[0] == 1 && d[1] == 2 && d[2] == 3 && sum == 6;
}

void alone()
{
	constexpr int kTimes = 20;
	for (int i = 0; i < kTimes; i++) {
		void* const h = dlopen("libaddon.so", RTLD_NOW);
		const Data data = data_of(h);
		check(data != nullptr, "libaddon.so");
		if (data == nullptr) {
			return;
		}
		check(fresh(data()), "an add-on's data");
		data()[3] = i + 1; // not to be seen by the next
		void* const again = dlopen("libaddon.so", RTLD_NOW | RTLD_NOLOAD);
		check(again == h && dlclose(again) == 0, "the same add-on twice");
		check(dlclose(h) == 0, "dlclose");
	}
	check(g_loads == kTimes && g_unloads == kTimes, "constructors and destructors");
	check(dlopen("libaddon.so", RTLD_NOW | RTLD_NOLOAD) == nullptr, "it is still there");
	(void)dlerror();
}

void together()
{
	constexpr int kThreads = 4, kTimes = 50;
	std::vector<std::thread> all;
	for (int t = 0; t < kThreads; t++) {
		all.emplace_back([] {
			for (int i = 0; i < kTimes; i++) {
				void* const h = dlopen("libaddon.so", RTLD_NOW);
				const Data data = data_of(h);
				if (data == nullptr) {
					check(false, "libaddon.so in a thread");
					return;
				}
				// Another thread may have kept it loaded since this one's last time: then its data
				// is as this thread left it.
				int* const d = data();
				check(d[0] == 1 && d[1] == 2 && d[2] == 3 && d[3] == d[4], "a thread's data");
				d[3]++;
				std::this_thread::yield();
				d[4]++;
				check(data() == d, "its place");
				check(dlclose(h) == 0, "dlclose in a thread");
			}
		});
	}
	for (std::thread& t : all) {
		t.join();
	}
	check(g_loads == g_unloads, "as many constructors as destructors");
}

// A thread that was there before the add-on has its data too.
void static_block()
{
	std::binary_semaphore loaded{0};
	void* h = nullptr;
	std::thread before([&] {
		loaded.acquire();
		const Data data = data_of(h);
		if (data != nullptr) {
			check(fresh(data()), "the static data of a thread that was there before");
			data()[5] = 1;
		}
	});
	h = dlopen("libaddon-static.so", RTLD_NOW);
	check(h != nullptr, "libaddon-static.so");
	loaded.release();
	before.join();
	if (const Data data = data_of(h); data != nullptr) {
		check(fresh(data()), "static data");
		std::thread([&] { check(fresh(data()), "the static data of a new thread"); }).join();
		check(dlclose(h) == 0, "dlclose of it");
	}
}

void refusals()
{
	check(dlopen("libnone.so", RTLD_NOW) == nullptr, "a library that is not there");
	const char* const why = dlerror();
	check(why != nullptr && std::strstr(why, "libnone.so") != nullptr, "dlerror's text");
	check(dlerror() == nullptr, "an error told twice");
	check(dlsym(RTLD_DEFAULT, "no_such_name") == nullptr && dlerror() != nullptr, "dlsym");
	check(dlsym(RTLD_DEFAULT, "printf") == reinterpret_cast<void*>(&std::printf), "RTLD_DEFAULT");
}

} // namespace

extern "C" void addon_event(int change)
{
	(change > 0 ? g_loads : g_unloads)++;
}

int main()
{
	refusals();
	alone();
	together();
	static_block();
	std::printf("dlopen: loads=%s selftest=%s\n", g_loads > 20 ? "enough" : "too few",
	            g_bad == 0 ? "ok" : "FAIL");
	return g_bad != 0;
}
