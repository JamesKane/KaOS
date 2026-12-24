// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/structs.h>
#include <kaos/service/service.hpp>

#if defined(__KAOS__)
#include <kaos/tcb.h>
#include <pthread.h>
#include <stdlib.h>
#else
#include <cstdlib>
#endif

namespace kaos::service {

namespace {

constinit Self g_self;

#if !defined(__KAOS__)
// What `tp` points to in a thread of spawn's. The first thread has none.
struct Thread {
	uint64_t* words;
	kaos_handle_t handle;
	void (*body)(uint64_t);
	uint64_t argument;
};
Thread* this_thread()
{
	return reinterpret_cast<Thread*>(kaos_host_thread_pointer());
}
#endif

kaos_handle_t thread_handle()
{
#if defined(__KAOS__)
	return kaos_this_tcb()->thread;
#else
	const Thread* const t = this_thread();
	return t != nullptr ? t->handle : g_self.startup.slot(KAOS_SLOT_THREAD);
#endif
}

// LLD-03.6 §3.1: below 80 is the band that shares its time.
kaos_handle_t context(uint8_t priority)
{
	return kcall(KAOS_SYS_SCHED_CREATE, priority < 80 ? KAOS_SCHED_TIMESHARE : KAOS_SCHED_FIXED,
	             priority)
	    .r1;
}

bool open(const void* block, const kaos_support_page* support)
{
	if (startup_open(block, g_self.startup) != StartupError::Ok) {
		return false;
	}
	g_self.support = support;
	g_self.init = g_self.named("init");
	g_self.control = g_self.named("control");
	g_self.endpoint = g_self.named("service");
	// A driver has the device_manager in place of `init`, a file system's server the vfs.
	return g_self.control != 0 &&
	       (g_self.init != 0 || g_self.named("manager") != 0 || g_self.named("vfs") != 0);
}

} // namespace

const Self& self()
{
	return g_self;
}

Caller me()
{
#if defined(__KAOS__)
	return {.words = static_cast<uint64_t*>(kaos_this_tcb()->msg_page), .support = g_self.support};
#else
	const Thread* const t = this_thread();
	return {.words = t != nullptr ? t->words
	                              : reinterpret_cast<uint64_t*>(g_self.startup.header().msg_page),
	        .support = g_self.support};
#endif
}

bool set_priority(uint8_t priority)
{
	kaos_handle_t c = context(priority);
	const bool ok =
	    c != 0 && kcall(KAOS_SYS_SCHED, KAOS_SCHED_OP_BIND, thread_handle(), c).status == KAOS_OK;
	close(c); // the thread keeps it
	return ok;
}

#if defined(__KAOS__)

namespace {
struct Start {
	void (*body)(uint64_t);
	uint64_t argument;
	uint8_t priority;
};
void* begin(void* start)
{
	const Start s = *static_cast<Start*>(start);
	free(start);
	(void)set_priority(s.priority);
	s.body(s.argument);
	return nullptr;
}
} // namespace

bool spawn(void (*body)(uint64_t), uint64_t argument, uint8_t priority, const char* name)
{
	auto* const s = static_cast<Start*>(malloc(sizeof(Start)));
	if (s == nullptr) {
		return false;
	}
	*s = {.body = body, .argument = argument, .priority = priority};
	pthread_t t{};
	if (pthread_create(&t, nullptr, begin, s) != 0) {
		free(s);
		return false;
	}
	(void)pthread_setname_np(t, name);
	(void)pthread_detach(t);
	return true;
}

#else

namespace {
void begin(uint64_t thread, uint64_t /*a1*/)
{
	auto* const t = reinterpret_cast<Thread*>(thread);
	t->body(t->argument);
	std::free(t); // a call by registers alone is all that is left
	(void)kcall(KAOS_SYS_THREAD_EXIT);
}
} // namespace

bool spawn(void (*body)(uint64_t), uint64_t argument, uint8_t priority, const char* name)
{
	const kaos_handle_t domain = g_self.startup.slot(KAOS_SLOT_DOMAIN);
	auto* const t = static_cast<Thread*>(std::calloc(1, sizeof(Thread))); // its own to free
	kaos_handle_t page = kcall(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER).r1;
	kaos_handle_t c = context(priority);
	const uint64_t words =
	    kcall(KAOS_SYS_VM_MAP, domain, page, 0, 1, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	        .r1;
	if (t == nullptr || words == 0) {
		std::free(t);
		close(page);
		close(c);
		return false;
	}
	t->words = reinterpret_cast<uint64_t*>(words);
	t->body = body;
	t->argument = argument;
	kaos_thread_args a{};
	a.sched = c;
	a.pc = reinterpret_cast<uint64_t>(begin);
	a.tp = a.arg0 = reinterpret_cast<uint64_t>(t);
	a.msg_memory = page;
	for (uint32_t i = 0; i + 1 < sizeof a.name && name[i] != 0; i++) {
		a.name[i] = name[i];
	}
	const kaos_sysret made = kcall(KAOS_SYS_THREAD_CREATE, domain, reinterpret_cast<uint64_t>(&a));
	t->handle = made.r1;
	close(page);
	close(c);
	// NOLINTNEXTLINE(clang-analyzer-unix.Malloc): the thread has it, as an integer
	return made.status == KAOS_OK && kcall(KAOS_SYS_THREAD_START, t->handle).status == KAOS_OK;
}

#endif

kaos_handle_t own_domain()
{
	return g_self.startup.slot(KAOS_SLOT_DOMAIN);
}

void ready()
{
	// It never waits long: `init` calls nobody (LLD-03.2 §4.1).
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, g_self.init, KAOS_INIT_READY, kaos_meta(0, 0), 0,
	                         0);
}

uint32_t lookup(const Caller& me, const char* signature, uint64_t until, kaos_handle_t& badge)
{
	const size_t size = __builtin_strlen(signature);
	const auto words = static_cast<uint32_t>((size + 7) / 8);
	badge = 0;
	if (size == 0 || size > KAOS_INIT_STRING_MAX) {
		return KAOS_INIT_BAD_REQUEST;
	}
	me.words[0] = size;
	me.words[words] = 0;
	__builtin_memcpy(&me.words[1], signature, size);
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, g_self.init, KAOS_INIT_LOOKUP,
	                                         kaos_meta(1 + words, 0), until, 0);
	if (r.status != KAOS_OK) {
		return KAOS_INIT_NOT_READY;
	}
	if (r.r1 != KAOS_INIT_DONE) {
		return static_cast<uint32_t>(r.r1);
	}
	if (kaos_meta_recv_caps(r.r2) != 1) {
		return KAOS_INIT_NOT_READY;
	}
	badge = me.words[kaos_meta_words(r.r2) - 1];
	return KAOS_INIT_DONE;
}

