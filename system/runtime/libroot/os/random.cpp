// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The team's random numbers (LLD-10.1 §4.10): one generator, keyed from the startup block.
#include "root.hpp"

#include <kaos/startup/chacha20.hpp>
#include <stdlib.h>
#include <sys/random.h>
#include <unistd.h>

using namespace kaos::root;

namespace {

constexpr size_t kEntropyMax = 256; // getentropy's, by POSIX

constinit Lock g_lock;
constinit kaos::ChaCha20 g_generator;

} // namespace

void kaos::root::random_start()
{
	uint8_t key[ChaCha20::kKey];
	startup_key(g_team.startup.header().random, RandomUse::Entropy, key);
	g_generator.seed(key);
	__builtin_memset(key, 0, sizeof key);
	__asm__ volatile("" : : "r"(key) : "memory"); // or the compiler would leave that out
}

extern "C" {

void kaos_root_random(void* out, size_t size)
{
	const Hold l(g_lock);
	g_generator.fill(static_cast<uint8_t*>(out), size);
}

int getentropy(void* out, size_t size) noexcept
{
	if (size > kEntropyMax) {
		return fail(EINVAL);
	}
	kaos_root_random(out, size);
	return 0;
}

ssize_t getrandom(void* out, size_t size, unsigned int flags) noexcept
{
	if ((flags & ~unsigned{GRND_NONBLOCK | GRND_RANDOM | GRND_INSECURE}) != 0) {
		return fail(EINVAL);
	}
	kaos_root_random(out, size);
	return static_cast<ssize_t>(size);
}

void arc4random_buf(void* out, size_t size) noexcept
{
	kaos_root_random(out, size);
}

uint32_t arc4random(void) noexcept
{
	uint32_t v = 0;
	kaos_root_random(&v, sizeof v);
	return v;
}

// Each answer below `bound` as likely as the others: the first 2^32 mod `bound` numbers are not
// used.
uint32_t arc4random_uniform(uint32_t bound) noexcept
{
	if (bound < 2) {
		return 0;
	}
	const uint32_t least = -bound % bound;
	uint32_t v = arc4random();
	while (v < least) {
		v = arc4random();
	}
	return v % bound;
}

} // extern "C"
