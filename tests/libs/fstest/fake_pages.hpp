// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A kernel for the page cache's tests (LLD-06.8 §8). Each memory is a piece of this process's
// addresses in which only the pages that were supplied can be touched: a touch of another one is
// what would take a whole volume away, and it ends the test with a line that says so. A test
// stores into a page as a program with a mapping would.
#pragma once

#include <csignal>
#include <cstdio>
#include <cstring>
#include <kaos/fsserver/pages.hpp>
#include <map>
#include <set>
#include <sys/mman.h>
#include <unistd.h>

namespace kaos::test {

class FakePages final : public fsserver::PageKernel
{
  public:
	struct Memory {
		uint8_t* at = nullptr;
		uint64_t max = 0, pages = 0, value = 0;
		uint64_t maps = 0, others = 0; // the cache's windows; a test's mappings and handles
		std::set<uint64_t> there, dirty;
	};
	uint64_t supplies = 0, discards = 0, scans = 0;
	uint64_t fail_supplies = 0; // so many of the next ones find no memory

	FakePages()
	{
		struct sigaction sa{};
		sa.sa_sigaction = touched;
		sa.sa_flags = SA_SIGINFO;
		(void)sigaction(SIGSEGV, &sa, nullptr);
	}
	~FakePages() override
	{
		for (auto& [handle, m] : memories_) {
			(void)munmap(m.at, m.max * fsserver::kPageBytes);
		}
	}
	FakePages(const FakePages&) = delete;
	FakePages& operator=(const FakePages&) = delete;

	uint64_t create(uint64_t max, uint64_t value) override
	{
		void* const at = mmap(nullptr, max * fsserver::kPageBytes, PROT_NONE,
		                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
		if (at == MAP_FAILED) {
			return 0;
		}
		memories_[next_] = {.at = static_cast<uint8_t*>(at), .max = max, .value = value};
		return next_++;
	}
	void close(uint64_t memory) override
	{
		Memory& m = memories_.at(memory);
		(void)munmap(m.at, m.max * fsserver::kPageBytes);
		memories_.erase(memory);
	}
	bool resize(uint64_t memory, uint64_t pages) override
	{
		Memory& m = memories_.at(memory);
		if (pages > m.max) {
			return false;
		}
		while (!m.there.empty() && *m.there.rbegin() >= pages) {
			drop(m, *m.there.rbegin());
		}
		m.pages = pages;
		return true;
	}
	std::span<uint8_t> scratch() override { return scratch_; }
	bool supply(uint64_t memory, uint64_t first, uint64_t scratch_first, uint64_t pages) override
	{
		Memory& m = memories_.at(memory);
		if (first + pages > m.pages) {
			std::printf("FAKE: a supply behind the memory's end\n");
			return false;
		}
		if (fail_supplies != 0) {
			fail_supplies--;
			return false;
		}
		supplies++;
		for (uint64_t i = 0; i < pages; i++) {
			if (m.there.insert(first + i).second) {
				uint8_t* const page = m.at + (first + i) * fsserver::kPageBytes;
				(void)mprotect(page, fsserver::kPageBytes, PROT_READ | PROT_WRITE);
				std::memcpy(page, scratch_ + (scratch_first + i) * fsserver::kPageBytes,
				            fsserver::kPageBytes);
			}
		}
		return true;
	}
	bool discard(uint64_t memory, uint64_t first, uint64_t pages, uint64_t& kept) override
	{
		Memory& m = memories_.at(memory);
		if (pages == 0 || first + pages > m.pages) {
			return false;
		}
		discards++;
		kept = 0;
		for (uint64_t i = first; i < first + pages; i++) {
			if (m.dirty.contains(i)) {
				kept++;
			} else if (m.there.contains(i)) {
				drop(m, i);
			}
		}
		return true;
	}
	bool scan(uint64_t memory, uint64_t first, uint64_t pages, uint32_t kind, bool clear,
	          uint64_t* bits, uint64_t& refs) override
	{
		Memory& m = memories_.at(memory);
		if (pages == 0 || pages > 512 || first + pages > m.pages) {
			return false;
		}
		scans++;
		for (uint64_t i = 0; i < (pages + 63) / 64; i++) {
			bits[i] = 0;
		}
		for (uint64_t i = 0; kind == Dirty && i < pages; i++) {
			if (m.dirty.contains(first + i)) {
				bits[i / 64] |= uint64_t{1} << (i % 64);
				if (clear) {
					m.dirty.erase(first + i);
				}
			}
		}
		refs = 1 + m.maps + m.others;
		return true;
	}
	uint64_t share(uint64_t memory, bool /*write*/) override
	{
		memories_.at(memory).others++;
		return memory;
	}
	uint8_t* map(uint64_t memory, uint64_t first, uint64_t pages) override
	{
		Memory& m = memories_.at(memory);
		if (first + pages > m.max) {
			return nullptr;
		}
		m.maps++;
		mapped_[m.at + first * fsserver::kPageBytes] = memory;
		return m.at + first * fsserver::kPageBytes;
	}
	void unmap(uint8_t* at, uint64_t /*pages*/) override
	{
		memories_.at(mapped_.at(at)).maps--;
		mapped_.erase(at);
	}

	// The tests' side: what a program with the memory does.
	Memory* by_value(uint64_t value)
	{
		for (auto& [handle, m] : memories_) {
			if (m.value == value) {
				return &m;
			}
		}
		return nullptr;
	}
	Memory& at(uint64_t memory) { return memories_.at(memory); }
	// A store through a mapping. False: the page is not there (a fault for the pager), or
	// behind the memory's end (a bus error).
	static bool store(Memory& m, uint64_t page, std::size_t at, uint8_t value)
	{
		if (page >= m.pages || !m.there.contains(page)) {
			return false;
		}
		m.at[page * fsserver::kPageBytes + at] = value;
		m.dirty.insert(page);
		return true;
	}
	static bool load(const Memory& m, uint64_t page, std::size_t at, uint8_t& value)
	{
		if (page >= m.pages || !m.there.contains(page)) {
			return false;
		}
		value = m.at[page * fsserver::kPageBytes + at];
		return true;
	}
	std::size_t memories() const { return memories_.size(); }

  private:
	static void drop(Memory& m, uint64_t page)
	{
		uint8_t* const at = m.at + page * fsserver::kPageBytes;
		(void)madvise(at, fsserver::kPageBytes, MADV_DONTNEED);
		(void)mprotect(at, fsserver::kPageBytes, PROT_NONE);
		m.there.erase(page);
		m.dirty.erase(page);
	}
	static void touched(int, siginfo_t*, void*)
	{
		static const char text[] = "\nFAIL fake_pages: a touch of a page that is not there\n";
		(void)!write(1, text, sizeof text - 1);
		_exit(1);
	}

	std::map<uint64_t, Memory> memories_;
	std::map<uint8_t*, uint64_t> mapped_;
	uint64_t next_ = 1;
	alignas(4096) uint8_t scratch_[fsserver::kScratchPages * fsserver::kPageBytes]{};
};

} // namespace kaos::test
