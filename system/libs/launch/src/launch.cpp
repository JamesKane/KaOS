// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/calls.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <kaos/abi/version.h>
#include <kaos/launch/launch.hpp>

namespace kaos::launch {

namespace {

constexpr uint64_t kPage = KAOS_PAGE_SIZE;
constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;
constexpr uint32_t kGuardPages = KAOS_FIRST_STACK_GUARD / kPage;
constexpr uint32_t kStackPages = KAOS_FIRST_STACK_SIZE / kPage;
constexpr uint32_t kSlotsMax = KAOS_STARTUP_SLOTS_FIXED + Launcher::kGrantsMax;

// §3.3's rights.
constexpr uint32_t kDomainRights =
    uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_KILL;
constexpr uint32_t kThreadRights =
    uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_DEBUG | KAOS_RIGHT_DESTROY;
constexpr uint32_t kSchedRights = uint32_t{KAOS_RIGHT_BIND} | KAOS_RIGHT_INSPECT;
constexpr uint32_t kTextRights = uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_EXEC;

kaos_sysret kcall(uint64_t number, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0,
                  uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0)
{
	return kaos_syscall(number, a0, a1, a2, a3, a4, a5);
}

void close_handle(kaos_handle_t& h)
{
	if (h != 0) {
		(void)kcall(KAOS_SYS_CAP_CLOSE, h);
		h = 0;
	}
}

uint64_t pages_of(uint64_t bytes)
{
	return (bytes + kPage - 1) / kPage;
}

} // namespace

void Launcher::open(const kaos_support_page* support, kaos_handle_t domain,
                    const loader::Image& runtime_loader, const uint8_t (&random)[32])
{
	support_ = support;
	domain_ = domain;
	loader_ = runtime_loader;
	uint8_t key[32];
	startup_key(random, RandomUse::Launches, key);
	random_.seed(key);
}

// §4.2.
uint64_t Launcher::hint()
{
	const uint64_t half = support_->user_va_end / 2, most = uint64_t{64} << 30;
	const uint64_t end = half < most ? half : most;
	return support_->user_va_min + random_.word() % ((end - support_->user_va_min) / kPage) * kPage;
}

// `at` is an address, or 0 for one that the generator picks; then where it is.
uint64_t Launcher::map(kaos_handle_t domain, kaos_handle_t memory, uint64_t first, uint64_t pages,
                       uint32_t prot, uint64_t& at)
{
	const uint64_t want = at != 0 ? at : hint();
	const kaos_sysret r = kcall(KAOS_SYS_VM_MAP, domain, memory, first, pages, want,
	                            prot | (at != 0 ? uint64_t{KAOS_MAP_FIXED} : 0));
	at = r.r1;
	return r.status;
}

uint64_t Launcher::fresh(kaos_handle_t domain, uint64_t pages, uint32_t flags, uint64_t& at,
                         kaos_handle_t* keep)
{
	const kaos_sysret m = kcall(KAOS_SYS_MEM_CREATE, pages, flags);
	if (m.status != KAOS_OK) {
		return m.status;
	}
	kaos_handle_t memory = m.r1;
	const uint64_t status = map(domain, memory, 0, pages, kReadWrite, at);
	if (keep != nullptr) {
		*keep = memory;
	} else {
		close_handle(memory); // the mapping keeps it
	}
	return status;
}

// Step 7. The team's space is empty but for what this launcher put there, so a range that was free
// a moment ago still is.
uint64_t Launcher::map_loader(Team& t, uint64_t& base)
{
	const kaos_image_segment& last = loader_.segments[loader_.segment_count - 1];
	const uint64_t all = pages_of(last.vaddr + last.memsz);
	uint64_t status = fresh(t.domain, all, 0, base, nullptr); // the range, whole
	if (status == KAOS_OK) {
		status = kcall(KAOS_SYS_VM_UNMAP, t.domain, base, all).status;
	}
	for (uint32_t i = 0; i < loader_.segment_count && status == KAOS_OK; i++) {
		const kaos_image_segment& s = loader_.segments[i];
		const uint64_t in_page = s.vaddr % kPage, pages = pages_of(in_page + s.memsz);
		uint64_t at = base + s.vaddr - in_page;
		if ((s.prot & KAOS_PROT_WRITE) == 0) {
			status = map(t.domain, s.memory == 0 ? loader_.text : loader_.image, s.page, pages,
			             s.prot, at);
			continue;
		}
		kaos_handle_t copy = 0;
		uint64_t mine = 0, file = 0;
		status = fresh(t.domain, pages, 0, at, &copy);
		if (status == KAOS_OK) {
			status = map(domain_, copy, 0, pages, kReadWrite, mine);
		}
		const uint64_t from = pages_of(in_page + s.filesz);
		if (status == KAOS_OK && from != 0) {
			status = map(domain_, loader_.image, s.page, from, KAOS_PROT_READ, file);
		}
		if (status == KAOS_OK && from != 0) {
			__builtin_memcpy(reinterpret_cast<char*>(mine + in_page),
			                 reinterpret_cast<const char*>(file + in_page), s.filesz);
		}
		if (file != 0) {
			(void)kcall(KAOS_SYS_VM_UNMAP, domain_, file, from);
		}
		if (mine != 0) {
			(void)kcall(KAOS_SYS_VM_UNMAP, domain_, mine, pages);
		}
		close_handle(copy);
	}
	return status;
}

uint64_t Launcher::build(const Request& r, Team& t)
{
	uint64_t status = KAOS_OK;
	StartupContents::Slot slots[kSlotsMax] = {
	    {"domain", 0, KAOS_KIND_DOMAIN, 0, 0},   {"registrar", 0, KAOS_KIND_BADGE, 0, 0},
	    {"loader", 0, KAOS_KIND_BADGE, 0, 0},    {"syslog", 0, KAOS_KIND_BADGE, 0, 0},
	    {"vfs", 0, KAOS_KIND_BADGE, 0, 0},       {"lookup", 0, KAOS_KIND_BADGE, 0, 0},
	    {"thread", 0, KAOS_KIND_THREAD, 0, 0},   {"sched", 0, KAOS_KIND_SCHED_CONTEXT, 0, 0},
	    {"exe.text", 0, KAOS_KIND_MEMORY, 0, 0}, {"exe.image", 0, KAOS_KIND_MEMORY, 0, 0},
	    {"exe.file", 0, KAOS_KIND_BADGE, 0, 0},  {"bootfs", 0, KAOS_KIND_MEMORY, 0, 0},
	    {"debug", 0, KAOS_KIND_BADGE, 0, 0},
	};
	const auto give = [&](uint32_t slot, kaos_handle_t h, uint32_t rights) {
		if (status == KAOS_OK && h != 0) {
			const kaos_sysret c = kcall(KAOS_SYS_CAP_COPY, h, rights, t.domain);
			status = c.status;
			slots[slot].handle = c.r1;
			slots[slot].flags = slot < KAOS_STARTUP_SLOTS_FIXED ? KAOS_SLOT_CLAIMED_BY_LIBROOT : 0;
		}
	};

	// Step 5; the thread and its context come in step 9.
	give(KAOS_SLOT_DOMAIN, t.domain, kDomainRights);
	give(KAOS_SLOT_LOADER, r.loader, KAOS_RIGHT_CALL);
	give(KAOS_SLOT_EXE_TEXT, r.exe->text, kTextRights);
	give(KAOS_SLOT_EXE_IMAGE, r.exe->image, KAOS_RIGHT_MAP_READ);
	give(KAOS_SLOT_BOOTFS, r.boot_image, KAOS_RIGHT_MAP_READ);
	for (uint32_t i = 0; i < r.grant_count; i++) {
		const uint32_t slot = KAOS_STARTUP_SLOTS_FIXED + i;
		slots[slot] = {r.grants[i].name, 0, r.grants[i].kind, 0, 0};
		give(slot, r.grants[i].handle, r.grants[i].rights);
	}

	StartupContents c;
	kaos_startup_header& h = c.header;
	const auto step = [&](uint64_t s) { status = status == KAOS_OK ? s : status; };

	// Step 6. The guard is mapped from a memory of no size, whose every page faults: a range left
	// free could be given to another mapping.
	kaos_handle_t msg = 0, hole = 0;
	uint64_t stack = 0;
	if (status == KAOS_OK) {
		step(fresh(t.domain, kGuardPages + kStackPages, 0, stack, nullptr));
	}
	if (status == KAOS_OK) {
		step(kcall(KAOS_SYS_VM_UNMAP, t.domain, stack, kGuardPages).status);
		const kaos_sysret m =
		    kcall(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_RESIZABLE, uint64_t{1} + kGuardPages);
		step(m.status);
		hole = m.r1;
	}
	if (status == KAOS_OK) {
		uint64_t at = stack;
		step(map(t.domain, hole, 1, kGuardPages, KAOS_PROT_READ, at));
	}
	close_handle(hole);
	h.stack_base = stack + uint64_t{KAOS_FIRST_STACK_GUARD};
	h.stack_size = KAOS_FIRST_STACK_SIZE;
	if (status == KAOS_OK) {
		step(fresh(t.domain, 1, KAOS_MEM_EAGER, h.msg_page, &msg));
	}
	if (status == KAOS_OK) {
		step(fresh(t.domain, 1, KAOS_MEM_EAGER, h.status_page, &t.status));
	}
	if (status == KAOS_OK) {
		step(map_loader(t, h.loader_base));
	}

	h.flags = r.flags;
	h.exe_image = r.exe->id;
	h.exe_entry = r.exe->entry;
	__builtin_memcpy(h.exe_digest, r.exe->digest, sizeof h.exe_digest);
	for (uint32_t i = 0; i < sizeof h.random; i += sizeof(uint64_t)) {
		const uint64_t w = random_.word();
		__builtin_memcpy(&h.random[i], &w, sizeof w);
	}
	kaos_cap_info own{};
	(void)kcall(KAOS_SYS_CAP_INFO, domain_, reinterpret_cast<uint64_t>(&own));
	h.parent_team = own.koid;
	c.exe_path = r.path;
	c.cwd_path = r.cwd;
	c.signature = r.signature;
	c.argv = r.argv;
	c.envp = r.envp;
	c.argc = r.argc;
	c.envc = r.envc;
	c.slots = slots;
	c.slot_count = static_cast<uint16_t>(KAOS_STARTUP_SLOTS_FIXED + r.grant_count);
	c.segments = r.exe->segments;
	c.segment_count = r.exe->segment_count;

	const uint64_t size = startup_size(c);
	const uint64_t block_pages = pages_of(size);
	kaos_handle_t block = 0;
	uint64_t there = 0, mine = 0;
	step(size == 0 ? uint64_t{KAOS_NO_MEMORY} : uint64_t{KAOS_OK});
	if (status == KAOS_OK) {
		const kaos_sysret m = kcall(KAOS_SYS_MEM_CREATE, block_pages);
		step(m.status);
		block = m.r1;
	}
	if (status == KAOS_OK) {
		step(map(t.domain, block, 0, block_pages, KAOS_PROT_READ, there));
	}
	if (status == KAOS_OK) {
		step(map(domain_, block, 0, block_pages, kReadWrite, mine));
	}

	// Step 8.
	if (status == KAOS_OK) {
		kaos_thread_args args{};
		args.sched = r.sched;
		args.pc = h.loader_base + loader_.entry;
		args.sp = h.stack_base + h.stack_size;
		args.arg0 = there;
		args.arg1 = support_->support_page_va;
		args.msg_memory = msg;
		__builtin_memcpy(args.name, "main", 5);
		const kaos_sysret n =
		    kcall(KAOS_SYS_THREAD_CREATE, t.domain, reinterpret_cast<uint64_t>(&args));
		step(n.status);
		t.thread = n.r1;
	}
	close_handle(msg); // the thread keeps the page

	// Step 9.
	give(KAOS_SLOT_THREAD, t.thread, kThreadRights);
	give(KAOS_SLOT_SCHED, r.sched, kSchedRights);
	if (status == KAOS_OK) {
		startup_build(c, reinterpret_cast<void*>(mine));
	}
	if (mine != 0) {
		(void)kcall(KAOS_SYS_VM_UNMAP, domain_, mine, block_pages);
	}
	if (status == KAOS_OK) {
		step(kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, block).status);
	}
	close_handle(block);

