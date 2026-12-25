// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "desk.hpp"
#include "launch.hpp"
#include "mimedesk.hpp"
#include "papers.hpp"
#include "shutdown.hpp"

#include <OS.h>
#include <cstdlib>
#include <cstring>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/service.hpp>
#if !defined(__KAOS__)
#include "../../kits/app/transport/kernel.hpp"
#include "kernel_kit.hpp"
#endif

namespace kaos::registrar {

Server* g_server;

namespace {
constexpr uint32_t kDaemon = 3U << KAOS_LOG_FACILITY_SHIFT;
}

Caller me()
{
#if defined(__KAOS__)
	return service::me();
#else
	return {.words = BPrivate::message_words(), .support = service::self().support};
#endif
}

namespace {
struct Start {
	void (*body)(uint64_t);
	uint64_t argument;
};
int32 begin(void* start)
{
	const Start s = *static_cast<Start*>(start);
	delete static_cast<Start*>(start);
	s.body(s.argument);
	return 0;
}
} // namespace

void start_thread(void (*body)(uint64_t), uint64_t argument, int32 priority, const char* name)
{
	const thread_id t = spawn_thread(begin, name, priority, new Start{body, argument});
	if (t < 0 || resume_thread(t) != B_OK) {
		log("registrar: no thread");
		std::abort();
	}
}

void log(const std::string& text)
{
	const kaos_handle_t slot = service::self().startup.slot(KAOS_SLOT_SYSLOG);
	log::Writer(slot).write(me(), kDaemon | 5, {text.data(), text.size()});
#ifdef KAOS_REGISTRAR_TEST_ORDERS
	const std::string line = "registrar: " + text + "\n"; // where a test sees it
	(void)kcall(KAOS_SYS_LOG_WRITE, reinterpret_cast<uint64_t>(line.data()), line.size());
#endif
}

bool Server::open()
{
	const Caller c = me();
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
	                                         KAOS_INIT_PROBE, kaos_meta(0, 0), 0, 0);
	if (service::self().endpoint == 0 || r.status != KAOS_OK || r.r1 != KAOS_INIT_DONE) {
		return false;
	}
	safe = c.words[1] == KAOS_INIT_PROFILE_SAFE;
	std::memcpy(boot, &c.words[2], sizeof boot);
	desk = new RosterDesk(*this);
	shutdown = new Shutdown(*this);
	if (files.open(service::self().startup.slot(KAOS_SLOT_VFS))) {
		mime = new MimeDesk(*this); // for good, as its threads are
		mime->open();
		papers = new Papers(*this);
		papers->open();
		auto* const l = new Launches(*this); // so is this
		if (l->open()) {
			launches = l;
			l->take_over();
		}
	}
	return desk->Run() >= 0;
}

} // namespace kaos::registrar

int kaos::service::service_main()
{
	using registrar::g_server;
#if !defined(__KAOS__)
	kernel_kit_begin(reinterpret_cast<uint64>(me().words), self().startup.slot(KAOS_SLOT_DOMAIN),
	                 self().support);
#endif
	g_server = new registrar::Server;
	if (!g_server->open()) {
		return 1;
	}
	g_server->run();
	g_server->shutdown->run();
	if (g_server->mime != nullptr) {
		g_server->mime->run();
		g_server->papers->run();
	}
	if (g_server->launches != nullptr) {
		g_server->launches->run();
		g_server->launches->start_services();
	}
	ready();
	wait_for_stop([] { g_server->services_changed(); });
	return 0;
}
