// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// ktest (LLD-12.6 §3.3, §4.7): the test framework shared by the kernel, P1 programs and host
// executables. Regime K: no allocation, no dynamic initialisation. A case registers itself by
// placing a descriptor in a section the runner walks; the hosted runner (lib/ktest/hosted) and
// the kernel's self-test runner print the KTEST lines of §3.4.
#pragma once

#include <cstdint>

namespace kaos::ktest {

class Context;

struct Case {               // 32 bytes, 8-aligned
	const char* suite;      // +0
	const char* name;       // +8
	void (*fn)(Context&);   // +16
	std::uint32_t flags;    // +24  bit 0 release, bit 1 slow
	std::uint32_t reserved; // +28
};
static_assert(sizeof(Case) == 32);

inline constexpr std::uint32_t RELEASE = 1u << 0;
inline constexpr std::uint32_t SLOW = 1u << 1;

// What a case sees: failures are recorded here. The runner owns the output.
class Context
{
  public:
	// Records a failure (the first one is printed in the FAIL line; the rest are counted).
	void fail(const char* file, int line, const char* text)
	{
		if (failures_++ == 0) {
			file_ = file;
			line_ = line;
			text_ = text;
		}
	}
	bool failed() const { return failures_ != 0; }
	std::uint32_t failures() const { return failures_; }
	const char* file() const { return file_; }
	int line() const { return line_; }
	const char* text() const { return text_; }
	void skip(const char* reason) { skip_ = reason; }
	const char* skipped() const { return skip_; }

	// Optional per-run seed (hosted: --seed).
	std::uint64_t seed = 0;

  private:
	std::uint32_t failures_ = 0;
	const char* file_ = nullptr;
	int line_ = 0;
	const char* text_ = nullptr;
	const char* skip_ = nullptr;
};

} // namespace kaos::ktest

// The section: `.kaos_ktest` in the kernel (its linker script names the bounds), `kaos_ktest`
// on hosted builds so the linker provides __start_kaos_ktest / __stop_kaos_ktest.
#if defined(KAOS_KERNEL)
#define KAOS_KTEST_SECTION ".kaos_ktest"
#else
#define KAOS_KTEST_SECTION "kaos_ktest"
#endif

#define KAOS_KTEST_CASE_FLAGS(suite, name, flags)                                                  \
	static void ktest_##suite##_##name(::kaos::ktest::Context&);                                   \
	[[gnu::used, gnu::retain,                                                                      \
	  gnu::section(                                                                                \
	      KAOS_KTEST_SECTION)]] constinit const ::kaos::ktest::Case ktest_case_##suite##_##name{   \
	    #suite, #name, &ktest_##suite##_##name, (flags), 0};                                       \
	static void ktest_##suite##_##name([[maybe_unused]] ::kaos::ktest::Context& kt_)

#define KTEST_CASE(suite, name) KAOS_KTEST_CASE_FLAGS(suite, name, 0)

// CHECK records a failure and continues; REQUIRE records it and leaves the case.
#define CHECK(expr)                                                                                \
	do {                                                                                           \
		if (!(expr))                                                                               \
			kt_.fail(__FILE__, __LINE__, #expr);                                                   \
	} while (0)
#define REQUIRE(expr)                                                                              \
	do {                                                                                           \
		if (!(expr)) {                                                                             \
			kt_.fail(__FILE__, __LINE__, #expr);                                                   \
			return;                                                                                \
		}                                                                                          \
	} while (0)
// The same with a message of the case's own (a string that outlives the case).
#define CHECK_MSG(expr, msg)                                                                       \
	do {                                                                                           \
		if (!(expr))                                                                               \
			kt_.fail(__FILE__, __LINE__, (msg));                                                   \
	} while (0)
