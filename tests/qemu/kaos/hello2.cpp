// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "hello.hpp"

#include <cstdio>

namespace {

alignas(64) thread_local int t_counter = 200;

struct AtEnd {
	~AtEnd() { std::puts("hello2: destroyed"); }
} g_at_end;

struct Leaving {
	int& n;
	~Leaving() { n++; }
};

} // namespace

void call_through(void (*f)(), int& left)
{
	const Leaving l{left}; // the unwinder runs its destructor
	f();
}

int& counter_two()
{
	return t_counter;
}
