// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The service table (LLD-03.2 §3.1): its text, read and checked whole. `init` and mkimage use it,
// and the registrar's table of the volume goes through it. No libroot and no heap.
#pragma once

#include <cstdint>
#include <kstd/str_view.hpp>

namespace kaos::servicetable {

inline constexpr uint32_t kServicesMax = 48;
inline constexpr uint32_t kTableMax = 64 * 1024;
inline constexpr uint32_t kArgsMax = 8;
inline constexpr uint32_t kReadyDefault = 10, kStopDefault = 10; // seconds
inline constexpr uint32_t kSecondsMax = 3600;
inline constexpr uint32_t kNameMax = 31;    // a thread's name holds it
inline constexpr uint32_t kStringMax = 224; // image and signature: they go by message

enum class Origin : uint8_t { Boot, Volume };
enum class Policy : uint8_t { Critical, Restart, Once };
enum class Endpoint : uint8_t { New, Keep, None };
enum class Faults : uint8_t { DebugServer, Init };
enum class Profile : uint8_t { Normal = 1, Safe = 2, Both = 3 };

enum Authority : uint32_t {
	kLog = 1 << 0,
	kHardware = 1 << 1,
	kMintExec = 1 << 2,
	kRealtime = 1 << 3,
	kFixedHigh = 1 << 4, // LLD-03.6 §4.1
};
enum Grant : uint32_t {
	kLogRing = 1 << 0,
	kBootfs = 1 << 1,
	kDevicetree = 1 << 2,
	kPlatformReport = 1 << 3,
	kPressure = 1 << 4,
	kDomainFactory = 1 << 5,
};
inline constexpr uint32_t kGrantCount = 6;
const char* grant_name(uint32_t bit); // the bit's number

struct Amount {
	uint64_t value = 0; // bytes, or hundredths of the RAM; 0: not given
	bool percent = false;
};

// The views are into the text, which must stay.
struct Entry {
	kstd::StrView name, image, signature;
	kstd::StrView args[kArgsMax];
	uint64_t needs = 0, uses = 0; // a bit for each entry of the table
	uint32_t authority = 0, may_give = 0, grants = 0;
	uint32_t ready = kReadyDefault, stop = kStopDefault;
	Amount reserve, limit;
	uint32_t objects = 0;
	uint32_t line = 0;
	uint8_t arg_count = 0;
	Origin origin = Origin::Boot;
	Policy policy = Policy::Restart;
	Endpoint endpoint = Endpoint::New;
	Faults faults = Faults::DebugServer;
	Profile profile = Profile::Both;
};

struct Error {
	uint32_t line = 0;
	const char* text = nullptr;
};

// Reads `text` into out[count...], behind the entries that are there: a volume's services may need
// the boot image's. All of it or nothing: on an error `count` is as before.
bool parse(kstd::StrView text, Origin origin, Entry (&out)[kServicesMax], uint32_t& count,
           Error& error);

} // namespace kaos::servicetable
