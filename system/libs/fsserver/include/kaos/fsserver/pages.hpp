// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The page cache (LLD-06.8): the pages of files in a server. Each file has paged memory of the
// kernel's, in segments by size; the server maps it in windows of 2 MiB and touches only pages
// that it has supplied and not discarded, for a pager that touches another gets a bus error.
// One caller at a time. What it asks of the kernel is an interface, so that a test has a kernel
// that stops at a wrong touch.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <unordered_map>
#include <vector>

namespace kaos::fsserver {

inline constexpr uint64_t kPageBytes = 4096, kChunkPages = 512;
inline constexpr uint32_t kScratchPages = 16;
// §4.1: segment 0 has pages 0 to 511, segment 1 those up to 1 GiB, the others 2^27 pages each.
inline constexpr uint64_t kSegment1 = 512, kSegment2 = 262144, kSegmentPages = uint64_t{1} << 27;

constexpr uint32_t segment_of(uint64_t page)
{
	return page < kSegment1   ? 0
	       : page < kSegment2 ? 1
	                          : uint32_t(2 + (page - kSegment2) / kSegmentPages);
}
constexpr uint64_t segment_first(uint32_t segment)
{
	return segment == 0 ? 0 : segment == 1 ? kSegment1 : kSegment2 + (segment - 2) * kSegmentPages;
}
constexpr uint64_t segment_pages(uint32_t segment)
{
	return segment == 0 ? kSegment1 : segment == 1 ? kSegment2 - kSegment1 : kSegmentPages;
}

class PageKernel
{
  public:
	enum : uint32_t { Accessed = 1, Dirty = 2 };
	virtual ~PageKernel() = default;
	// Paged memory that may grow to `max` pages, with no page yet. The pager's badge has the
	// value. 0: there is none.
	virtual uint64_t create(uint64_t max, uint64_t value) = 0;
	virtual void close(uint64_t memory) = 0;
	virtual bool resize(uint64_t memory, uint64_t pages) = 0;
	// kScratchPages pages of the server's own, which supply() takes its bytes from.
	virtual std::span<uint8_t> scratch() = 0;
	// False: no memory. Pages that are there stay as they are.
	virtual bool supply(uint64_t memory, uint64_t first, uint64_t scratch_first,
	                    uint64_t pages) = 0;
	// Clean pages go. `kept`: those that a store has marked since the last scan that cleared.
	virtual bool discard(uint64_t memory, uint64_t first, uint64_t pages, uint64_t& kept) = 0;
	// One kind of mark of up to 512 pages, a bit each. `refs`: the handles and mappings of the
	// memory, everybody's.
	virtual bool scan(uint64_t memory, uint64_t first, uint64_t pages, uint32_t kind, bool clear,
	                  uint64_t* bits, uint64_t& refs) = 0;
	// A handle of the memory for a client: to map it for reading, and for writing if `write`,
	// and for nothing else. 0: none.
	virtual uint64_t share(uint64_t memory, bool write) = 0;
	virtual uint8_t* map(uint64_t memory, uint64_t first, uint64_t pages) = 0;
	virtual void unmap(uint8_t* at, uint64_t pages) = 0;
};

struct PageRun {
	uint64_t first = 0, pages = 0;
};

struct CacheOptions {
	uint64_t budget = 16384;     // pages; beyond it clean ones go
	bool fixed = false;          // set_budget() does nothing (tests)
	uint32_t windows = 4096;     // kWindows
	uint32_t files_kept = 16384; // kFilesKept
	uint32_t generation = 1;     // of the server's start: in each pager badge
};

class PageCache
{
  public:
	PageCache(PageKernel& kernel, const CacheOptions& options);
	~PageCache();
	PageCache(const PageCache&) = delete;
	PageCache& operator=(const PageCache&) = delete;

	// What LLD-06.4's engine asks (PageStore).
	bool has(uint64_t ino, uint64_t page) const;
	void read(uint64_t ino, uint64_t page, std::span<uint8_t> to);
	void fill(uint64_t ino, uint64_t page, std::span<const uint8_t> from); // clean
	// True: the page was not dirty before. One that was not there was zero.
	bool write(uint64_t ino, uint64_t page, std::size_t at, std::span<const uint8_t> from);
	void dirty_nodes(std::vector<uint64_t>& inos);
	void dirty_runs(uint64_t ino, std::vector<PageRun>& runs);
	// The page is clean then, and held until `txn` is durable.
	void copy(uint64_t ino, uint64_t page, std::span<uint8_t> to, uint64_t txn);
	void durable(uint64_t txn);
	void redirty(uint64_t txn); // what is held for it must be written again
	void drop_from(uint64_t ino, uint64_t page);
	// The file's size changes. Growing: what a mapping left behind the old end is zero.
	void resized(uint64_t ino, uint64_t old_bytes, uint64_t new_bytes);

