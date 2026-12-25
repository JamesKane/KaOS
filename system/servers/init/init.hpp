// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init` (LLD-03.2): what its two threads share. It has no libroot and no heap, so everything here
// has its size from the start; one lock guards it. It is held over kernel calls, none of which
// waits for another team, and never over a launch. `init` calls nobody.
#pragma once

#include "extend.hpp"
#include "factory.hpp"
#include "supervisor.hpp"

#include <kaos/abi/start.h>
#include <kaos/launch/launch.hpp>
#include <kaos/loader/boot.hpp>
#include <kaos/service/call.hpp>
#include <kaos/service/text.hpp>

namespace kaos::init {

using service::Hold;
using service::kcall;

inline constexpr uint32_t kNone = ~uint32_t{0};
inline constexpr uint64_t kKilled = KAOS_EXIT_SIGNALED + KAOS_CRASH_KILL;

// One line of the kernel's log.
class Line : public service::TextOf<400>
{
  public:
	Line() { *this << "init: "; }
	~Line()
	{
		cut(399);
		put('\n');
		(void)kcall(KAOS_SYS_LOG_WRITE, reinterpret_cast<uint64_t>(data()), size());
	}
	Line(const Line&) = delete;
	Line& operator=(const Line&) = delete;
};

struct Kernel {
	static bool info(kaos_handle_t domain, kaos_domain_info& out)
	{
		return kcall(KAOS_SYS_DOMAIN_INFO, domain, reinterpret_cast<uint64_t>(&out)).status ==
		       KAOS_OK;
	}
	static void kill(kaos_handle_t domain, uint64_t code)
	{
		(void)kcall(KAOS_SYS_DOMAIN_KILL, domain, code);
	}
	static void close(kaos_handle_t h) { service::close(h); }
};

// Beside the Supervisor's state of a service.
struct Service {
	kaos_handle_t endpoint = 0; // with MANAGE; a kept one also with REPLY
	kaos_handle_t control = 0;  // its Signal
	launch::Team team;          // while it runs, and until its end is told
	uint32_t ready_start = 0;   // the start that READY was for
	bool kept = false, stand_in = false;

	// Of the volume (§4.5), which the registrar launches. Each number is an attempt; 0: none.
	uint32_t queued = 0;                                 // nobody has taken it yet
	uint32_t taken = 0;                                  // the registrar may still launch it
	uint32_t told_taken = 0, told_made = 0, told_no = 0; // for the supervisor
};

class Init
{
  public:
	[[noreturn]] void run(const kaos_start_info* start, const kaos_support_page* support);
	[[noreturn]] void serve(); // the server thread
	kaos_handle_t own_domain() const { return start_->domain; }

	// The Supervisor's Host.
	uint64_t now() const { return service::now(*support_); }
	bool start(uint32_t i);
	void raise(uint32_t i, uint32_t bits);
	bool give_up(uint32_t i);
	void forget_volume();
	void kill(uint32_t i);
	bool cleared();
	void note(uint32_t i, Note note, uint64_t value);
	void over(Over how, uint32_t i);

  private:
	struct Text {
		uint64_t at = 0, pages = 0;
	};
	struct Ask; // a request at the server thread, with its answer
	struct Launch;

	void set_up();
	void read_command_line();
	void open_reset();
	void make_server_thread();
	[[noreturn]] void supervise();
	void ended(uint32_t i);
	void close_team(uint32_t i);

	// §4.5: the registrar's half of a start, and another table.
	void look_at_starts(uint32_t i);
	void begin_extension();
	void end_extension();
	bool renew(uint32_t i);
	void raise_start();
	void watch_team(uint32_t i);
	void clear_slot(uint32_t i);

	void unmap(Text& text);

	bool new_endpoint(uint32_t i);
	uint32_t find(const char* name) const;
	bool needs(uint32_t i, uint32_t other) const
	{
		return other != kNone && (table_[i].needs >> other & 1) != 0;
	}
	kaos_handle_t mint(kaos_handle_t endpoint, uint64_t value);
	kaos_handle_t mint_own(uint32_t kind, uint64_t holder);

	// The protocols (server.cpp).
	void operation(Ask& ask, uint32_t who);
	void lookup(Ask& ask, uint32_t who);
	void create_domain(Ask& ask, uint32_t who, kaos_koid_t tool);
	void claim_domain(Ask& ask, uint32_t who);
	void list_domains(Ask& ask, uint32_t who);
	void service_words(Ask& ask, bool domain);
	void extend(Ask& ask);
	void take_start(Ask& ask);
	void start_failed(Ask& ask);
	void create_service(Ask& ask);
	void loader_request(Ask& ask);
	void faults_request(Ask& ask, uint32_t number);
	void stand_in(uint32_t i);
	void stand_in_session(Ask& ask, uint32_t i);

	// A fault (faults.cpp): a few lines in the log; the team's exit code.
	uint64_t report(kaos_handle_t domain, kstd::StrView name, kaos_koid_t koid,
	                const uint64_t* words);
	void answer_fault(uint64_t token, uint64_t* words, uint32_t service, Record* record,
	                  kaos_koid_t koid);

	const kaos_start_info* start_ = nullptr;
	const kaos_support_page* support_ = nullptr;
	Entry table_[kServicesMax]; // each member has its own first value
	uint32_t count_ = 0, boot_count_ = 0;
	uint32_t loader_ = kNone, syslog_ = kNone, vfs_ = kNone, debug_ = kNone, registrar_ = kNone;
	uint64_t boot_id_[2]{};
	bool safe_ = false, panic_reset_ = false, reset_ = false;
	bool off_is_reset_ = false; // kaos.off=reset (§4.8)
	bool can_reset_ = false, can_turn_off_ = false;
	kaos_handle_t trap_ = 0;

	kaos_handle_t endpoint_ = 0; // `init`'s own
	uint64_t server_words_ = 0;  // the server thread's message page
	kaos_handle_t wait_set_ = 0;
	kaos_handle_t posted_ = 0; // raised by the server thread for the supervisor
	uint32_t shutdown_ = 0;    // atomic: 1 + the word of SHUTDOWN

	Supervisor<Init> supervisor_{*this};
	loader::BootImages images_;
	launch::Launcher launcher_;

	service::Lock lock_; // everything below
	Service services_[kServicesMax]{};
	Kernel kernel_;
	Factory<Kernel> factory_{kernel_};
	uint32_t next_number_ = kServicesMax; // of a fault badge; below: a service's index

	// The volume's table: its text is mapped as long as entries look into it.
	enum class Extending : uint8_t { No, Asked, Retiring };
	Extending extending_ = Extending::No;
	Entry next_[kServicesMax];
	uint32_t next_count_ = 0;
	Text text_, next_text_;
	Extension extension_; // the supervisor's
};

uint32_t authorities_of(uint32_t table); // KAOS_AUTH_* of servicetable's
[[noreturn]] void init_main(const kaos_start_info* start, const kaos_support_page* support);
void set_stack_guard(uint64_t value);

} // namespace kaos::init
