// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// mmap and its like (LLD-10.1 §4.6).
#include "../fd/open_file.hpp"
#include "../root.hpp"
#include "regions.hpp"

#include <sys/mman.h>

using namespace kaos::root;
namespace fs = kaos::fs;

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

// Maps a region's backing, or the hole for a region without access or without a backing. 0 if it
// cannot be.
uint64_t show(kaos_handle_t memory, uint64_t first, uint64_t pages, uint64_t at, bool fixed,
              int prot)
{
	const uint32_t flag = fixed ? KAOS_MAP_FIXED : 0;
	if (prot != PROT_NONE && memory != 0) {
		return map(memory, first, pages, at, kernel_prot(prot) | flag);
	}
	if (g_hole == 0) {
		g_hole = call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_RESIZABLE, kHoleMax).r1;
	}
	return g_hole != 0 ? map(g_hole, 1, pages, at, kernel_prot(prot) | flag) : 0;
}

void hide(uint64_t start, uint64_t pages)
{
	(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, start, pages);
}

// The frames of these pages go, and they are zero when they are touched again. An errno value.
int discard(const Backing& b, uint64_t first, uint64_t pages)
{
#ifdef KAOS_ROOT_FLAW_FORGETFUL
	return 0;
#endif
	for (int i = 0; i < 100; i++) {
		const uint64_t s = call(KAOS_SYS_MEM, KAOS_MEM_OP_DISCARD, b.handle, first, pages).status;
		if (s != KAOS_BUSY) {
			return s == KAOS_OK ? 0 : kaos_root_status_to_errno(s);
		}
		(void)call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
	}
	return EAGAIN;
}

// What the last region let go of. It is closed after the lock is given back: closing a file asks
// its server, and frees memory.
class Dead
{
  public:
	Dead() = default;
	~Dead();
	Dead(const Dead&) = delete;
	Dead& operator=(const Dead&) = delete;
	void add(Backing* b)
	{
		if (b != nullptr) {
			b->next = list_;
			list_ = b;
		}
	}

  private:
	Backing* list_ = nullptr;
};

uint64_t koid_of(uint64_t handle)
{
	kaos_cap_info i{};
	(void)call(KAOS_SYS_CAP_INFO, handle, to_word(&i));
	return i.koid;
}

void let_go(const Backing& b)
{
	if (b.handle != 0) {
		(void)call(KAOS_SYS_CAP_CLOSE, b.handle);
	}
	if (b.file != nullptr) {
		(void)release(static_cast<OpenFile*>(b.file));
	}
}

Dead::~Dead()
{
	if (list_ == nullptr) {
		return;
	}
	const Critical whole;
	for (const Backing* b = list_; b != nullptr; b = b->next) {
		let_go(*b);
	}
	const Hold l(g_lock);
	while (list_ != nullptr) {
		Backing* const b = list_;
		list_ = b->next;
		g_regions.give_back(b);
	}
}

// Every region in the range goes; the range may have others' mappings in it, which stay.
void clear(uint64_t start, uint64_t end, Dead& dead)
{
	g_regions.split(start);
	g_regions.split(end);
	for (Region* r = g_regions.at_or_after(start); r != nullptr && r->start < end;
	     r = g_regions.at_or_after(start)) {
		hide(r->start, r->pages);
		Backing* const b = r->backing;
		const uint64_t first = r->first, pages = r->pages;
		Backing* const last = g_regions.remove(r);
		dead.add(last);
		if (last == nullptr && b->file == nullptr) { // others show the rest of the memory
			(void)discard(*b, first, pages);
		}
	}
}

// What a new mapping is made of, in order of address. A file has a Memory for each of its segments
// (LLD-06.8 §4.1).
struct Part {
	uint64_t pages = 0;
	uint64_t first = 0; // page of the memory
	Backing backing;
};

class Parts
{
  public:
	static constexpr uint32_t kMax = 8;

	Parts() = default;
	~Parts()
	{
		if (count_ != 0) {
			const Critical whole;
			for (uint32_t i = 0; i < count_; i++) {
				let_go(parts_[i].backing);
			}
		}
	}
	Parts(const Parts&) = delete;
	Parts& operator=(const Parts&) = delete;

