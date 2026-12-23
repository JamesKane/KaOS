// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the first program may look like (LLD-01.7 §4.9): a static RV64 ELF of at most eight
// segments. The kernel loads what load_plan returns; the builder runs the same function, so an
// image with an init the kernel would refuse is not built.
#pragma once

#include "bootfs.hpp"

namespace kaos::bootfs {

inline constexpr u32 kMaxSegments = 8;
inline constexpr u64 kUserBase = 0x10000;
inline constexpr u64 kUserTop = u64{1} << 38;

enum class ElfError : u8 {
	Ok,
	NotElf,     // no ELF header, or not 64-bit little-endian RISC-V
	NotStatic,  // not ET_EXEC, or it asks for an interpreter
	BadHeaders, // the program headers are not in the first page, or too many
	BadSegment, // a range outside the file or the user half, or offset and address disagree
	WriteExec,
	Overlap, // segments out of order or on one page
	TooMany,
	BadEntry,
};
const char* error_name(ElfError e);

struct Segment {
	u64 va;     // of the first byte, not always on a page
	u64 offset; // in the file; the same offset within its page as va
	u64 file_size;
	u64 mem_size;
	bool write;
	bool exec;
};

struct LoadPlan {
	u64 entry = 0;
	u32 count = 0;
	Segment segments[kMaxSegments]{};
};

// Where segments may go: the user half of either mode, unless the loader's own window is another
// (the support page's user_va_min and user_va_end).
struct UserRange {
	u64 base = kUserBase, end = kUserTop;
};
ElfError load_plan(Bytes file, LoadPlan& out, UserRange user = {});

} // namespace kaos::bootfs
