// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// See loader.hpp.
#include "loader.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>
#include <kaos/bootfs/elf.hpp>
#include <libc-min/string.h>

namespace p1 {
namespace {

namespace bootfs = kaos::bootfs;

constexpr u64 kStackPages = 16;
constexpr u32 kDomainRights = u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_KILL;
constexpr u32 kThreadRights = u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_START;
constexpr u32 kSchedRights = u32{KAOS_RIGHTS_COMMON} | KAOS_RIGHT_BIND | KAOS_RIGHT_CONFIGURE;

bool map_at(kaos_handle_t domain, kaos_handle_t memory, u64 first, u64 pages, u64 va, u32 prot)
{
	return call(KAOS_SYS_VM_MAP, domain, memory, first, pages, va, u64{prot} | KAOS_MAP_FIXED)
	           .status == KAOS_OK;
}
// Fresh memory in the child, and with `mine` in this program too; its handle in `keep`, if given.
bool fresh(kaos_handle_t domain, u64 pages, u64 va, u32 prot, u64* mine,
           kaos_handle_t* keep = nullptr)
{
	const kaos_sysret m = call(KAOS_SYS_MEM_CREATE, pages, keep != nullptr ? KAOS_MEM_EAGER : 0);
	if (m.status != KAOS_OK) {
		return false;
	}
	bool ok = map_at(domain, m.r1, 0, pages, va, prot);
	if (ok && mine != nullptr) {
		*mine = map(m.r1, 0, pages, kReadWrite);
		ok = *mine != 0;
	}
	if (keep != nullptr) {
		*keep = m.r1;
	} else {
		close(m.r1); // the mappings keep it
	}
	return ok;
}

const char* map_segments(kaos_handle_t domain, kaos_handle_t slice, u64 file,
                         const bootfs::LoadPlan& plan)
{
	for (u32 i = 0; i < plan.count; i++) {
		const bootfs::Segment& s = plan.segments[i];
		const u64 in_page = s.va % kPage, va = s.va - in_page;
		const u64 pages = bootfs::round_up_page(in_page + s.mem_size) / kPage;
		if (!s.write) {
			const u32 prot = u32{KAOS_PROT_READ} | (s.exec ? u32{KAOS_PROT_EXEC} : 0);
			if (!map_at(domain, slice, s.offset / kPage, pages, va, prot)) {
				return "a segment cannot be mapped";
			}
			continue;
		}
		u64 mine = 0;
		if (!fresh(domain, pages, va, kReadWrite, &mine)) {
			return "no memory for a segment";
		}
		memcpy(reinterpret_cast<void*>(mine + in_page),
		       reinterpret_cast<const void*>(file + s.offset), s.file_size);
		unmap(mine, pages);
	}
	return nullptr;
}

} // namespace

bool Loader::open()
{
	kaos_cap_info i{};
	if (call(KAOS_SYS_CAP_INFO, g_start->bootfs, reinterpret_cast<u64>(&i)).status != KAOS_OK) {
		return false;
	}
	const bootfs::Bytes image(view<u8>(g_start->bootfs, i.aux0), i.aux0 * kPage);
	return bootfs::Bootfs::open(image, fs_) == bootfs::BootfsError::Ok;
}

const char* Loader::load(kstd::StrView path, u32 authorities, Child& c)
{
	const auto index = fs_.find(path);
	if (!index.has_value()) {
		return "no such file";
	}
	if (*index >= 64 || (verified_ >> *index & 1) == 0) {
		if (!fs_.digest_ok(*index)) {
			return bootfs::error_name(bootfs::BootfsError::BadDigest);
		}
		verified_ |= *index < 64 ? u64{1} << *index : 0;
	}
	const kaos_sysret d = call(KAOS_SYS_DOMAIN_CREATE, authorities);
	if (d.status != KAOS_OK) {
		return "no domain";
	}
	c = {};
	c.domain = d.r1;
	const char* why = load_into(*index, c);
	if (why != nullptr) {
		if (c.start != nullptr) {
			unmap(reinterpret_cast<u64>(c.start), 1);
		}
		if (c.msg != 0) {
			close(c.msg);
		}
		close(c.domain);
		c = {};
	}
	return why;
}

const char* Loader::load_into(u32 index, Child& c)
{
	const bootfs::Entry e = fs_.entry(index);
	const u64 pages = bootfs::round_up_page(e.size) / kPage;
	const kaos_sysret slice =
	    call(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, g_start->bootfs, e.data_offset / kPage, pages,
		     u32{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_EXEC);
	if (slice.status != KAOS_OK) {
		return "no slice";
	}
	const char* why = "the slice cannot be mapped";
	if (const u64 file = map(slice.r1, 0, pages, KAOS_PROT_READ); file != 0) {
		bootfs::LoadPlan plan;
		const auto s = bootfs::load_plan({reinterpret_cast<const u8*>(file), e.size}, plan,
		                                 {g_support->user_va_min, g_support->user_va_end});
		c.entry = plan.entry;
		why = s != bootfs::ElfError::Ok ? bootfs::error_name(s)
		                                : map_segments(c.domain, slice.r1, file, plan);
		unmap(file, pages);
	}
	close(slice.r1);
	if (why != nullptr) {
		return why;
	}
	// Where the kernel puts init's: the start page, the message page, a gap, the stack.
	c.start_va = reinterpret_cast<u64>(g_start);
	const u64 msg = c.start_va - kPage;
	c.stack_top = msg - kPage;
	const u64 stack = c.stack_top - kStackPages * kPage;
	u64 mine = 0;
	if (!fresh(c.domain, kStackPages, stack, kReadWrite, nullptr) ||
	    !fresh(c.domain, 1, msg, kReadWrite, nullptr, &c.msg) ||
	    !fresh(c.domain, 1, c.start_va, KAOS_PROT_READ, &mine)) {
		return "no memory for the stack";
	}
	c.start = reinterpret_cast<ChildStart*>(mine);
	kaos_start_info& info = c.start->info;
	info.magic = KAOS_START_MAGIC;
	info.abi_version = KAOS_ABI_VERSION;
	info.msg_page = msg;
	info.stack_base = stack;
	info.stack_size = kStackPages * kPage;
	return nullptr;
}

u64 Loader::grant(const Child& c, kaos_handle_t h, u32 rights)
{
	const kaos_sysret r = call(KAOS_SYS_CAP_COPY, h, rights, c.domain);
	check(r.status == KAOS_OK, "a handle for the child");
	return r.r1;
}

bool Loader::start(Child& c, u32 priority, bool with_handles)
{
	const kaos_sysret x = call(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_FIXED, priority);
	kaos_thread_args args{};
	args.sched = c.sched = x.r1;
	args.pc = c.entry;
	args.sp = c.stack_top;
	args.arg0 = c.start_va;
	args.arg1 = reinterpret_cast<u64>(g_support);
	args.msg_memory = c.msg;
	memcpy(args.name, "child", 6);
	const kaos_sysret t = call(KAOS_SYS_THREAD_CREATE, c.domain, reinterpret_cast<u64>(&args));
	if (x.status != KAOS_OK || t.status != KAOS_OK) {
		return false;
	}
	c.thread = t.r1;
	close(c.msg); // the thread keeps the page
	c.msg = 0;
	if (with_handles) {
		c.start->info.domain = grant(c, c.domain, kDomainRights);
		c.start->info.thread = grant(c, c.thread, kThreadRights);
		c.start->info.sched = grant(c, c.sched, kSchedRights);
	}
	unmap(reinterpret_cast<u64>(c.start), 1);
	c.start = nullptr;
	return call(KAOS_SYS_THREAD_START, c.thread).status == KAOS_OK;
}

std::int64_t Loader::finish(Child& c)
{
	const std::int64_t code = wait(c.thread);
	close(c.thread);
	close(c.sched);
	close(c.domain);
	c = {};
	return code;
}

} // namespace p1
