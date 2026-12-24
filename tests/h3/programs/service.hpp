// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the scenarios of the program `service` share.
#pragma once

#include <kaos/service/service.hpp>
#include <kaos/service/text.hpp>
#include <kstd/str_view.hpp>

namespace scenario {

using kaos::service::kcall;
using kaos::service::self;

// One line of the kernel's log.
class Line : public kaos::service::TextOf<400>
{
  public:
	Line();
	~Line();
	Line(const Line&) = delete;
	Line& operator=(const Line&) = delete;
};

// A scenario ends with the first thing that is wrong, and its team too.
[[noreturn]] void wrong(const char* what, uint32_t line, uint64_t value);
#define NEED(ok, value)                                                                            \
	do {                                                                                           \
		if (!(ok)) {                                                                               \
			scenario::wrong(#ok, __LINE__, static_cast<uint64_t>(value));                          \
		}                                                                                          \
	} while (false)

// What the program's own endpoint answers.
enum : uint64_t { kPing = 10, kEnd = 11, kHang = 12 };

inline kaos_sysret call(kaos_handle_t to, uint64_t tag, uint32_t words = 0, uint32_t caps = 0,
                        uint64_t until = 0)
{
	return kaos_syscall_short(KAOS_SYS_IPC_CALL, to, tag, kaos_meta(words, caps), until, 0);
}
inline uint64_t now()
{
	return kaos::service::now(*self().support);
}
void pause_ms(uint64_t ms);
uint64_t* words(); // of the calling thread's page
kaos_koid_t koid_of(kaos_handle_t h);

// `init`'s LOOKUP: its reply tag. OK: `badge`, and the generation.
uint64_t lookup(kstd::StrView signature, kaos_handle_t& badge, uint64_t& generation);

struct Scenario {
	const char* name;
	void (*run)();
};
extern const Scenario kInitScenarios[], kLaunchScenarios[], kServerScenarios[], kDeviceScenarios[],
    kVirtioScenarios[], kGenericScenarios[], kBlockScenarios[], kNetScenarios[],
    kFileScenarios[]; // up to a null name

} // namespace scenario
