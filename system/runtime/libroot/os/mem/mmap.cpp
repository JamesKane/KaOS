// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// mmap and its like (LLD-10.1 §4.6). Files come with P2.libroot: this is anonymous memory.
#include "../root.hpp"
#include "regions.hpp"

#include <sys/mman.h>

using namespace kaos::root;

namespace {

constexpr uint64_t kHoleMax = uint64_t{1} << 27; // pages
constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;

constinit Lock g_lock; // over all of this file's
constinit kaos_handle_t g_hole = 0;

uint64_t map(kaos_handle_t memory, uint64_t first, uint64_t pages, uint64_t at, uint32_t prot)
{
	return call(KAOS_SYS_VM_MAP, g_team.domain, memory, first, pages, at, prot).r1;
}

void* node_pages(uint64_t pages)
{
	const kaos_handle_t memory = call(KAOS_SYS_MEM_CREATE, pages).r1;
	const uint64_t at = memory != 0 ? map(memory, 0, pages, 0, kReadWrite) : 0;
	(void)call(KAOS_SYS_CAP_CLOSE, memory);
	return reinterpret_cast<void*>(at);
}

constinit Regions g_regions{node_pages};

uint32_t kernel_prot(int prot)
{
	// RISC-V has no pages that can be written and not read.
	return (prot & PROT_WRITE) != 0 ? kReadWrite : uint32_t{KAOS_PROT_READ};
}

// Maps a region's backing, or the hole for a region without access. 0 if it cannot be.
uint64_t show(kaos_handle_t memory, uint64_t first, uint64_t pages, uint64_t at, bool fixed,
              int prot)
{
	const uint32_t flag = fixed ? KAOS_MAP_FIXED : 0;
	if (prot != PROT_NONE) {
		return map(memory, first, pages, at, kernel_prot(prot) | flag);
	}
	if (g_hole == 0) {
		g_hole = call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_RESIZABLE, kHoleMax).r1;
	}
	return g_hole != 0 ? map(g_hole, 1, pages, at, KAOS_PROT_READ | flag) : 0;
}

void hide(uint64_t start, uint64_t pages)
{
	(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, start, pages);
}

void forget(Region* r)
{
	if (const kaos_handle_t last = g_regions.remove(r); last != 0) {
		(void)call(KAOS_SYS_CAP_CLOSE, last);
	}
}

// Every region in the range goes; the range may have others' mappings in it, which stay.
void clear(uint64_t start, uint64_t end)
{
	g_regions.split(start);
	g_regions.split(end);
	for (Region* r = g_regions.at_or_after(start); r != nullptr && r->start < end;
	     r = g_regions.at_or_after(start)) {
		hide(r->start, r->pages);
		forget(r);
	}
}

// 0, or an errno value.
int map_locked(uint64_t hint, uint64_t pages, int prot, bool fixed, uint64_t& out)
{
	if (!g_regions.reserve()) {
		return ENOMEM;
	}
	const kaos_sysret memory = call(KAOS_SYS_MEM_CREATE, pages);
	if (memory.status != KAOS_OK) {
		return ENOMEM;
	}
	if (fixed) {
		clear(hint, hint + pages * kPage);
	}
	// A hint that is taken, or outside a program's addresses, is no error: anywhere, then.
	uint64_t at = show(memory.r1, 0, pages, hint, fixed, prot);
	if (at == 0 && !fixed && hint != 0) {
		at = show(memory.r1, 0, pages, 0, false, prot);
	}
	if (at == 0) {
		(void)call(KAOS_SYS_CAP_CLOSE, memory.r1);
		return ENOMEM;
	}
	g_regions.add(at, pages, g_regions.add_backing(memory.r1), 0, static_cast<uint32_t>(prot));
	out = at;
	return 0;
}

bool whole_pages(const void* address, size_t size)
{
	uint64_t end = 0;
	return to_word(address) % kPage == 0 && size <= UINT64_MAX - kPage &&
	       !__builtin_add_overflow(to_word(address), round_pages(size) * kPage, &end);
}

