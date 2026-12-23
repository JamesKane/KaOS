// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What hello-cxx has from each of its two libraries.
#pragma once

#include <stdexcept>
#include <string>

struct Thrown : std::runtime_error {
	using std::runtime_error::runtime_error;
};

// libhello1.so: throws, from a function that has something to destroy first.
[[noreturn]] void throw_one(const std::string& text, int& destroyed);
int& counter_one();

// libhello2.so: calls `f` through a frame of its own, which counts in `left` when it goes.
void call_through(void (*f)(), int& left);
int& counter_two();