	// §4.7. The memory that has the page, made if need be, for a file of this size. 0: none.
	uint64_t memory(uint64_t ino, uint64_t page, uint64_t bytes, bool write, uint64_t& first,
	                uint64_t& pages);
	bool mapped(uint64_t ino) const;   // somebody may have its memory
	bool unstable(uint64_t ino) const; // and may store into it
	// A pager badge's file. False: it is of another start, or the file is gone.
	bool find(uint64_t value, uint64_t& ino, uint64_t& first_page) const;
	// Before a commit: which mappings are gone (the files whose stores have ended come back in
	// `ended`), and which files a mapping has stored into since the last time.
	void collect(std::vector<uint64_t>& stored, std::vector<uint64_t>& ended);

	// §4.6. As many clean pages as asked for go, the least used first; `all`: also those used
	// since the last round. The number that went. Not during an operation of the engine: it
	// relies on a page that it has just asked about.
	uint64_t trim(uint64_t pages, bool all = false);
	// Between operations: back to the budget, and 1 MiB more.
	void balance();
	void set_budget(uint64_t pages) { options_.budget = options_.fixed ? options_.budget : pages; }
	// Pages that a mapping may store into at any time: those that are there of files that are
	// mapped for writing. The volume keeps room for them.
	uint64_t exposed() const { return exposed_; }
	uint64_t there(uint64_t ino) const
	{
		const File* const f = get(ino);
		return f != nullptr ? f->used : 0;
	}
	void shed(); // those of them that are clean go: a fault brings them back
	uint64_t budget() const { return options_.budget; }
	uint64_t pages() const { return there_; }
	uint64_t dirty() const { return dirty_; } // dirty or held: they cannot go
	uint64_t files() const { return files_.size(); }
	bool broken() const { return broken_; } // the kernel refused what the cache cannot do without

	struct Counters {
		uint64_t supplies = 0, discards = 0, scans = 0, windows = 0, copies = 0;
	};
	const Counters& counters() const { return counters_; }
	// A test's hook, called between a copy's reading of the page and its end.
	void (*mid_copy)(void* self) = nullptr;
	void* mid_copy_self = nullptr;

  private:
	struct Chunk {
		uint64_t there[8]{}, dirty[8]{}, held[8]{};
		uint32_t window = ~uint32_t{0}, used = 0; // `used`: pages there
		uint64_t last_txn = 0, lru = 0;
	};
	struct Segment {
		uint64_t memory = 0, pages = 0, windows = 0;
	};
	struct File {
		uint64_t ino = 0;
		uint32_t number = 0;
		bool mapped = false, write_mapped = false;
		uint64_t bytes = 0;           // of a mapped file
		uint64_t dirty = 0, held = 0; // pages
		uint64_t used = 0;            // pages that are there
		std::vector<Segment> segments;
		std::map<uint64_t, Chunk> chunks;
	};
	struct Window {
		uint8_t* at = nullptr;
		uint64_t ino = 0, chunk = 0, lru = 0;
	};

	File* get(uint64_t ino);
	const File* get(uint64_t ino) const;
	File& make(uint64_t ino);
	Segment* segment(File& f, uint32_t number, bool create);
	bool cover(File& f, uint64_t page); // its segment is there and large enough
	void fit(File& f);                  // a mapped file's segments have its size
	uint8_t* window(File& f, uint64_t number, Chunk& c);
	void unwindow(File& f, uint64_t number, Chunk& c);
	bool supply(File& f, uint64_t page); // from the scratch's first page
	bool scan_dirty(File& f);            // true: a mapping has stored
	uint64_t discard(File& f, uint64_t number, bool all);
	uint64_t trim_now(uint64_t pages, bool all);
	void forget(uint64_t ino);
	void tally(File& f, uint64_t come, uint64_t gone);
	void pin(File& f, Chunk& c, uint64_t bit, bool dirty);

	PageKernel& kernel_;
	CacheOptions options_;
	std::unordered_map<uint64_t, File> files_;
	std::unordered_map<uint64_t, std::pair<uint64_t, uint32_t>> badges_; // value: ino, segment
	std::vector<Window> windows_;
	std::set<uint64_t> mapped_, holding_; // inos
	uint64_t there_ = 0, dirty_ = 0, exposed_ = 0, tick_ = 0, guard_ = 0;
	uint32_t next_number_ = 1;
	bool broken_ = false;
	Counters counters_;
};

// §4.3: reading ahead in one file, for up to kReaders that go through it at the same time. Who
// they are does not matter: a reader is where the next read is expected.
class ReadAhead
{
  public:
	static constexpr unsigned kReaders = 4;
	// A read of [offset, offset + length). The pages to ask for beyond it: none if `pages` is 0.
	void read(uint64_t offset, uint64_t length, uint64_t& first, uint64_t& pages);

  private:
	struct Reader {
		uint64_t next = ~uint64_t{0}; // where the last read ended
		uint64_t ahead = 0;           // the page up to which was asked
		uint64_t size = 0;            // pages of the step
		uint64_t used = 0;
	};
	Reader readers_[kReaders];
	uint64_t tick_ = 0;
};

} // namespace kaos::fsserver