	// Puts one before the others: they are found from the end. False: too many.
	bool put_first(const Part& p)
	{
		if (count_ == kMax) {
			return false;
		}
		for (uint32_t i = count_++; i != 0; i--) {
			parts_[i] = parts_[i - 1];
		}
		parts_[0] = p;
		return true;
	}
	uint32_t count() const { return count_; }
	const Part& operator[](uint32_t i) const { return parts_[i]; }
	void taken() { count_ = 0; } // the regions have them

  private:
	uint32_t count_ = 0;
	Part parts_[kMax];
};

int new_memory(uint64_t pages, Parts& out, bool copy = false)
{
	const kaos_sysret memory = call(KAOS_SYS_MEM_CREATE, pages);
	if (memory.status != KAOS_OK) {
		return ENOMEM;
	}
	(void)out.put_first({.pages = pages, .backing = {.handle = memory.r1, .copy = copy}});
	return 0;
}

// Shows the parts at `at`, where nothing of this table lies. False: none of them is there.
bool show_parts(uint64_t at, int prot, const Parts& parts)
{
	uint64_t to = at;
	for (uint32_t i = 0; i < parts.count(); i++) {
		const Part& p = parts[i];
		if (show(p.backing.handle, p.first, p.pages, to, true, prot) == 0) {
			if (to != at) {
				hide(at, (to - at) / kPage);
			}
			return false;
		}
		to += p.pages * kPage;
	}
	return true;
}

void add_parts(uint64_t at, int prot, Parts& parts)
{
	for (uint32_t i = 0; i < parts.count(); i++) {
		const Part& p = parts[i];
		g_regions.add(at, p.pages, g_regions.add_backing(p.backing), p.first,
		              static_cast<uint32_t>(prot));
		at += p.pages * kPage;
	}
	parts.taken();
}

// 0, or an errno value.
int map_locked(uint64_t hint, uint64_t pages, int prot, bool fixed, Parts& parts, uint64_t& out,
               Dead& dead)
{
	if (!g_regions.reserve()) {
		return ENOMEM;
	}
	uint64_t at = hint;
	if (fixed) {
		clear(hint, hint + pages * kPage, dead);
	}
	if (fixed || parts.count() > 1) {
		if (!fixed) {
			// One address for all of them: where the hole fits.
			at = show(0, 0, pages, hint, false, PROT_NONE);
			if (at == 0) {
				return ENOMEM;
			}
			hide(at, pages);
		}
		if (!show_parts(at, prot, parts)) {
			return ENOMEM;
		}
	} else {
		// A hint that is taken, or outside a program's addresses, is no error: anywhere, then.
		const Part& p = parts[0];
		at = show(p.backing.handle, p.first, pages, hint, false, prot);
		if (at == 0 && hint != 0) {
			at = show(p.backing.handle, p.first, pages, 0, false, prot);
		}
		if (at == 0) {
			return ENOMEM;
		}
	}
	add_parts(at, prot, parts);
	out = at;
	return 0;
}

// ---- Files ----

