// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.5 §8, LLD-06.4 §8 `kfs.crash.*`: KFS on the disk that loses power.
#include "crash.hpp"

#include <cstdio>
#include <cstdlib>
#include <kaos/ktest/ktest.hpp>

using namespace kaos::kfs;
using namespace kaos::test;

namespace {

constexpr u64 kUnits = 64 * kMiB / 512;

const std::vector<u8>& base()
{
	static const std::vector<u8> image = fresh_volume(kUnits);
	return image;
}

// The quick run looks at every fifth state and at fewer workloads; KAOS_CRASH_FULL=1, at night,
// at all of them.
bool full()
{
	const char* v = std::getenv("KAOS_CRASH_FULL"); // NOLINT(concurrency-mt-unsafe)
	return v != nullptr && v[0] == '1';
}

bool run_one(kaos::ktest::Context& kt_, const std::vector<Do>& workload,
             const CrashOptions& options, u64& states)
{
	CrashOptions o = options;
	o.stride = full() ? 1 : 5;
	const CrashResult r = crash_check(base(), workload, o);
	states += r.states;
	if (!r.failure.empty()) {
		std::fprintf(stderr, "%s\n", r.failure.c_str());
		CHECK_MSG(false, "a state after a power cut is wrong");
		return false;
	}
	return true;
}

// Sequences that file systems have got wrong (after CrashMonkey's list), on two files and two
// directories. The first three nodes are made and committed first: 2 and 3 directories, 4 a file.
std::vector<std::vector<Do>> written_out()
{
	const std::string small = filler(100, 1), page = filler(5000, 2), big = filler(70000, 3);
	const std::vector<Do> start = {
	    {.kind = Do::Dir, .a = 1, .name = "A"},
	    {.kind = Do::Dir, .a = 1, .name = "B"},
	    {.kind = Do::File, .a = 2, .name = "foo"},
	    {.kind = Do::Write, .a = 4, .b = 0, .data = page},
	    {.kind = Do::Sync},
	};
	const std::vector<std::vector<Do>> tails = {
	    {{.kind = Do::Rename, .a = 2, .b = 3, .name = "foo", .other = "bar"}, {.kind = Do::Sync}},
	    {{.kind = Do::File, .a = 2, .name = "new"},
		 {.kind = Do::Write, .a = 5, .b = 0, .data = big},
		 {.kind = Do::Rename, .a = 2, .b = 2, .name = "new", .other = "foo"},
		 {.kind = Do::Sync}},
	    {{.kind = Do::Link, .a = 3, .b = 4, .name = "hard"},
		 {.kind = Do::Remove, .a = 2, .name = "foo"},
		 {.kind = Do::Sync},
		 {.kind = Do::Remove, .a = 3, .name = "hard"}},
	    {{.kind = Do::Write, .a = 4, .b = 3000, .data = big},
		 {.kind = Do::Commit},
		 {.kind = Do::Resize, .a = 4, .b = 1000},
		 {.kind = Do::Append, .a = 4, .data = page},
		 {.kind = Do::Sync}},
	    {{.kind = Do::Remove, .a = 2, .name = "foo"},
		 {.kind = Do::File, .a = 2, .name = "foo"},
		 {.kind = Do::Write, .a = 5, .b = 0, .data = small},
		 {.kind = Do::Sync}},
	    {{.kind = Do::Hold, .a = 4},
		 {.kind = Do::Remove, .a = 2, .name = "foo"},
		 {.kind = Do::Commit},
		 {.kind = Do::Write, .a = 4, .b = 0, .data = big},
		 {.kind = Do::Commit},
		 {.kind = Do::Release, .a = 4}},
	    {{.kind = Do::Dir, .a = 2, .name = "sub"},
		 {.kind = Do::Rename, .a = 2, .b = 5, .name = "foo", .other = "foo"},
		 {.kind = Do::Commit},
		 {.kind = Do::Rename, .a = 2, .b = 3, .name = "sub", .other = "sub"},
		 {.kind = Do::Remove, .a = 1, .name = "A"},
		 {.kind = Do::Sync}},
	    {{.kind = Do::SetAttr, .a = 4, .name = "test:tag", .data = "red", .number = kTypeString},
		 {.kind = Do::Commit},
		 {.kind = Do::SetAttr,
		  .a = 4,
		  .name = "test:tag",
		  .data = filler(9000, 4),
		  .number = kTypeString},
		 {.kind = Do::Commit},
		 {.kind = Do::RemoveAttr, .a = 4, .name = "test:tag"}},
	    {{.kind = Do::Reserve, .a = 4, .b = 0, .number = 120000},
		 {.kind = Do::Commit},
		 {.kind = Do::Write, .a = 4, .b = 10000, .data = big},
		 {.kind = Do::Sync},
		 {.kind = Do::Write, .a = 4, .b = 20000, .data = page},
		 {.kind = Do::Commit},
		 {.kind = Do::Resize, .a = 4, .b = 9000},
		 {.kind = Do::Reserve, .a = 4, .b = 5000, .number = 30000},
		 {.kind = Do::Sync}},
	    {{.kind = Do::SetAttr,
		  .a = 4,
		  .name = "test:tag",
		  .data = big + big,
		  .number = kTypeString},
		 {.kind = Do::Commit},
		 {.kind = Do::WriteAttr,
		  .a = 4,
		  .b = 6000,
		  .name = "test:tag",
		  .data = page,
		  .number = kTypeString},
		 {.kind = Do::Sync},
		 {.kind = Do::SetAttr,
		  .a = 4,
		  .name = "test:tag",
		  .data = big + small,
		  .number = kTypeString},
		 {.kind = Do::Commit},
		 {.kind = Do::Remove, .a = 2, .name = "foo"}},
	    {{.kind = Do::Write, .a = 4, .b = 0, .data = big},
		 {.kind = Do::Commit},
		 {.kind = Do::Write, .a = 4, .b = 8192, .data = page},
		 {.kind = Do::Commit},
		 {.kind = Do::Write, .a = 4, .b = 4096, .data = page},
		 {.kind = Do::Commit},
		 {.kind = Do::Resize, .a = 4, .b = 0},
		 {.kind = Do::Commit}},
	};
	std::vector<std::vector<Do>> all;
	for (const std::vector<Do>& tail : tails) {
		std::vector<Do> w = start;
		w.insert(w.end(), tail.begin(), tail.end());
		all.push_back(w);
	}
	return all;
}

std::vector<Do> random_workload(u64 seed, unsigned length)
{
	// The operations are chosen with a model of their own, so that most of them can work.
	std::mt19937_64 rng(seed);
	Model model(0);
	std::vector<Do> w;
	for (unsigned i = 0; i < length; i++) {
		Do d = random_do(rng, model, 4);
		if (d.kind == Do::Trim || d.kind == Do::Commit) {
			d.kind = rng() % 3 == 0 ? Do::Sync : Do::Commit;
		}
		if (d.data.size() > 60000) {
			d.data.resize(60000);
		}
		u64 ino = 0;
		switch (d.kind) {
		case Do::File:
			model.create(d.a, d.name, kModeFile | 0644, "", 0, ino);
			break;
		case Do::Dir:
			model.create(d.a, d.name, kModeDir | 0755, "", 0, ino);
			break;
		case Do::Symlink:
			model.create(d.a, d.name, kModeLink | 0777, d.other, 0, ino);
			break;
		case Do::Link:
			model.link(d.a, d.name, d.b, 0);
			break;
		case Do::Remove:
			model.remove(d.a, d.name, 0);
			break;
		case Do::Rename:
			model.rename(d.a, d.name, d.b, d.other, 0);
			break;
		case Do::Hold:
			if (model.nodes.contains(d.a)) {
				model.hold(d.a);
			}
			break;
		case Do::Release:
			model.release(d.a);
			break;
		default:
			break;
		}
		w.push_back(d);
		if (i % 5 == 4) {
			w.push_back({.kind = rng() % 2 == 0 ? Do::Sync : Do::Commit});
		}
	}
	return w;
}

} // namespace

