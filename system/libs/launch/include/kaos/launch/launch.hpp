// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Starting a program in a new team (LLD-03.1 §4.1): the executable's image, the domain, its
// sessions and capabilities, its memory, the startup block, the first thread. No libroot and no
// heap: `init` starts programs before there is a loader service. Any thread may use a Launcher.
#pragma once

#include <kaos/caller.hpp>
#include <kaos/debugclient/protocol.h>
#include <kaos/loader/client.hpp>
#include <kaos/logclient/protocol.h>
#include <kaos/service/lock.hpp>
#include <kaos/startup.hpp>
#include <kaos/startup/chacha20.hpp>

namespace kaos::launch {

// A capability for the new team, beside the fixed slots: it is copied with those rights.
struct Grant {
	const char* name = nullptr;
	kaos_handle_t handle = 0;
	uint32_t rights = 0;
	uint8_t kind = 0;
	uint64_t aux = 0;
};

// One line of the new team's namespace (§3.4), in any order.
struct MountSpec {
	const char* path;        // without a final slash
	kaos_handle_t directory; // an exported one: a Badge
	uint32_t rights;         // as they were exported
	uint16_t flags;          // KAOS_MOUNT_*
	uint64_t volume;
};

// One descriptor of the new team (§3.5), in ascending order of `fd`.
struct DescriptorSpec {
	static constexpr uint32_t kHandlesMax = 10; // a terminal's (LLD-10.4 §3.5)
	uint32_t fd = 0;
	uint16_t kind = 0;   // KAOS_FD_*
	uint32_t record = 0; // equal numbers: one open-file record, whose handles the first one gives
	uint64_t offset = 0;
	uint32_t status_flags = 0;
	uint32_t handle_count = 0;
	Grant handles[kHandlesMax]{}; // their names are not read
};

// Another team's server: the badge that the new team gets, or this team's own, on which a session
// is opened for it.
struct Server {
	kaos_handle_t badge = 0; // 0: the new team has none
	bool ready = false;      // it is the new team's; it stays the caller's to close
	uint32_t flags = 0;      // of the session: KAOS_LOG_*, KAOS_DEBUG_*
};

// Step 3: an empty child of this team, or of `init` through its factory. A KAOS_* status. The
// handle has every right of a new domain's.
struct DomainMaker {
	uint64_t (*make)(void* context, uint32_t authorities, kaos_handle_t& domain,
	                 kaos_koid_t& koid) = nullptr; // null: domain_create
	void* context = nullptr;
};

struct Request {
	const char* boot_name = nullptr; // the executable: a file of the boot image,
	kaos_handle_t exe_file = 0;      // or an exported one of that volume
	uint64_t exe_volume = 0;
	uint32_t load_flags = 0; // KAOS_LOAD_*

	const char* path = nullptr;
	const char* cwd = "/";
	const char* signature = nullptr;
	const char* name = nullptr; // for the log and the crash report; null: the path's last part
	const char* const* argv = nullptr;
	const char* const* envp = nullptr;
	uint32_t argc = 0, envc = 0;
	uint32_t flags = 0;       // KAOS_STARTUP_*
	uint32_t authorities = 0; // KAOS_AUTH_*
	uint32_t umask = 022, launch_flags = 0;
	int64_t process_group = 0;
	uint64_t signal_mask = 0, signal_ignore = 0;

	Server loader;                // required
	Server syslog, debug;         // they get 2 s; then the team starts without
	Server vfs;                   // ready only: its session is made with the mounts (LLD-06.2)
	kaos_handle_t registrar = 0;  // a badge for the team, with CALL and GRANT
	kaos_handle_t lookup = 0;     // the same
	kaos_handle_t sched = 0;      // with BIND, INSPECT and GRANT: the team's own
	kaos_handle_t boot_image = 0; // for KAOS_STARTUP_BOOT
	DomainMaker domains;
	// The slots are counted before `domains` is asked: it may fill a row in, and add none.
	const Grant* grants = nullptr; // slots from 16 on
	const MountSpec* mounts = nullptr;
	const DescriptorSpec* descriptors = nullptr;
	uint32_t grant_count = 0, mount_count = 0, descriptor_count = 0;
};

// The executable, loaded: policy may look at it before start().
class Prepared
{
  public:
	Prepared() = default;
	~Prepared() { drop(); }
	Prepared(const Prepared&) = delete;
	Prepared& operator=(const Prepared&) = delete;

	const loader::Image& image() const { return image_; }
	// An image that came another way, as `init`'s do: the handles are taken, nothing is released.
	void take(const loader::Image& image);
	// Closes the handles, and tells the loader.
	void drop();

  private:
	friend class Launcher;
	loader::Image image_;
	kaos_handle_t loader_ = 0; // which has us as a user of it
	Caller me_;                // the thread that prepared it, and must end it
};

struct Team {
	kaos_handle_t domain = 0, thread = 0, status = 0; // the launcher's
	kaos_koid_t koid = 0;
	bool no_log = false, no_debug = false; // a server that was asked for did not answer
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

	// Step 1. A KAOS_LOADER_* error, with its detail.
	static uint32_t prepare(const Request& r, const Caller& me, Prepared& out,
	                        loader::ErrorDetail& detail);
	// Steps 3 to 11. A KAOS_* status; on an error nothing is left of the team. REVOKED: the loader
	// has started again, and the caller looks it up and begins with prepare().
	uint64_t start(const Request& r, const Caller& me, Prepared& exe, Team& out);
	// After the team ended: true if its program never began, with the reason.
	bool read_failure(const Team& team, Failure& out);
	static void close(Team& team);

	static constexpr uint64_t kSessionWait = 2'000'000'000;

  private:
	struct Tables;
	uint64_t build(const Request& r, const Caller& me, const loader::Image& exe, Team& t,
	               Tables& tables);
	uint64_t open_sessions(const Request& r, const Caller& me, const loader::Image& exe, Team& t,
	                       kaos_handle_t (&sessions)[3]);
	uint64_t map_loader(Team& t, uint64_t& base);
	uint64_t map(kaos_handle_t domain, kaos_handle_t memory, uint64_t first, uint64_t pages,
	             uint32_t prot, uint64_t& at);
	uint64_t fresh(kaos_handle_t domain, uint64_t pages, uint32_t flags, uint64_t& at,
	               kaos_handle_t* keep);
	uint64_t word();
	uint64_t hint();

	const kaos_support_page* support_ = nullptr;
	kaos_handle_t domain_ = 0;
	loader::Image loader_;
	service::Lock lock_; // guards the generator
	ChaCha20 random_;
};

} // namespace kaos::launch