// The memory of `pages` pages of the file, from its page `first` on. Only the server knows where
// its segments begin, and says it for any offset; so they are asked for from the last one back.
int memory_of_file(OpenFile& file, uint64_t first, uint64_t pages, bool shared, bool write,
                   Parts& out)
{
	const Critical whole;
	const uint32_t rights = uint32_t{KAOS_FS_READ} | (write ? uint32_t{KAOS_FS_WRITE} : 0U);
	for (uint64_t end = first + pages; end > first;) {
		fs::Session* const s = session_of(file.fid);
		if (s == nullptr) {
			return ENXIO;
		}
		uint64_t from = 0, bytes = 0, handle = 0;
		const fs::status_t st = asked([&] {
			return s->map(me(), file.fid.number, rights, (end - 1) * kPage, from, bytes, handle);
		});
		// EINVAL: a file without any bytes, of a volume that gives no memory for one.
		if (st != 0 && st != fs::status_t{EINVAL}) {
			return to_errno(st);
		}
		const uint64_t begin = from / kPage > first ? from / kPage : first;
		if (begin >= end) {
			(void)call(KAOS_SYS_CAP_CLOSE, handle);
			return EIO;
		}
		// Memory that cannot grow ends with the file, and what is mapped behind it is the hole.
		// Only the kernel says which it is.
		uint64_t have = handle != 0 ? end : begin;
		if (const uint64_t last = (from + bytes) / kPage; handle != 0 && last < end) {
			const uint64_t probe =
			    map(handle, begin - from / kPage, end - begin, 0, KAOS_PROT_READ);
			if (probe != 0) {
				hide(probe, end - begin);
			} else {
				have = last > begin ? last : begin;
			}
		}
#ifdef KAOS_ROOT_FLAW_FORGETFUL
		const uint64_t skip = 0;
#else
		const uint64_t skip = begin - from / kPage; // the memory's pages before the mapping
#endif
		const auto put = [&](uint64_t a, uint64_t b, uint64_t memory) {
			const Part p{.pages = b - a,
			             .first = memory != 0 ? skip : 0,
			             .backing = {.handle = memory,
			                         .file = another(file).take(),
			                         .file_first = memory != 0 ? from / kPage : a,
			                         .shared = shared,
			                         .writable = write}};
			if (!out.put_first(p)) {
				let_go(p.backing);
				return false;
			}
			return true;
		};
		if (have < end && !put(have, end, 0)) {
			(void)call(KAOS_SYS_CAP_CLOSE, handle);
			return ENOMEM;
		}
		if (have > begin) {
			if (!put(begin, have, handle)) {
				return ENOMEM;
			}
		} else if (handle != 0) {
			(void)call(KAOS_SYS_CAP_CLOSE, handle);
		}
		end = begin;
	}
	return 0;
}

// A copy of them, for a private mapping that can be written.
int copy_of_file(const OpenFile& file, uint64_t first, uint64_t pages, Parts& out)
{
	const Critical whole;
	if (const int r = new_memory(pages, out, true); r != 0) {
		return r;
	}
	const uint64_t at = map(out[0].backing.handle, 0, pages, 0, kReadWrite);
	if (at == 0) {
		return ENOMEM;
	}
	const int64_t n = read_at(file, reinterpret_cast<void*>(at), pages * kPage, first * kPage);
	hide(at, pages);
	return n < 0 ? static_cast<int>(n) : 0;
}

int parts_of_file(int fd, off_t offset, uint64_t pages, int prot, bool shared, Parts& out)
{
	const Ref file = fd_get(fd);
	if (!file) {
		return EBADF;
	}
	if (offset < 0 || static_cast<uint64_t>(offset) % kPage != 0) {
		return EINVAL;
	}
	const bool write = (prot & PROT_WRITE) != 0;
	if (file->kind != Kind::File) {
		return ENODEV;
	}
	if (!file->readable || (shared && write && !file->writable)) {
		return EACCES;
	}
	const uint64_t first = static_cast<uint64_t>(offset) / kPage;
	if (pages > static_cast<uint64_t>(INT64_MAX) / kPage - first) {
		return EOVERFLOW;
	}
	return write && !shared ? copy_of_file(*file, first, pages, out)
	                        : memory_of_file(*file, first, pages, shared, write, out);
}

