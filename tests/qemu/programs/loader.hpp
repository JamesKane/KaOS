// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A user-side loader (LLD-01.7 §4.5) for the tests that need a second program: a domain with a
// file of the boot image mapped into it, a stack, a message page and a start page. What is not
// writable is the image's own pages, through a slice.
#pragma once

#include "p1.hpp"

#include <kaos/bootfs/bootfs.hpp>

namespace p1 {

// A child's start page: what init gets from the kernel, and words of the tests' own. The child
// finds these after its kaos_start_info.
struct ChildStart {
	kaos_start_info info;
	u64 word[16];
};
inline const u64* child_words()
{
	return reinterpret_cast<const ChildStart*>(g_start)->word;
}

struct Child {
	kaos_handle_t domain = 0, thread = 0, sched = 0; // in this program's table
	kaos_handle_t msg = 0;                           // its message page's memory, until start()
	u64 entry = 0;
	u64 stack_top = 0;
	u64 start_va = 0;            // in the child
	ChildStart* start = nullptr; // in this program, to write until start()
};

class Loader
{
  public:
	// The image of g_start->bootfs, mapped and checked.
	bool open();
	const kaos::bootfs::Bootfs& image() const { return fs_; }

	// `path` in a new domain with those authorities, not started. Null, or why not; then nothing
	// is left of it. The caller fills in start->word and grants handles before start().
	const char* load(kstd::StrView path, u32 authorities, Child& c);
	// `h` in the child's table with `rights`; the child's handle.
	static u64 grant(const Child& c, kaos_handle_t h, u32 rights);
	// Its first thread, with start->info's own handles if `with_handles`. False: refused.
	static bool start(Child& c, u32 priority, bool with_handles);
	// Its exit code; then lets go of it. What it had comes back once its own handles are closed.
	static std::int64_t finish(Child& c);

  private:
	const char* load_into(u32 index, Child& c);

	kaos::bootfs::Bootfs fs_;
	u64 verified_ = 0; // files whose digest was right, by index (§4.5 step 2)
};

} // namespace p1
