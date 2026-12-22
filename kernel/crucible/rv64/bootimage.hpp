// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The boot image in the kernel (LLD-01.7 §4.1).
#pragma once

#include "facts/facts.hpp"

#include <kaos/bootfs/bootfs.hpp>
#include <kaos/bootfs/elf.hpp>
#include <vm/memory.hpp>

namespace kaos::boot {
class Report;
}

namespace kaos::crucible {

using boot::u64;
struct BootMemory;

// Steps 1 to 4: checks the header of the image firmware loaded and prints a line about it. A bad
// image is a panic. With none this does nothing: whoever starts the first program needs one.
void boot_image_check(const boot::BootFacts& f);

struct BootImage {
	u64 pages = 0;             // 0: there is none
	core::vm::ObjRef memory{}; // the boot Memory, with the kernel's reference
	bootfs::BootfsError found = bootfs::BootfsError::Ok; // the first program's entry
	bootfs::ElfError loadable = bootfs::ElfError::Ok;    // and its file
	u64 program_page = 0;                                // where that starts, in pages
	bootfs::LoadPlan plan;
	bool copied = false;
};

// Steps 5 to 7, and §4.9's reading: the image's frames (a copy's, if firmware put it at an odd
// address) become the boot Memory; the rest of its pages and the devicetree's original blob,
// wiped, go to the allocator. Before the other cores start: step 8.
void boot_image_claim(const boot::BootFacts& f, const BootMemory& bm, boot::Report& report);
const BootImage& boot_image();

} // namespace kaos::crucible
