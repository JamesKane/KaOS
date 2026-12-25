// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.8: the page cache. The rule that all of it keeps: a page is touched only while its bit
// in `there` is set; the bit is cleared before the kernel is asked to let the page go, and set
// after the kernel has taken it.
#include <algorithm>
#include <bit>
#include <cstring>
#include <kaos/fsserver/pages.hpp>

namespace kaos::fsserver {

// The control `refs-ignored`: as if a closed fid were the end of its mappings.
#if defined(KAOS_CACHE_FLAW_REFS_IGNORED)
constexpr bool kRefsIgnored = true;
#else
constexpr bool kRefsIgnored = false;
#endif
namespace {

constexpr uint32_t kNone = ~uint32_t{0};

bool bit(const uint64_t* words, uint64_t i)
{
	return (words[i / 64] >> (i % 64) & 1) != 0;
}
void set(uint64_t* words, uint64_t i)
{
	words[i / 64] |= uint64_t{1} << (i % 64);
}
void clear(uint64_t* words, uint64_t i)
{
	words[i / 64] &= ~(uint64_t{1} << (i % 64));
}
uint64_t pages_of(uint64_t bytes)
{
	return (bytes + kPageBytes - 1) / kPageBytes;
}

} // namespace

PageCache::PageCache(PageKernel& kernel, const CacheOptions& options)
    : kernel_(kernel), options_(options)
{
}

PageCache::~PageCache()
{
	for (auto& [ino, f] : files_) {
		for (auto& [number, c] : f.chunks) {
			if (c.window != kNone) {
				kernel_.unmap(windows_[c.window].at, kChunkPages);
			}
		}
		for (const Segment& s : f.segments) {
			if (s.memory != 0) {
				kernel_.close(s.memory);
			}
		}
	}
}

PageCache::File* PageCache::get(uint64_t ino)
{
	const auto it = files_.find(ino);
	return it == files_.end() ? nullptr : &it->second;
}
const PageCache::File* PageCache::get(uint64_t ino) const
{
	const auto it = files_.find(ino);
	return it == files_.end() ? nullptr : &it->second;
}

PageCache::File& PageCache::make(uint64_t ino)
{
	const auto [it, fresh] = files_.try_emplace(ino);
	File& f = it->second;
	if (fresh) {
		f.ino = ino;
		do {
			f.number = next_number_++ & 0x3FFFFFFF;
		} while (f.number == 0 ||
		         badges_.contains(uint64_t{options_.generation} << 32 | uint64_t{f.number} << 2));
		// Its first segment's value is taken at once, so that no other file gets the number.
		badges_[uint64_t{options_.generation} << 32 | uint64_t{f.number} << 2] = {ino, 0};
	}
	return f;
}

void PageCache::tally(File& f, uint64_t come, uint64_t gone)
{
	there_ += come - gone;
	f.used += come - gone;
	exposed_ += f.write_mapped ? come - gone : 0;
}

PageCache::Segment* PageCache::segment(File& f, uint32_t number, bool create)
{
	if (f.segments.size() <= number) {
		if (!create) {
			return nullptr;
		}
		f.segments.resize(number + 1);
	}
	Segment& s = f.segments[number];
	if (s.memory == 0) {
		if (!create) {
			return nullptr;
		}
		uint64_t value = uint64_t{options_.generation} << 32 | uint64_t{f.number} << 2 | number;
		if (number > 2) { // a record of its own
			do {
				value = uint64_t{options_.generation} << 32 |
				        uint64_t{next_number_++ & 0x3FFFFFFF} << 2 | 3;
			} while (badges_.contains(value));
		}
		s.memory = kernel_.create(segment_pages(number), value);
		if (s.memory == 0) {
			broken_ = true;
			return nullptr;
		}
		badges_[value] = {f.ino, number};
	}
	return &s;
}

bool PageCache::cover(File& f, uint64_t page)
{
	const uint32_t number = segment_of(page);
	Segment* const s = segment(f, number, true);
	if (s == nullptr) {
		return false;
	}
	const uint64_t need = page - segment_first(number) + 1;
	if (s->pages < need) {
		if (!kernel_.resize(s->memory, need)) {
			broken_ = true;
			return false;
		}
		s->pages = need;
	}
	return true;
}

// A mapped file's memory has the file's size, so that a touch behind its end is a bus error and
// one before it comes to the pager. A segment that somebody may have keeps one page, for the
// kernel only tells of a memory's references with a page of it.
void PageCache::fit(File& f)
{
	const uint64_t all = pages_of(f.bytes);
	for (uint32_t i = 0; i < f.segments.size(); i++) {
		Segment& s = f.segments[i];
		if (s.memory == 0) {
			continue;
		}
		const uint64_t first = segment_first(i);
		uint64_t want = all <= first ? 0 : std::min(all - first, segment_pages(i));
		want = std::max<uint64_t>(want, 1);
		if (want > s.pages) {
			if (!kernel_.resize(s.memory, want)) {
				broken_ = true;
				return;
			}
			s.pages = want;
		}
	}
}

uint8_t* PageCache::window(File& f, uint64_t number, Chunk& c)
{
	if (c.window != kNone) {
		windows_[c.window].lru = ++tick_;
		return windows_[c.window].at;
	}
	uint32_t slot = kNone;
	for (uint32_t i = 0; i < windows_.size() && slot == kNone; i++) {
		if (windows_[i].at == nullptr) {
			slot = i;
		}
	}
	if (slot == kNone && windows_.size() < options_.windows) {
		slot = uint32_t(windows_.size());
		windows_.emplace_back();
	}
	if (slot == kNone) { // the one that was used longest ago
		slot = 0;
		for (uint32_t i = 1; i < windows_.size(); i++) {
			if (windows_[i].lru < windows_[slot].lru) {
				slot = i;
			}
		}
		File& other = files_.at(windows_[slot].ino);
		unwindow(other, windows_[slot].chunk, other.chunks.at(windows_[slot].chunk));
	}
	const uint32_t in = segment_of(number * kChunkPages);
	Segment& s = f.segments[in];
	uint8_t* const at =
	    kernel_.map(s.memory, number * kChunkPages - segment_first(in), kChunkPages);
	if (at == nullptr) {
		broken_ = true;
		return nullptr;
	}
	s.windows++;
	counters_.windows++;
	windows_[slot] = {.at = at, .ino = f.ino, .chunk = number, .lru = ++tick_};
	c.window = slot;
	return at;
}

void PageCache::unwindow(File& f, uint64_t number, Chunk& c)
{
	if (c.window == kNone) {
		return;
	}
	kernel_.unmap(windows_[c.window].at, kChunkPages);
	windows_[c.window] = {};
	c.window = kNone;
	f.segments[segment_of(number * kChunkPages)].windows--;
}

bool PageCache::supply(File& f, uint64_t page)
{
	if (!cover(f, page)) {
		return false;
	}
	const uint32_t in = segment_of(page);
	const Segment& s = f.segments[in];
	if (!kernel_.supply(s.memory, page - segment_first(in), 0, 1)) {
		(void)trim_now(256, true); // §4.6: discard, then once more
		if (!kernel_.supply(s.memory, page - segment_first(in), 0, 1)) {
			broken_ = true;
			return false;
		}
	}
	Chunk& c = f.chunks[page / kChunkPages];
	set(c.there, page % kChunkPages);
	c.used++;
	c.lru = ++tick_;
	tally(f, 1, 0);
	counters_.supplies++;
	return true;
}

bool PageCache::has(uint64_t ino, uint64_t page) const
{
	const File* const f = get(ino);
	if (f == nullptr) {
		return false;
	}
	const auto it = f->chunks.find(page / kChunkPages);
	return it != f->chunks.end() && bit(it->second.there, page % kChunkPages);
}

void PageCache::read(uint64_t ino, uint64_t page, std::span<uint8_t> to)
{
	File* const f = get(ino);
	const auto it =
	    f != nullptr ? f->chunks.find(page / kChunkPages) : std::map<uint64_t, Chunk>::iterator{};
	uint8_t* const at =
	    f != nullptr && it != f->chunks.end() && bit(it->second.there, page % kChunkPages)
	        ? window(*f, it->first, it->second)
	        : nullptr;
	if (at == nullptr) {
		std::memset(to.data(), 0, to.size());
		return;
	}
	it->second.lru = ++tick_;
	std::memcpy(to.data(), at + page % kChunkPages * kPageBytes, to.size());
}

void PageCache::fill(uint64_t ino, uint64_t page, std::span<const uint8_t> from)
{
	if (has(ino, page)) {
		return;
	}
	const std::span<uint8_t> scratch = kernel_.scratch();
	std::memcpy(scratch.data(), from.data(), std::min<std::size_t>(from.size(), kPageBytes));
	if (from.size() < kPageBytes) {
		std::memset(scratch.data() + from.size(), 0, kPageBytes - from.size());
	}
	(void)supply(make(ino), page);
}

// The page is dirty, or held, or both: it cannot go. `dirty`: which of the two it has become.
void PageCache::pin(File& f, Chunk& c, uint64_t i, bool dirty)
{
	const bool was = bit(c.dirty, i) || bit(c.held, i);
	if (dirty && !bit(c.dirty, i)) {
		set(c.dirty, i);
		f.dirty++;
	}
	if (!dirty && !bit(c.held, i)) {
		set(c.held, i);
		f.held++;
	}
	if (!was) {
		dirty_++;
	}
}

bool PageCache::write(uint64_t ino, uint64_t page, std::size_t at, std::span<const uint8_t> from)
{
	File& f = make(ino);
	const uint64_t i = page % kChunkPages;
	if (!has(ino, page)) {
		// §4.4: the bytes come with the page, and the rest of it is zero.
		const std::span<uint8_t> scratch = kernel_.scratch();
		std::memset(scratch.data(), 0, kPageBytes);
		std::memcpy(scratch.data() + at, from.data(), from.size());
		if (!supply(f, page)) {
			return false;
		}
	} else {
		Chunk& c = f.chunks.at(page / kChunkPages);
		uint8_t* const w = window(f, page / kChunkPages, c);
		if (w == nullptr) {
			return false;
		}
		std::memcpy(w + i * kPageBytes + at, from.data(), from.size());
		c.lru = ++tick_;
	}
	Chunk& c = f.chunks.at(page / kChunkPages);
	const bool was = bit(c.dirty, i);
	pin(f, c, i, true);
	return !was;
}

// §4.5: what a mapping has stored into is dirty, and the kernel's mark is cleared before any
// copy is made.
bool PageCache::scan_dirty(File& f)
{
	bool found = false;
	for (auto& [number, c] : f.chunks) {
		if (c.used == 0) {
			continue;
		}
		const uint32_t in = segment_of(number * kChunkPages);
		const Segment& s = f.segments[in];
		const uint64_t first = number * kChunkPages - segment_first(in);
		if (first >= s.pages) {
			continue;
		}
		uint64_t bits[8]{}, refs = 0;
		counters_.scans++;
		if (!kernel_.scan(s.memory, first, std::min(kChunkPages, s.pages - first),
		                  PageKernel::Dirty, true, bits, refs)) {
			continue;
		}
		for (uint64_t i = 0; i < kChunkPages; i++) {
			if (bit(bits, i) && bit(c.there, i) && !bit(c.dirty, i)) {
				pin(f, c, i, true);
				found = true;
			}
		}
	}
	return found;
}

void PageCache::dirty_nodes(std::vector<uint64_t>& inos)
{
	for (const uint64_t ino : mapped_) {
		File& f = files_.at(ino);
		if (f.write_mapped) {
			(void)scan_dirty(f);
		}
	}
	for (const auto& [ino, f] : files_) {
		if (f.dirty != 0) {
			inos.push_back(ino);
		}
	}
	std::sort(inos.begin(), inos.end());
}

void PageCache::dirty_runs(uint64_t ino, std::vector<PageRun>& runs)
{
	const File* const f = get(ino);
	if (f == nullptr) {
		return;
	}
	for (const auto& [number, c] : f->chunks) {
		for (uint64_t i = 0; i < kChunkPages; i++) {
			if (!bit(c.dirty, i)) {
				continue;
			}
			const uint64_t page = number * kChunkPages + i;
			if (!runs.empty() && runs.back().first + runs.back().pages == page) {
				runs.back().pages++;
			} else {
				runs.push_back({.first = page, .pages = 1});
			}
		}
	}
}

void PageCache::copy(uint64_t ino, uint64_t page, std::span<uint8_t> to, uint64_t txn)
{
	counters_.copies++;
	File& f = files_.at(ino);
	Chunk& c = f.chunks.at(page / kChunkPages);
	const uint64_t i = page % kChunkPages;
	const uint8_t* const w = window(f, page / kChunkPages, c);
	if (w == nullptr) {
		return;
	}
	const uint8_t* const from = w + i * kPageBytes;
	std::memcpy(to.data(), from, kPageBytes / 2);
	if (mid_copy != nullptr) {
		mid_copy(mid_copy_self);
	}
	std::memcpy(to.data() + kPageBytes / 2, from + kPageBytes / 2, kPageBytes / 2);
#if defined(KAOS_CACHE_FLAW_SCAN_LATE)
	// The control: the mark is cleared after the copy, and with it a store that the copy missed.
	if (f.write_mapped) {
		const uint32_t in = segment_of(page);
		uint64_t bits[8]{}, refs = 0;
		(void)kernel_.scan(f.segments[in].memory, page - segment_first(in), 1, PageKernel::Dirty,
		                   true, bits, refs);
	}
#endif
	const bool was = bit(c.dirty, i) || bit(c.held, i);
	if (bit(c.dirty, i)) {
		clear(c.dirty, i);
		f.dirty--;
	}
	// It stays until its transaction is durable: if that must be written again, from here.
	if (!bit(c.held, i)) {
		set(c.held, i);
		f.held++;
	}
	if (!was) {
		dirty_++;
	}
	c.last_txn = std::max(c.last_txn, txn);
	holding_.insert(ino);
}

void PageCache::durable(uint64_t txn)
{
	for (auto it = holding_.begin(); it != holding_.end();) {
		File* const f = get(*it);
		if (f == nullptr) {
			it = holding_.erase(it);
			continue;
		}
		for (auto& [number, c] : f->chunks) {
			if (c.last_txn > txn) {
				continue;
			}
			for (uint64_t i = 0; i < kChunkPages; i++) {
				if (bit(c.held, i)) {
					clear(c.held, i);
					f->held--;
					if (!bit(c.dirty, i)) {
						dirty_--;
					}
				}
			}
		}
		it = f->held == 0 ? holding_.erase(it) : std::next(it);
	}
}

void PageCache::redirty(uint64_t txn)
{
	for (const uint64_t ino : holding_) {
		File* const f = get(ino);
		if (f == nullptr) {
			continue;
		}
		for (auto& [number, c] : f->chunks) {
			if (c.last_txn < txn) {
				continue;
			}
			for (uint64_t i = 0; i < kChunkPages; i++) {
				if (bit(c.held, i) && !bit(c.dirty, i)) {
					set(c.dirty, i);
					f->dirty++;
				}
			}
		}
	}
}

void PageCache::drop_from(uint64_t ino, uint64_t page)
{
	File* const f = get(ino);
	if (f == nullptr) {
		return;
	}
	// §4.8: the bits first, then the kernel takes the pages out of everything.
	for (auto it = f->chunks.lower_bound(page / kChunkPages); it != f->chunks.end();) {
		Chunk& c = it->second;
		const uint64_t from = it->first * kChunkPages >= page ? 0 : page % kChunkPages;
		for (uint64_t i = from; i < kChunkPages; i++) {
			if (bit(c.dirty, i) || bit(c.held, i)) {
				dirty_--;
			}
			if (bit(c.dirty, i)) {
				clear(c.dirty, i);
				f->dirty--;
			}
			if (bit(c.held, i)) {
				clear(c.held, i);
				f->held--;
			}
			if (bit(c.there, i)) {
				clear(c.there, i);
				c.used--;
				tally(*f, 0, 1);
			}
		}
		if (c.used == 0) {
			unwindow(*f, it->first, c);
			it = f->chunks.erase(it);
		} else {
			++it;
		}
	}
	for (uint32_t i = 0; i < f->segments.size(); i++) {
		Segment& s = f->segments[i];
		const uint64_t first = segment_first(i);
		const uint64_t keep = page <= first ? 0 : std::min(page - first, segment_pages(i));
		if (s.memory != 0 && keep < s.pages) {
			if (!kernel_.resize(s.memory, keep)) {
				broken_ = true;
			}
			s.pages = keep;
		}
	}
	f->bytes = std::min(f->bytes, page * kPageBytes);
	if (f->mapped) {
		fit(*f);
	} else if (page == 0) {
		forget(ino);
	}
}

void PageCache::resized(uint64_t ino, uint64_t old_bytes, uint64_t new_bytes)
{
	File* const f = get(ino);
	if (f == nullptr) {
		return;
	}
#if !defined(KAOS_CACHE_FLAW_NO_ZEROS)
	const uint64_t page = old_bytes / kPageBytes, at = old_bytes % kPageBytes;
	if (new_bytes > old_bytes && at != 0 && has(ino, page)) {
		// §4.4: a mapping could have left something behind the old end.
		Chunk& c = f->chunks.at(page / kChunkPages);
		uint8_t* const w = window(*f, page / kChunkPages, c);
		if (w != nullptr) {
			uint8_t* const tail = w + page % kChunkPages * kPageBytes + at;
			if (std::any_of(tail, tail + (kPageBytes - at), [](uint8_t b) { return b != 0; })) {
				std::memset(tail, 0, kPageBytes - at);
			}
		}
	}
#else
	(void)old_bytes;
#endif
	if (f->mapped) {
		f->bytes = new_bytes;
		fit(*f);
	}
}

uint64_t PageCache::memory(uint64_t ino, uint64_t page, uint64_t bytes, bool write, uint64_t& first,
                           uint64_t& pages)
{
	File& f = make(ino);
	const uint32_t in = segment_of(page);
	Segment* const s = segment(f, in, true);
	if (s == nullptr) {
		return 0;
	}
	f.mapped = true;
	if (write && !f.write_mapped) {
		f.write_mapped = true;
		exposed_ += f.used;
	}
	f.bytes = bytes;
	mapped_.insert(ino);
	fit(f);
	first = segment_first(in);
	pages = s->pages;
	return broken_ ? 0 : s->memory;
}

bool PageCache::mapped(uint64_t ino) const
{
	const File* const f = get(ino);
	return f != nullptr && f->mapped;
}
bool PageCache::unstable(uint64_t ino) const
{
	const File* const f = get(ino);
	return f != nullptr && f->write_mapped;
}

bool PageCache::find(uint64_t value, uint64_t& ino, uint64_t& first_page) const
{
	const auto it = badges_.find(value);
	if (it == badges_.end()) {
		return false;
	}
	ino = it->second.first;
	first_page = segment_first(it->second.second);
	return true;
}

void PageCache::collect(std::vector<uint64_t>& stored, std::vector<uint64_t>& ended)
{
	for (auto it = mapped_.begin(); it != mapped_.end();) {
		const uint64_t ino = *it;
		File& f = files_.at(ino);
		// §4.7: the references first. When nobody else has the memory, nobody can get it but
		// from here, and the scan that follows is the last one that can find anything.
		bool others = false;
		for (const Segment& s : f.segments) {
			uint64_t bits[8]{}, refs = 0;
			if (s.memory == 0) {
				continue;
			}
			counters_.scans++;
			if (!kernel_.scan(s.memory, 0, 1, PageKernel::Dirty, false, bits, refs) ||
			    refs > 1 + s.windows) {
				others = true;
			}
		}
		others = others && !kRefsIgnored;
		if (f.write_mapped && scan_dirty(f)) {
			stored.push_back(ino);
		}
		if (others) {
			++it;
			continue;
		}
		if (f.write_mapped) {
			ended.push_back(ino);
		}
		exposed_ -= f.write_mapped ? f.used : 0;
		f.mapped = f.write_mapped = false;
		it = mapped_.erase(it);
		if (f.chunks.empty()) {
			forget(ino);
		}
	}
}

// One chunk's clean pages go. The number that went.
uint64_t PageCache::discard(File& f, uint64_t number, bool all)
{
	Chunk& c = f.chunks.at(number);
	const uint32_t in = segment_of(number * kChunkPages);
	const Segment& s = f.segments[in];
	const uint64_t first = number * kChunkPages - segment_first(in);
	const uint64_t count = first < s.pages ? std::min(kChunkPages, s.pages - first) : 0;
	uint64_t bits[8]{}, refs = 0;
	// The kernel has marked what the server itself stored through its window, and keeps what is
	// marked. The server's own `dirty` knows better (§4.4); a mapping's stores are found here.
	counters_.scans++;
	if (count != 0 && kernel_.scan(s.memory, first, count, PageKernel::Dirty, true, bits, refs) &&
	    f.write_mapped) {
		for (uint64_t i = 0; i < kChunkPages; i++) {
			if (bit(bits, i) && bit(c.there, i) && !bit(c.dirty, i)) {
				pin(f, c, i, true);
			}
		}
	}
	if (f.mapped && !all && count != 0) {
		// The hand: used since the last round, so not this time.
		uint64_t used[8]{};
		counters_.scans++;
		(void)kernel_.scan(s.memory, first, count, PageKernel::Accessed, true, used, refs);
		bool any = false;
		for (unsigned w = 0; w < 8; w++) {
			any = any || (used[w] & c.there[w]) != 0;
		}
		if (any) {
			c.lru = ++tick_;
			return 0;
		}
	}
#if defined(KAOS_CACHE_FLAW_TRUST_KERNEL)
	// The control: the kernel's mark is to keep what was written, and the server has none.
	for (uint64_t i = 0; i < kChunkPages; i++) {
		if (bit(c.dirty, i) || bit(c.held, i)) {
			dirty_--;
		}
		if (bit(c.dirty, i)) {
			clear(c.dirty, i);
			f.dirty--;
		}
		if (bit(c.held, i)) {
			clear(c.held, i);
			f.held--;
		}
	}
#endif
	// §4.4: never a page that is dirty or held, whatever the kernel thinks of it.
	const auto may_go = [&c](uint64_t i) {
		return bit(c.there, i) && !bit(c.dirty, i) && !bit(c.held, i);
	};
	uint64_t gone = 0;
	for (uint64_t i = 0; i < kChunkPages;) {
		if (!may_go(i)) {
			i++;
			continue;
		}
		uint64_t n = 0;
		while (i + n < kChunkPages && may_go(i + n)) {
			n++;
		}
#if defined(KAOS_CACHE_FLAW_THERE_LATE)
		// The control: the pages go, and `there` still has them when the next request comes.
		(void)kernel_.discard(s.memory, first + i, n, refs);
		i += n;
		continue;
#endif
		for (uint64_t k = 0; k < n; k++) {
			clear(c.there, i + k); // §4.2: before the kernel is asked
		}
		uint64_t kept = 0, kept_here = 0;
		counters_.discards++;
		const bool done = kernel_.discard(s.memory, first + i, n, kept);
		if (!done || kept != 0) {
			// A store came between the scan and here: those pages are still there.
			uint64_t still[8]{};
			if (!done ||
			    !kernel_.scan(s.memory, first + i, n, PageKernel::Dirty, false, still, refs)) {
				std::fill(std::begin(still), std::end(still), ~uint64_t{0});
			}
			for (uint64_t k = 0; k < n; k++) {
				if (bit(still, k)) {
					set(c.there, i + k);
					kept_here++;
				}
			}
		}
		gone += n - kept_here;
		i += n;
	}
	c.used -= uint32_t(gone);
	tally(f, 0, gone);
	if (c.used == 0) {
		unwindow(f, number, c);
		f.chunks.erase(number);
	}
	return gone;
}

uint64_t PageCache::trim_now(uint64_t pages, bool all)
{
	struct Candidate {
		uint64_t lru, ino, chunk;
		bool mapped;
	};
	std::vector<Candidate> list;
	for (const auto& [ino, f] : files_) {
		for (const auto& [number, c] : f.chunks) {
			if (c.used != 0 && c.lru <= guard_) {
				list.push_back({c.lru, ino, number, f.mapped});
			}
		}
	}
	// Pages of files that nobody maps go before the others.
	std::sort(list.begin(), list.end(), [](const Candidate& a, const Candidate& b) {
		return a.mapped != b.mapped ? !a.mapped : a.lru < b.lru;
	});
	uint64_t gone = 0;
	for (const Candidate& c : list) {
		if (gone >= pages) {
			break;
		}
		gone += discard(files_.at(c.ino), c.chunk, all);
	}
	if (files_.size() > options_.files_kept) { // §4.9
		std::vector<uint64_t> idle;
		for (const auto& [ino, f] : files_) {
			if (f.chunks.empty() && !f.mapped) {
				idle.push_back(ino);
			}
		}
		for (const uint64_t ino : idle) {
			forget(ino);
		}
	}
	return gone;
}

uint64_t PageCache::trim(uint64_t pages, bool all)
{
	guard_ = tick_;
	return trim_now(pages, all);
}

void PageCache::shed()
{
	const std::vector<uint64_t> inos(mapped_.begin(), mapped_.end());
	for (const uint64_t ino : inos) {
		File& f = files_.at(ino);
		if (!f.write_mapped) {
			continue;
		}
		std::vector<uint64_t> chunks;
		chunks.reserve(f.chunks.size());
		for (const auto& [number, c] : f.chunks) {
			chunks.push_back(number);
		}
		for (const uint64_t number : chunks) {
			(void)discard(f, number, true);
		}
	}
}

void PageCache::balance()
{
	guard_ = tick_;
	if (there_ > options_.budget) {
		const uint64_t want = there_ - options_.budget + 256;
		if (trim_now(want, false) < want && there_ > options_.budget) {
			(void)trim_now(there_ - options_.budget, true);
		}
	} else if (files_.size() > options_.files_kept) {
		(void)trim_now(0, false);
	}
}

void PageCache::forget(uint64_t ino)
{
	File* const f = get(ino);
	if (f == nullptr) {
		return;
	}
	for (auto& [number, c] : f->chunks) {
		unwindow(*f, number, c);
	}
	for (const Segment& s : f->segments) {
		if (s.memory != 0) {
			kernel_.close(s.memory);
		}
	}
	std::erase_if(badges_, [ino](const auto& b) { return b.second.first == ino; });
	tally(*f, 0, f->used);
	holding_.erase(ino);
	mapped_.erase(ino);
	files_.erase(ino);
}

void ReadAhead::read(uint64_t offset, uint64_t length, uint64_t& first, uint64_t& pages)
{
	constexpr uint64_t kFirst = 32, kMost = 256; // 128 KiB, 1 MiB
	const uint64_t end = offset + length, end_page = pages_of(end);
	Reader* r = std::begin(readers_);
	for (Reader& each : readers_) {
#if defined(KAOS_CACHE_FLAW_ONE_READER)
		break; // the control: all of them are one, which goes to and fro
#endif
		if (each.next == offset) {
			r = &each;
			break;
		}
		r = each.used < r->used ? &each : r; // the one that read longest ago makes room
	}
	r->used = ++tick_;
	pages = 0;
	if (offset != r->next) {
		r->size = 0; // any other offset: none
	} else if (r->size == 0) {
		r->size = kFirst;
		first = end_page;
		pages = r->size;
		r->ahead = first + pages;
	} else if (end_page + r->size / 2 >= r->ahead) { // half of what is ahead has been read
		r->size = std::min(r->size * 2, kMost);
		first = std::max(r->ahead, end_page);
		pages = r->size;
		r->ahead = first + pages;
	}
	r->next = end;
}

} // namespace kaos::fsserver
