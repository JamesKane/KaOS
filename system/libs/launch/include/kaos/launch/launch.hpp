// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Starting a program in a new team (LLD-03.1 §4.1): the domain, its capabilities, its memory, the
// startup block, the first thread. No libroot and no heap: `init` starts programs before there is
// a loader service, and the tests' launcher is a program without a C library.
#pragma once

#include <kaos/loader/client.hpp>
#include <kaos/startup.hpp>
#include <kaos/startup/chacha20.hpp>

namespace kaos::launch {

// A capability for the new team, beside the fixed slots: it is copied with those rights.
struct Grant {
	const char* name;
	kaos_handle_t handle;
	uint32_t rights;
	uint8_t kind;
};

struct Request {
	const loader::Image* exe = nullptr; // loaded, with its handles; they stay the caller's
	const char* path = nullptr;
	const char* cwd = "/";
	const char* signature = nullptr;
	const char* const* argv = nullptr;
	const char* const* envp = nullptr;
	uint32_t argc = 0, envc = 0;
	uint32_t flags = 0;            // KAOS_STARTUP_*
	uint32_t authorities = 0;      // KAOS_AUTH_*
	kaos_handle_t loader = 0;      // the team's own session: a Badge with GRANT
	kaos_handle_t sched = 0;       // with BIND, INSPECT and GRANT
	kaos_handle_t faults = 0;      // where its faults go; 0: the kernel ends the team
	kaos_handle_t boot_image = 0;  // for KAOS_STARTUP_BOOT
	const Grant* grants = nullptr; // slots from 16 on
	uint32_t grant_count = 0;
};

struct Team {
	kaos_handle_t domain = 0, thread = 0, status = 0; // the launcher's
	kaos_koid_t koid = 0;
};

// Why a team ended before its program ran (§4.3). The text is the team's: not to be trusted.
struct Failure {
	uint32_t error = 0, stage = 0;
	char text[KAOS_STATUS_TEXT_MAX + 1]{};
};

class Launcher
{
  public:
	// `domain` is this team's own; `runtime_loader` stays loaded as long as the launcher is used.
	// `random` seeds every team's own seed and addresses.
	void open(const kaos_support_page* support, kaos_handle_t domain,
	          const loader::Image& runtime_loader, const uint8_t (&random)[32]);

	// A KAOS_* status. On an error nothing is left of the team.
	uint64_t launch(const Request& r, Team& out);
	// After the team ended: true if its program never began, with the reason.
	bool read_failure(const Team& team, Failure& out);
	static void close(Team& team);

	static constexpr uint32_t kGrantsMax = 16;

  private:
	uint64_t build(const Request& r, Team& t);
	uint64_t map_loader(Team& t, uint64_t& base);
	uint64_t map(kaos_handle_t domain, kaos_handle_t memory, uint64_t first, uint64_t pages,
	             uint32_t prot, uint64_t& at);
	uint64_t fresh(kaos_handle_t domain, uint64_t pages, uint32_t flags, uint64_t& at,
	               kaos_handle_t* keep);
	uint64_t hint();

	const kaos_support_page* support_ = nullptr;
	kaos_handle_t domain_ = 0;
	loader::Image loader_;
	ChaCha20 random_;
};

} // namespace kaos::launch