	// Steps 10 and 11.
	if (status == KAOS_OK && r.faults != 0) {
		step(kcall(KAOS_SYS_FAULT_BIND, t.domain, r.faults).status);
	}
	if (status == KAOS_OK) {
		step(kcall(KAOS_SYS_THREAD_START, t.thread).status);
	}
	return status;
}

uint64_t Launcher::launch(const Request& r, Team& out)
{
	if (r.exe == nullptr || r.exe->segment_count == 0 || r.grant_count > kGrantsMax) {
		return KAOS_INVALID;
	}
	Team t;
	const kaos_sysret d = kcall(KAOS_SYS_DOMAIN_CREATE, r.authorities);
	if (d.status != KAOS_OK) {
		return d.status;
	}
	t.domain = d.r1;
	kaos_cap_info info{};
	(void)kcall(KAOS_SYS_CAP_INFO, t.domain, reinterpret_cast<uint64_t>(&info));
	t.koid = info.koid;
	const uint64_t status = build(r, t);
	if (status != KAOS_OK) {
		(void)kcall(KAOS_SYS_DOMAIN_KILL, t.domain, KAOS_EXIT_NOT_STARTED);
		close(t);
		return status;
	}
	out = t;
	return KAOS_OK;
}

bool Launcher::read_failure(const Team& team, Failure& out)
{
	uint64_t at = 0;
	if (map(domain_, team.status, 0, 1, KAOS_PROT_READ, at) != KAOS_OK) {
		return false;
	}
	const auto* const page = reinterpret_cast<const kaos_status_page*>(at);
	const uint32_t state = __atomic_load_n(&page->state, __ATOMIC_ACQUIRE);
	if (state != KAOS_STATE_ENTERED) {
		out = {};
		out.error = page->error;
		out.stage = page->stage;
		const uint32_t said = __atomic_load_n(&page->text_size, __ATOMIC_RELAXED);
		const uint32_t size = said < KAOS_STATUS_TEXT_MAX ? said : uint32_t{KAOS_STATUS_TEXT_MAX};
		__builtin_memcpy(out.text, page->text, size);
	}
	(void)kcall(KAOS_SYS_VM_UNMAP, domain_, at, 1);
	return state != KAOS_STATE_ENTERED;
}

void Launcher::close(Team& team)
{
	close_handle(team.thread);
	close_handle(team.domain);
	close_handle(team.status);
}

} // namespace kaos::launch
