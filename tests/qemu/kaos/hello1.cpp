// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "hello.hpp"

namespace {

thread_local int t_counter = 100;

struct Counts {
	int& n;
	~Counts() { n++; }
};

} // namespace

void throw_one(const std::string& text, int& destroyed)
{
	[[maybe_unused]] const Counts c{destroyed};
	throw Thrown(text);
}

int& counter_one()
{
	return t_counter;
}
