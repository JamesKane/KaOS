// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The panic record (LLD-02.7 §3.3, §4.8): one page that a warm reset leaves in memory, for the next
// boot to print. What a page holds after a power-up is anything at all, so `check` believes nothing
// before the checksum.
#pragma once

#include <cstddef>
#include <cstdint>

namespace kaos::core::debug {

enum class PanicReason : std::uint32_t {
	KernelTrap = 1,
	KstackOverflow = 2,
	Assert = 3,
	NoMemory = 4,
	Boot = 5,
	Invariant = 6,
	UserRequest = 7,
	InitEnded = 8,
};
constexpr const char* panic_reason_name(PanicReason r)
{
	switch (r) {
	case PanicReason::KernelTrap:
		return "KERNEL_TRAP";
	case PanicReason::KstackOverflow:
		return "KSTACK_OVERFLOW";
	case PanicReason::Assert:
		return "ASSERT";
	case PanicReason::NoMemory:
		return "NO_MEMORY";
	case PanicReason::Boot:
		return "BOOT";
	case PanicReason::Invariant:
		return "INVARIANT";
	case PanicReason::UserRequest:
		return "USER_REQUEST";
	case PanicReason::InitEnded:
		return "INIT_ENDED";
	}
	return "?";
}

inline constexpr std::uint64_t kPanicMagic = 0x434E'4150'534F'414B; // "KAOSPANC"
inline constexpr std::uint32_t kPanicVersion = 1, kPanicText = 4032;

struct PanicTrap {
	std::uint64_t pc = 0, scause = 0, stval = 0;
};

// A page of memory: never made by a constructor.
// NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init)
struct PanicRecord {
	std::uint64_t magic;
	std::uint32_t version;
	std::uint32_t length; // bytes of `text` used
	std::uint64_t checksum;
	std::uint64_t time_ns;
	std::uint32_t core;
	std::uint32_t reason;
	PanicTrap trap;
	char text[kPanicText];
};
static_assert(sizeof(PanicRecord) == 4096 && offsetof(PanicRecord, checksum) == 16 &&
              offsetof(PanicRecord, time_ns) == 24 && offsetof(PanicRecord, trap) == 40 &&
              offsetof(PanicRecord, text) == 64);

// FNV-1a 64 over the page from offset 24 to the end of the text used, which must be in the page.
inline std::uint64_t panic_checksum(const PanicRecord& r)
{
	const auto* p = reinterpret_cast<const unsigned char*>(&r);
	std::uint64_t h = 0xcbf2'9ce4'8422'2325;
	for (std::size_t i = offsetof(PanicRecord, time_ns), n = offsetof(PanicRecord, text) + r.length;
	     i < n; i++) {
		h = (h ^ p[i]) * 0x0000'0100'0000'01b3;
	}
	return h;
}

// Everything but the text, which is there already.
inline void panic_seal(PanicRecord& r, PanicReason reason, std::uint32_t core, std::uint64_t now,
                       const PanicTrap& trap, std::uint32_t length)
{
	r.magic = kPanicMagic;
	r.version = kPanicVersion;
	r.length = length;
	r.time_ns = now;
	r.core = core;
	r.reason = std::uint32_t(reason);
	r.trap = trap;
	r.checksum = panic_checksum(r);
}

enum class Found : std::uint8_t { None, Good, Corrupt };
inline Found panic_check(const PanicRecord& r)
{
	if (r.magic != kPanicMagic) {
		return Found::None;
	}
	return r.version == kPanicVersion && r.length <= kPanicText && r.checksum == panic_checksum(r)
	           ? Found::Good
			   : Found::Corrupt;
}

} // namespace kaos::core::debug