KTEST_CASE(kfs_crash, written_out)
{
	u64 states = 0;
	for (const std::vector<Do>& w : written_out()) {
		if (!run_one(kt_, w, {.seed = kt_.seed + 1}, states)) {
			return;
		}
	}
	CHECK(states > 2000);
}

KTEST_CASE(kfs_crash, random)
{
	u64 states = 0;
	for (u64 i = 0; i < (full() ? 60u : 8u); i++) {
		if (!run_one(kt_, random_workload(kt_.seed * 100 + i, 12), {.seed = kt_.seed * 100 + i},
		             states)) {
			return;
		}
	}
	CHECK(states > 2000);
}

// LLD-06.4 §4.9: a transaction that the medium did not take is folded into the next one, and the
// power goes at any moment of that.
KTEST_CASE(kfs_crash, worn)
{
	u64 states = 0;
	const std::vector<std::vector<Do>> all = written_out();
	for (std::size_t i = 0; i < (full() ? all.size() : 4); i++) {
		if (!run_one(kt_, all[i], {.seed = kt_.seed + i, .worn = true}, states)) {
			return;
		}
	}
	CHECK(states > 1000);
}

KTEST_CASE(kfs_crash, no_cache)
{
	// A disk without a volatile cache: every completed write is there, FLUSH is not sent.
	u64 states = 0;
	CrashOptions options{.seed = kt_.seed + 5};
	options.cuts.cache = false;
	BlockSim plain({.units = kUnits, .cache = false, .seed = 3}, base());
	Fs fs(plain);
	REQUIRE(fs.mount().done());
	u64 ino = 0;
	REQUIRE(fs.create(1, "x", kModeFile | 0644, ino).done());
	REQUIRE(fs.commit().done());
	CHECK(plain.flushes() == 0);
	(void)states;
}

KTEST_CASE(kfs_crash, lying_disk)
{
	// LLD-12.5 §4.5: FLUSH completes and does nothing. The volume is the newest transaction or
	// the one before it, whole, or it is refused; never wrong data.
	u64 states = 0;
	for (u64 i = 0; i < 4; i++) {
		if (!run_one(kt_, written_out()[i], {.seed = kt_.seed + i, .lying = true}, states)) {
			return;
		}
	}
	CHECK(states > 200);
}