// 0, or an errno value.
int protect(uint64_t start, uint64_t end, int prot)
{
	if (!g_regions.reserve()) {
		return ENOMEM;
	}
	// All of it must be there before any of it changes.
	uint64_t at = start;
	for (const Region* r = g_regions.at_or_after(at); at < end; r = g_regions.at_or_after(at)) {
		if (r == nullptr || r->start > at) {
			return ENOMEM;
		}
		at = r->end();
	}
	g_regions.split(start);
	g_regions.split(end);
	for (at = start; at < end;) {
		Region* const r = g_regions.at_or_after(at);
		at = r->end();
		const auto now = static_cast<int>(r->prot);
		if (now == prot) {
			continue;
		}
		if (now != PROT_NONE && prot != PROT_NONE) {
			const uint64_t s =
			    call(KAOS_SYS_VM_PROTECT, g_team.domain, r->start, r->pages, kernel_prot(prot))
			        .status;
			if (s != KAOS_OK) {
				return kaos_root_status_to_errno(s);
			}
		} else {
			hide(r->start, r->pages);
#ifdef KAOS_ROOT_FLAW_FORGETFUL
			if (prot == PROT_NONE) {
				kaos_cap_info i{};
				(void)call(KAOS_SYS_CAP_INFO, r->backing->handle, to_word(&i));
				r->backing->handle = call(KAOS_SYS_MEM_CREATE, i.aux0).r1;
			}
#endif
			if (show(r->backing->handle, r->first, r->pages, r->start, true, prot) == 0) {
				// Somebody's mapping came between, or there is no memory for the kernel's record.
				forget(r);
				return ENOMEM;
			}
		}
		r->prot = static_cast<uint32_t>(prot);
	}
	return 0;
}

int bad_prot(int prot)
{
	if ((prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) != 0) {
		return EINVAL;
	}
	return (prot & PROT_EXEC) != 0 ? EACCES : 0; // code comes from the loader
}

int advise(const void* address, size_t size, int advice)
{
	if (!whole_pages(address, size) || advice < MADV_NORMAL || advice > MADV_FREE) {
		return EINVAL;
	}
	return 0; // giving pages back waits for the kernel's DISCARD
}

} // namespace

int kaos::root::map_anonymous(size_t size, int prot, void*& out)
{
	uint64_t at = 0;
	const Hold l(g_lock);
	const int r = map_locked(0, round_pages(size), prot, false, at);
	out = reinterpret_cast<void*>(at);
	return r;
}

extern "C" {

void* mmap(void* hint, size_t size, int prot, int flags, int fd, off_t) noexcept
{
	const int sharing = flags & (MAP_SHARED | MAP_PRIVATE);
	const bool fixed = (flags & MAP_FIXED) != 0;
	int r = bad_prot(prot);
	if (size == 0 || (sharing != MAP_SHARED && sharing != MAP_PRIVATE) ||
	    (fixed && !whole_pages(hint, size))) {
		r = EINVAL;
	} else if (r == 0 && size > UINT64_MAX - kPage) {
		r = ENOMEM;
	} else if (r == 0 && (flags & MAP_ANON) == 0) {
		r = fd < 0 ? EBADF : ENOSYS; // files: P2.libroot
	}
	uint64_t at = 0;
	if (r == 0) {
		const Hold l(g_lock);
		r = map_locked(to_word(hint) / kPage * kPage, round_pages(size), prot, fixed, at);
	}
	if (r != 0) {
		errno = r;
		return MAP_FAILED;
	}
	return reinterpret_cast<void*>(at);
}

int munmap(void* address, size_t size) noexcept
{
	if (size == 0 || !whole_pages(address, size)) {
		return fail(EINVAL);
	}
	const Hold l(g_lock);
	if (!g_regions.reserve()) {
		return fail(ENOMEM);
	}
	clear(to_word(address), to_word(address) + round_pages(size) * kPage);
	return 0;
}

int mprotect(void* address, size_t size, int prot) noexcept
{
	int r = bad_prot(prot);
	if (!whole_pages(address, size)) {
		r = EINVAL;
	}
	if (r == 0) {
		const Hold l(g_lock);
		r = protect(to_word(address), to_word(address) + round_pages(size) * kPage, prot);
	}
	return r == 0 ? 0 : fail(r);
}

// Anonymous memory has no file to write to.
int msync(void* address, size_t size, int flags) noexcept
{
	if (!whole_pages(address, size) || (flags & ~(MS_ASYNC | MS_SYNC | MS_INVALIDATE)) != 0) {
		return fail(EINVAL);
	}
	return 0;
}

int madvise(void* address, size_t size, int advice) noexcept
{
	const int r = advise(address, size, advice);
	return r == 0 ? 0 : fail(r);
}

int posix_madvise(void* address, size_t size, int advice) noexcept
{
	return advise(address, size, advice);
}

} // extern "C"
