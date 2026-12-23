// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// An add-on of `dlopen`: thread_local data, a constructor and a destructor, and C++'s own
// at-thread-exit destructor. KAOS_ADDON_STATIC makes its data initial-exec: it then lives in the
// surplus of every thread's static block (LLD-10.5 §4.7).
#include "addon.hpp"

#include <cstdlib>

namespace {

#ifdef KAOS_ADDON_STATIC
[[gnu::tls_model("initial-exec")]]
#endif
alignas(32) thread_local int t_data[kAddonWords] = {1, 2, 3};

struct Loaded {
	void* memory = std::malloc(100);
	Loaded() { addon_event(1); }
	~Loaded()
	{
		std::free(memory);
		addon_event(-1);
	}
} g_loaded;

} // namespace

extern "C" int* addon_data()
{
	return g_loaded.memory != nullptr ? t_data : nullptr;
}