// Before a file's pages may be written that were mapped to be read: a private mapping gets its
// copy, a shared one the memory with the right to write.
int make_writable(uint64_t start, uint64_t end)
{
	for (;;) {
		uint64_t at = 0, pages = 0, first = 0;
		const Backing* old = nullptr;
		bool shared = false;
		Ref file;
		{
			const Hold l(g_lock);
			if (!g_regions.reserve()) {
				return ENOMEM;
			}
			g_regions.split(start);
			g_regions.split(end);
			const Region* r = g_regions.at_or_after(start);
			while (r != nullptr && r->start < end &&
			       (r->backing->file == nullptr || r->backing->writable)) {
				r = g_regions.at_or_after(r->end());
			}
			if (r == nullptr || r->start >= end) {
				return 0;
			}
			at = r->start;
			pages = r->pages;
			old = r->backing;
			first = old->file_first + r->first;
			shared = old->shared;
			file = another(*static_cast<OpenFile*>(old->file));
		}
		if (shared && !file->writable) {
			return EACCES;
		}
		Parts parts;
		if (const int r = shared ? memory_of_file(*file, first, pages, true, true, parts)
		                         : copy_of_file(*file, first, pages, parts);
		    r != 0) {
			return r;
		}
		Dead dead;
		const Hold l(g_lock);
		Region* const r = g_regions.at_or_after(at);
		if (r == nullptr || r->start != at || r->pages != pages || r->backing != old ||
		    old->file != &*file || old->file_first + r->first != first) {
			continue; // another thread changed it meanwhile
		}
		if (!g_regions.reserve()) {
			return ENOMEM;
		}
		const auto prot = static_cast<int>(r->prot);
		hide(at, pages);
		dead.add(g_regions.remove(r));
		if (!show_parts(at, prot, parts)) {
			return ENOMEM;
		}
		add_parts(at, prot, parts);
	}
}

// The next open file from `at` on whose memory is mapped shared and writable, or none. `at` goes
// on behind it. An errno value if there is a gap. `memory`: the koid of what is mapped, 0 if none,
// and which page of the file it shows first.
int next_to_sync(uint64_t& at, uint64_t end, Ref& out, uint64_t& memory, uint64_t& page)
{
	const Hold l(g_lock);
	while (at < end) {
		const Region* const r = g_regions.at_or_after(at);
		if (r == nullptr || r->start > at) {
			return ENOMEM;
		}
		at = r->end();
		if (r->backing->file != nullptr && r->backing->shared && r->backing->writable) {
			out = another(*static_cast<OpenFile*>(r->backing->file));
			memory = r->backing->handle != 0 ? koid_of(r->backing->handle) : 0;
			page = r->backing->file_first + r->first;
			return 0;
		}
	}
	return 0;
}

int sync_range(uint64_t at, uint64_t end, bool wait)
{
	fs::Fid last;
	while (at < end) {
		Ref file;
		uint64_t memory = 0, page = 0;
		if (const int r = next_to_sync(at, end, file, memory, page); r != 0) {
			return r;
		}
		if (!file || !wait) {
			continue;
		}
		const Critical whole;
		fs::Session* const s = session_of(file->fid);
		if (s == nullptr) {
			return EIO;
		}
		if (file->fid.volume != last.volume || file->fid.number != last.number) {
			last = file->fid;
			if (const fs::status_t st =
			        done_once([&] { return s->sync(me(), file->fid.number, false); });
			    st != 0) {
				return to_errno(st);
			}
		}
		// The memory of a server that has ended is nobody's file any more (LLD-06.2 §4.12), and
		// the server that was asked does not know of it.
		uint64_t from = 0, bytes = 0, handle = 0;
		if (memory != 0 && asked([&] {
			                   return s->map(me(), file->fid.number, KAOS_FS_READ, page * kPage,
							                 from, bytes, handle);
		                   }) == 0) {
			const bool same = koid_of(handle) == memory;
			(void)call(KAOS_SYS_CAP_CLOSE, handle);
			if (!same) {
				return EIO;
			}
		}
	}
	return 0;
}

bool whole_pages(const void* address, size_t size)
{
	uint64_t end = 0;
	return to_word(address) % kPage == 0 && size <= UINT64_MAX - kPage &&
	       !__builtin_add_overflow(to_word(address), round_pages(size) * kPage, &end);
}

// 0, or an errno value.
int protect(uint64_t start, uint64_t end, int prot, Dead& dead)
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
				dead.add(g_regions.remove(r));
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

bool bad_advice(const void* address, size_t size, int advice)
{
	return !whole_pages(address, size) || advice < MADV_NORMAL || advice > MADV_FREE;
}

