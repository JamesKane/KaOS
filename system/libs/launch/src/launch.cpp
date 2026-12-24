// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <initializer_list>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>
#include <kaos/debugclient/debugclient.hpp>
#include <kaos/launch/launch.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/call.hpp>
#include <kstd/str_view.hpp>

namespace kaos::launch {

namespace {

constexpr uint64_t kPage = KAOS_PAGE_SIZE;
constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;
constexpr uint32_t kGuardPages = KAOS_FIRST_STACK_GUARD / kPage;
constexpr uint32_t kStackPages = KAOS_FIRST_STACK_SIZE / kPage;
constexpr uint32_t kFixed = KAOS_STARTUP_SLOTS_FIXED;
constexpr uint64_t kSpread = uint64_t{64} << 30; // above user_va_min, for a new team's mappings

using service::kcall;

// §3.3's rights.
#ifndef KAOS_LAUNCH_FLAW_GRANT
constexpr uint32_t kDomainRights =
    uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_KILL;
#else
constexpr uint32_t kDomainRights =
    uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_KILL | KAOS_RIGHT_GRANT;
#endif
constexpr uint32_t kThreadRights =
    uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_DEBUG | KAOS_RIGHT_DESTROY;
constexpr uint32_t kSchedRights = uint32_t{KAOS_RIGHT_BIND} | KAOS_RIGHT_INSPECT;
constexpr uint32_t kTextRights = uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_EXEC;
constexpr uint32_t kPassRights = uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT;

void close_handle(kaos_handle_t& h)
{
	service::close(h);
}

uint64_t pages_of(uint64_t bytes)
{
	return (bytes + kPage - 1) / kPage;
}

kstd::StrView view(const char* s)
{
	return {s, __builtin_strlen(s)};
}

// The last part of a path.
kstd::StrView leaf(const char* path)
{
	const kstd::StrView all = view(path);
	size_t from = all.size();
	while (from != 0 && all[from - 1] != '/') {
		from--;
	}
	return all.substr(from);
}

} // namespace

// The block's tables. Most teams need few entries: only a team with more gets pages for them.
struct Launcher::Tables {
	static constexpr uint32_t kSlots = 48, kMounts = 16, kFds = 16;
	StartupContents::Slot few_slots[kSlots]{};
	StartupContents::Mount few_mounts[kMounts]{};
	kaos_startup_fd few_fds[kFds]{};
	StartupContents::Slot* slots = few_slots;
	StartupContents::Mount* mounts = few_mounts;
	kaos_startup_fd* fds = few_fds;
	uint32_t slot_count = 0;
	uint64_t at = 0, pages = 0;
};

void Prepared::take(const loader::Image& image)
{
	drop();
	image_ = image;
}

void Prepared::drop()
{
	for (kaos_handle_t* h : {&image_.text, &image_.image, &image_.rsrc}) {
		close_handle(*h);
	}
	if (loader_ != 0) {
		(void)loader::release(loader_, me_, image_.id);
		loader_ = 0;
	}
	image_ = {};
}

uint32_t Launcher::prepare(const Request& r, const Caller& me, Prepared& out,
                           loader::ErrorDetail& detail)
{
	out.drop();
	const uint32_t e =
	    r.boot_name != nullptr
	        ? loader::load_boot(r.loader.badge, me, r.boot_name, r.load_flags, out.image_, detail)
	        : loader::load(r.loader.badge, me, r.exe_volume, r.exe_file, r.load_flags, out.image_,
	                       detail);
	if (e == 0) {
		out.loader_ = r.loader.badge;
		out.me_ = me;
	}
	return e;
}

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

uint64_t Launcher::word()
{
	const service::Hold hold(lock_);
#ifdef KAOS_LAUNCH_FLAW_SEED
	return 0x1234'5678'9ABC'DEF0;
#endif
	return random_.word();
}

// §4.2.
uint64_t Launcher::hint()
{
	const uint64_t half = (support_->user_va_end - support_->user_va_min) / 2;
	const uint64_t span = half < kSpread ? half : kSpread;
	return support_->user_va_min + word() % (span / kPage) * kPage;
}

// `at` is an address, or 0 for one that the generator picks; then where it is. This team's own
// mappings, which are over soon, go where the kernel likes: each new place would cost page tables.
uint64_t Launcher::map(kaos_handle_t domain, kaos_handle_t memory, uint64_t first, uint64_t pages,
                       uint32_t prot, uint64_t& at)
{
	const uint64_t want = at != 0 || domain == domain_ ? at : hint();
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

// Step 4: badges for slots 2, 3 and 12. The domain is there already: it is the proof for the last
// two.
uint64_t Launcher::open_sessions(const Request& r, const Caller& me, const loader::Image& exe,
                                 Team& t, kaos_handle_t (&sessions)[3])
{
	if (!r.loader.ready) {
		const uint32_t flags = (r.flags & KAOS_STARTUP_BOOT) != 0 ? KAOS_LOAD_SESSION_BOOT : 0;
		const uint32_t e =
		    loader::open_session(r.loader.badge, me, flags, t.koid, exe.id, sessions[0]);
		if (e != 0) {
			return e == KAOS_LOADER_IO          ? uint64_t{KAOS_REVOKED}
			       : e == KAOS_LOADER_LIMIT     ? uint64_t{KAOS_LIMIT}
			       : e == KAOS_LOADER_NO_MEMORY ? uint64_t{KAOS_NO_MEMORY}
			                                    : uint64_t{KAOS_INVALID};
		}
	}
	const kstd::StrView name = r.name != nullptr ? view(r.name) : leaf(r.path);
	if (r.syslog.badge != 0 && !r.syslog.ready) {
		kaos_handle_t proof = kcall(KAOS_SYS_CAP_COPY, t.domain,
		                            uint32_t{KAOS_RIGHT_INSPECT} | KAOS_RIGHT_GRANT, domain_)
		                          .r1;
		t.no_log = log::open_session(r.syslog.badge, me, r.syslog.flags, t.koid, name, proof,
		                             service::now(*support_) + kSessionWait,
		                             sessions[1]) != KAOS_REPLY_DONE;
		close_handle(proof);
	}
	if (r.debug.badge != 0 && !r.debug.ready) {
		t.no_debug = debug::open_session(
		                 r.debug.badge, me, r.debug.flags, t.koid, name, view(r.path), t.domain,
		                 service::now(*support_) + kSessionWait, sessions[2]) != KAOS_REPLY_DONE;
	}
	return KAOS_OK;
}

uint64_t Launcher::build(const Request& r, const Caller& me, const loader::Image& exe, Team& t,
                         Tables& tables)
{
	kaos_handle_t sessions[3] = {}; // the loader's, syslog_daemon's, debug_server's
	uint64_t status = open_sessions(r, me, exe, t, sessions);
	constexpr StartupContents::Slot kNames[] = {
	    {"domain", 0, KAOS_KIND_DOMAIN, 0, 0},   {"registrar", 0, KAOS_KIND_BADGE, 0, 0},
	    {"loader", 0, KAOS_KIND_BADGE, 0, 0},    {"syslog", 0, KAOS_KIND_BADGE, 0, 0},
	    {"vfs", 0, KAOS_KIND_BADGE, 0, 0},       {"lookup", 0, KAOS_KIND_BADGE, 0, 0},
	    {"thread", 0, KAOS_KIND_THREAD, 0, 0},   {"sched", 0, KAOS_KIND_SCHED_CONTEXT, 0, 0},
	    {"exe.text", 0, KAOS_KIND_MEMORY, 0, 0}, {"exe.image", 0, KAOS_KIND_MEMORY, 0, 0},
	    {"exe.file", 0, KAOS_KIND_BADGE, 0, 0},  {"bootfs", 0, KAOS_KIND_MEMORY, 0, 0},
	    {"debug", 0, KAOS_KIND_BADGE, 0, 0},
	};
	StartupContents::Slot* const slots = tables.slots;
	__builtin_memcpy(slots, kNames, sizeof kNames);
	const auto give = [&](uint32_t slot, kaos_handle_t h, uint32_t rights) {
		if (status == KAOS_OK && h != 0) {
			const kaos_sysret c = kcall(KAOS_SYS_CAP_COPY, h, rights, t.domain);
			status = c.status;
			slots[slot].handle = c.r1;
			slots[slot].flags = slot < kFixed ? KAOS_SLOT_CLAIMED_BY_LIBROOT : 0;
		}
	};
	uint32_t next = kFixed;
	const auto grant = [&](const char* name, const Grant& g) {
		slots[next] = {name, 0, g.kind, 0, g.aux};
		give(next++, g.handle, g.rights);
	};

	// Step 5; the thread and its context come in step 9.
	const kaos_handle_t debug = r.debug.ready ? r.debug.badge : sessions[2];
	give(KAOS_SLOT_DOMAIN, t.domain, kDomainRights);
	give(KAOS_SLOT_REGISTRAR, r.registrar, kPassRights);
	give(KAOS_SLOT_LOADER, r.loader.ready ? r.loader.badge : sessions[0], KAOS_RIGHT_CALL);
	give(KAOS_SLOT_SYSLOG, r.syslog.ready ? r.syslog.badge : sessions[1], KAOS_RIGHT_CALL);
	give(KAOS_SLOT_VFS, r.vfs.badge, KAOS_RIGHT_CALL);
	give(KAOS_SLOT_LOOKUP, r.lookup, kPassRights);
	give(KAOS_SLOT_EXE_TEXT, exe.text, kTextRights);
	give(KAOS_SLOT_EXE_IMAGE, exe.image, KAOS_RIGHT_MAP_READ);
	give(KAOS_SLOT_EXE_FILE, r.exe_file, kPassRights);
	give(KAOS_SLOT_BOOTFS, r.boot_image, KAOS_RIGHT_MAP_READ);
	give(KAOS_SLOT_DEBUG, debug, KAOS_RIGHT_CALL);
	for (uint32_t i = 0; i < r.grant_count; i++) {
		grant(r.grants[i].name, r.grants[i]);
	}
	for (uint32_t i = 0; i < r.mount_count; i++) { // the longest path first
		const MountSpec& m = r.mounts[i];
		const StartupContents::Mount row{m.path, static_cast<uint16_t>(next), m.flags, m.rights,
		                                 m.volume};
		uint32_t at = i;
		while (at != 0 && __builtin_strlen(tables.mounts[at - 1].path) < __builtin_strlen(m.path)) {
			tables.mounts[at] = tables.mounts[at - 1];
			at--;
		}
		tables.mounts[at] = row;
		grant("mount", {nullptr, m.directory, kPassRights, KAOS_KIND_BADGE});
	}
	for (uint32_t i = 0; i < r.descriptor_count; i++) {
		const DescriptorSpec& d = r.descriptors[i];
		uint32_t same = 0; // an earlier one of the same record: its slots
#ifdef KAOS_LAUNCH_FLAW_RECORD
		same = i;
#endif
		while (r.descriptors[same].record != d.record) {
			same++;
		}
		kaos_startup_fd& f = tables.fds[i];
		f = {};
		f.fd = d.fd;
		f.kind = d.kind;
		f.record = d.record;
		f.offset = d.offset;
		f.status_flags = d.status_flags;
		if (same != i) {
			f.slot = tables.fds[same].slot;
			f.slots = tables.fds[same].slots;
			continue;
		}
		f.slot = static_cast<uint16_t>(d.handle_count != 0 ? next : 0);
		f.slots = static_cast<uint16_t>(d.handle_count);
		for (uint32_t n = 0; n < d.handle_count; n++) {
			grant("fd", d.handles[n]);
		}
	}
	for (kaos_handle_t& h : sessions) {
		if (&h != &sessions[2]) {
			close_handle(h);
		}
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
	h.umask = r.umask;
	h.launch_flags = r.launch_flags;
	h.process_group = r.process_group;
	h.signal_mask = r.signal_mask;
	h.signal_ignore = r.signal_ignore;
	h.exe_image = exe.id;
	h.exe_entry = exe.entry;
	__builtin_memcpy(h.exe_digest, exe.digest, sizeof h.exe_digest);
	for (uint32_t i = 0; i < sizeof h.random; i += sizeof(uint64_t)) {
		const uint64_t w = word();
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
	c.slot_count = static_cast<uint16_t>(tables.slot_count);
	c.mounts = tables.mounts;
	c.mount_count = static_cast<uint16_t>(r.mount_count);
	c.fds = tables.fds;
	c.fd_count = static_cast<uint16_t>(r.descriptor_count);
	c.segments = exe.segments;
	c.segment_count = exe.segment_count;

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
	// Through a handle that can only read: the team could make it writable otherwise. Sealing,
	// below, keeps its pages, not what is in them (LLD-02.4 §4.8).
	if (status == KAOS_OK) {
#ifndef KAOS_LAUNCH_FLAW_SEAL
		const kaos_sysret reader = kcall(KAOS_SYS_CAP_COPY, block, KAOS_RIGHT_MAP_READ, domain_);
#else
		const kaos_sysret reader =
		    kcall(KAOS_SYS_CAP_COPY, block, uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE,
			      domain_);
#endif
		step(reader.status);
		kaos_handle_t only_read = reader.r1;
		if (status == KAOS_OK) {
			step(map(t.domain, only_read, 0, block_pages, KAOS_PROT_READ, there));
		}
		close_handle(only_read);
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
#ifdef KAOS_LAUNCH_FLAW_NO_UNMAP
	mine = 0;
#endif
	if (mine != 0) {
		(void)kcall(KAOS_SYS_VM_UNMAP, domain_, mine, block_pages);
	}
	if (status == KAOS_OK) {
		step(kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, block).status);
	}
	close_handle(block);

	// Steps 10 and 11.
	if (status == KAOS_OK && debug != 0) {
		step(kcall(KAOS_SYS_FAULT_BIND, t.domain, debug).status);
	}
	close_handle(sessions[2]);
	if (status == KAOS_OK) {
		step(kcall(KAOS_SYS_THREAD_START, t.thread).status);
	}
	return status;
}

uint64_t Launcher::start(const Request& r, const Caller& me, Prepared& prepared, Team& out)
{
#ifdef KAOS_LAUNCH_FLAW_AGAIN
	loader::ErrorDetail ignored;
	if (r.exe_file != 0 && prepare(r, me, prepared, ignored) != 0) {
		return KAOS_INVALID;
	}
#endif
	const loader::Image& exe = prepared.image();
	Tables tables;
	uint64_t slots = uint64_t{kFixed} + r.grant_count + r.mount_count;
	for (uint32_t i = 0; i < r.descriptor_count; i++) {
		const DescriptorSpec& d = r.descriptors[i];
		slots += d.handle_count;
		if (d.handle_count > DescriptorSpec::kHandlesMax ||
		    (i != 0 && r.descriptors[i - 1].fd >= d.fd)) {
			return KAOS_INVALID;
		}
	}
	for (uint32_t i = 0; i < r.mount_count; i++) {
		for (uint32_t n = 0; n < i; n++) {
			if (kstd::StrView(r.mounts[i].path) == kstd::StrView(r.mounts[n].path)) {
				return KAOS_INVALID;
			}
		}
	}
	if (exe.segment_count == 0 || r.path == nullptr || r.loader.badge == 0) {
		return KAOS_INVALID;
	}
	if (slots > KAOS_STARTUP_SLOTS_MAX || r.mount_count > KAOS_STARTUP_SLOTS_MAX ||
	    r.descriptor_count > 0xFFFF) {
		return KAOS_LIMIT;
	}
	tables.slot_count = static_cast<uint32_t>(slots);
	uint64_t status = KAOS_OK;
	if (slots > Tables::kSlots || r.mount_count > Tables::kMounts ||
	    r.descriptor_count > Tables::kFds) {
		const uint64_t a = slots * sizeof *tables.slots, b = r.mount_count * sizeof *tables.mounts;
		tables.pages = pages_of(a + b + r.descriptor_count * sizeof *tables.fds);
		status = fresh(domain_, tables.pages, 0, tables.at, nullptr);
		if (status != KAOS_OK) {
			return status;
		}
		tables.slots = reinterpret_cast<StartupContents::Slot*>(tables.at);
		tables.mounts = reinterpret_cast<StartupContents::Mount*>(tables.at + a);
		tables.fds = reinterpret_cast<kaos_startup_fd*>(tables.at + a + b);
	}

	Team t;
	if (r.domains.make != nullptr) {
		status = r.domains.make(r.domains.context, r.authorities, t.domain, t.koid);
	} else {
		const kaos_sysret d = kcall(KAOS_SYS_DOMAIN_CREATE, r.authorities);
		status = d.status;
		t.domain = d.r1;
		kaos_cap_info info{};
		(void)kcall(KAOS_SYS_CAP_INFO, t.domain, reinterpret_cast<uint64_t>(&info));
		t.koid = info.koid;
	}
	if (status == KAOS_OK) {
		status = build(r, me, exe, t, tables);
		if (status != KAOS_OK) {
			(void)kcall(KAOS_SYS_DOMAIN_KILL, t.domain, KAOS_EXIT_NOT_STARTED);
			close(t);
		}
	}
	if (tables.at != 0) {
		(void)kcall(KAOS_SYS_VM_UNMAP, domain_, tables.at, tables.pages);
	}
	if (status == KAOS_OK) {
		out = t;
		prepared.drop(); // step 11
	}
	return status;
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
