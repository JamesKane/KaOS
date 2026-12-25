// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// libroot's table of descriptors (LLD-10.1 §3.1, §8 `fd.table`) against a map.
#include "fd/table.hpp"

#include <algorithm>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <vector>

namespace {

struct File {
	uint32_t refs = 1;
	bool closed = false;
};
constexpr uint32_t kMax = 256; // four chunks: small enough to be full
using Table = kaos::root::FdTable<File, std::mutex, std::lock_guard<std::mutex>, kMax>;

std::vector<std::unique_ptr<Table::Chunk>> g_chunks;
bool g_memory = true;
Table::Chunk* more()
{
	return g_memory ? g_chunks.emplace_back(std::make_unique<Table::Chunk>()).get() : nullptr;
}
void drop(File* file)
{
	if (file != nullptr && Table::drop(*file)) {
		file->closed = true;
	}
}

} // namespace

KTEST_CASE(fd, table)
{
	g_chunks.clear();
	g_memory = true;
	std::mt19937_64 rng(kt_.seed + 1);
	Table table;
	std::vector<std::unique_ptr<File>> files;
	std::map<int, std::pair<File*, uint32_t>> model;
	const auto lowest = [&](int from) {
		while (model.contains(from)) {
			from++;
		}
		return from;
	};
	unsigned full = 0;
	for (unsigned step = 0; step < 60'000; step++) {
		// By turns more is opened and more is closed, so that it is full and empty some times.
		const bool grows = step / 3000 % 2 == 0;
		const int some = int(rng() % (kMax + 20)) - 10;
		const uint32_t flags = uint32_t(rng() % 2);
		const uint64_t what = rng() % 10;
		if (what < (grows ? 6U : 2U)) { // open, or F_DUPFD with a lowest number
			const int from = rng() % 4 == 0 ? std::max(some, 0) : 0;
			File* const file = files.emplace_back(std::make_unique<File>()).get();
			const int want = lowest(from);
			const int got = table.add(file, flags, uint32_t(from), more);
			if (want >= int(kMax)) {
				full++;
				REQUIRE(got == kaos::root::kTooManyFds);
				drop(file);
			} else {
				REQUIRE(got == want);
				model[got] = {file, flags};
			}
		} else if (what == 6) { // dup2
			if (model.empty()) {
				continue;
			}
			File* const file = table.find(model.begin()->first);
			REQUIRE(file == model.begin()->second.first);
			File* was = nullptr;
			const int got = table.put(some, file, flags, was, more);
			if (some < 0 || some >= int(kMax)) {
				REQUIRE(got == kaos::root::kNoSuchFd);
				drop(file);
			} else {
				REQUIRE(got == some && was == (model.contains(some) ? model[some].first : nullptr));
				model[some] = {file, flags};
				drop(was);
			}
		} else if (what == 7) {
			uint32_t is = 9;
			File* const file = table.find(some, &is);
			REQUIRE((file != nullptr) == model.contains(some));
			REQUIRE(file == nullptr || (file == model[some].first && is == model[some].second));
			drop(file);
			REQUIRE(table.set_flags(some, flags) == model.contains(some));
			if (model.contains(some)) {
				model[some].second = flags;
			}
		} else {
			File* const file = table.remove(some);
			REQUIRE(file == (model.contains(some) ? model[some].first : nullptr));
			model.erase(some);
			drop(file);
		}
	}
	CHECK(full > 0 && g_chunks.size() == kMax / Table::kEntries);
	// What is open, in order; and each file is closed when its last number is, not before.
	auto want = model.begin();
	File* file = nullptr;
	uint32_t flags = 0;
	for (int fd = table.next(0, file, flags); fd >= 0; fd = table.next(fd + 1, file, flags)) {
		REQUIRE(want != model.end() && want->first == fd && want->second.first == file &&
		        want->second.second == flags);
		drop(file);
		want++;
	}
	CHECK(want == model.end());
	for (const auto& f : files) {
		const auto uses = std::ranges::count_if(
		    model, [&](const auto& entry) { return entry.second.first == f.get(); });
		REQUIRE(f->refs == uint32_t(uses) && f->closed == (uses == 0));
	}
}

KTEST_CASE(fd, no_memory)
{
	g_chunks.clear();
	Table table;
	File file, *was = nullptr;
	g_memory = false;
	CHECK(table.add(&file, 0, 0, more) == kaos::root::kNoMemoryForFds);
	CHECK(table.put(70, &file, 0, was, more) == kaos::root::kNoMemoryForFds && was == nullptr);
	g_memory = true;
	CHECK(table.add(&file, 0, 0, more) == 0 && file.refs == 1);
}