int advise(const void* address, size_t size, int advice)
{
	if (bad_advice(address, size, advice)) {
		return EINVAL;
	}
	if ((advice != MADV_DONTNEED && advice != MADV_FREE) || size == 0) {
		return 0;
	}
	// Anonymous memory is zero after it. A file's pages are the server's, and those of a copy
	// could not be made again.
	const uint64_t end = to_word(address) + round_pages(size) * kPage;
	const Hold l(g_lock);
	for (uint64_t at = to_word(address); at < end;) {
		const Region* const r = g_regions.at_or_after(at);
		if (r == nullptr || r->start > at) {
			return ENOMEM;
		}
		const uint64_t to = r->end() < end ? r->end() : end;
		if (r->backing->file == nullptr && !r->backing->copy) {
			if (const int e =
			        discard(*r->backing, r->first + (at - r->start) / kPage, (to - at) / kPage);
			    e != 0) {
				return e;
			}
		}
		at = to;
	}
	return 0;
}

} // namespace

int kaos::root::map_anonymous(size_t size, int prot, void*& out)
{
	uint64_t at = 0;
	Parts parts;
	int r = new_memory(round_pages(size), parts);
	if (r == 0) {
		Dead dead;
		const Hold l(g_lock);
		r = map_locked(0, round_pages(size), prot, false, parts, at, dead);
	}
	out = reinterpret_cast<void*>(at);
	return r;
}

extern "C" {

void* mmap(void* hint, size_t size, int prot, int flags, int fd, off_t offset) noexcept
{
	const int sharing = flags & (MAP_SHARED | MAP_PRIVATE);
	const bool fixed = (flags & MAP_FIXED) != 0;
	int r = bad_prot(prot);
	if (size == 0 || (sharing != MAP_SHARED && sharing != MAP_PRIVATE) ||
	    (fixed && !whole_pages(hint, size))) {
		r = EINVAL;
	} else if (r == 0 && size > UINT64_MAX - kPage) {
		r = ENOMEM;
	}
	uint64_t at = 0;
	const Critical whole; // a kill would leave the parts to nobody
	Parts parts;
	if (r == 0) {
		r = (flags & MAP_ANON) != 0
		        ? new_memory(round_pages(size), parts)
		        : parts_of_file(fd, offset, round_pages(size), prot, sharing == MAP_SHARED, parts);
	}
	if (r == 0) {
		Dead dead;
		const Hold l(g_lock);
		r = map_locked(to_word(hint) / kPage * kPage, round_pages(size), prot, fixed, parts, at,
		               dead);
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
	Dead dead;
	const Hold l(g_lock);
	if (!g_regions.reserve()) {
		return fail(ENOMEM);
	}
	clear(to_word(address), to_word(address) + round_pages(size) * kPage, dead);
	return 0;
}

int mprotect(void* address, size_t size, int prot) noexcept
{
	int r = bad_prot(prot);
	if (!whole_pages(address, size)) {
		r = EINVAL;
	}
	const uint64_t start = to_word(address), end = start + round_pages(size) * kPage;
	if (r == 0 && (prot & PROT_WRITE) != 0) {
		r = make_writable(start, end);
	}
	if (r == 0) {
		Dead dead;
		const Hold l(g_lock);
		r = protect(start, end, prot, dead);
	}
	return r == 0 ? 0 : fail(r);
}

int msync(void* address, size_t size, int flags) noexcept
{
	if (!whole_pages(address, size) || (flags & ~(MS_ASYNC | MS_SYNC | MS_INVALIDATE)) != 0) {
		return fail(EINVAL);
	}
	// MS_SYNC is no bit. With MS_ASYNC there is nothing to begin: the server's next commit finds
	// what was stored.
	const uint64_t at = to_word(address);
	const int r = sync_range(at, at + round_pages(size) * kPage, (flags & MS_ASYNC) == 0);
	return r == 0 ? 0 : fail(r);
}

int madvise(void* address, size_t size, int advice) noexcept
{
	const int r = advise(address, size, advice);
	return r == 0 ? 0 : fail(r);
}

// This one changes no contents, whatever the advice.
int posix_madvise(void* address, size_t size, int advice) noexcept
{
	return bad_advice(address, size, advice) ? EINVAL : 0;
}

} // extern "C"