void wait_for_stop(void (*services)())
{
	for (;;) {
		const kaos_sysret r = kcall(KAOS_SYS_SIGNAL_WAIT, g_self.control,
		                            uint32_t{KAOS_CONTROL_STOP} | KAOS_CONTROL_SERVICES);
		if (r.status != KAOS_OK || (r.r1 & KAOS_CONTROL_STOP) != 0) {
			return;
		}
		if (services != nullptr) {
			services();
		}
	}
}

} // namespace kaos::service

#if defined(__KAOS__)
int main()
{
	using namespace kaos::service;
	return open(__kaos_startup(), kaos_this_tcb()->support) ? service_main() : 125;
}
#else
// What runtime_loader leaves to its program, which here it is not: the status page says that the
// team runs (LLD-03.1 §4.3).
extern "C" void kaos_host_main(uint64_t a0, uint64_t a1)
{
	using namespace kaos::service;
	int code = 125;
	if (open(reinterpret_cast<const void*>(a0), reinterpret_cast<const kaos_support_page*>(a1))) {
		if (auto* const s =
		        reinterpret_cast<kaos_status_page*>(self().startup.header().status_page);
		    s != nullptr) {
			__atomic_store_n(&s->state, uint32_t{KAOS_STATE_ENTERED}, __ATOMIC_RELEASE);
		}
		code = service_main();
	}
	(void)kcall(KAOS_SYS_DOMAIN_KILL, self().startup.slot(KAOS_SLOT_DOMAIN),
	            static_cast<uint32_t>(code) & 0xFF);
}
#endif
