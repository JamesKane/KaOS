// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// bootfs_fuzz (LLD-01.7 §8): the reader on arbitrary bytes, under libFuzzer with ASan and UBSan.
// Each input is read as it is, then with its checksum made good, or nothing past the header would
// ever run; then every accessor over what was accepted, and the first program's loader. The
// control build (KAOS_BOOTFS_FLAW_NO_ATTR_BOUND) does not bound attr_first and must fault.
#include <algorithm>
#include <cstring>
#include <kaos/bootfs/bootfs.hpp>
#include <kaos/bootfs/elf.hpp>
#include <memory>

using namespace kaos::bootfs;

namespace {

volatile u64 g_sum; // so that no read is left out as unused

void take(Bytes b)
{
	for (const u8 x : b) {
		g_sum = g_sum + x;
	}
}

void read_all(Bytes image)
{
	Bootfs b;
	if (Bootfs::open(image, b) != BootfsError::Ok) {
		return;
	}
	for (u32 i = 0; i < b.count(); i++) {
		take(b.data(i));
		g_sum = g_sum + b.find(b.name(i)).value_or(0);
		for (u32 n = 0; n < b.attr_count(i); n++) {
			const AttrView a = b.attr_at(i, n);
			take(a.value);
			g_sum = g_sum + b.attr(i, a.name).value_or(a).type;
		}
	}
}

void load(Bytes image)
{
	Header h;
	Entry e;
	LoadPlan plan;
	if (validate_header(image, h) == BootfsError::Ok && init_file(image, h, e) == BootfsError::Ok &&
	    e.data_offset + e.size <= image.size()) {
		(void)load_plan(image.subspan(e.data_offset, e.size), plan);
	}
	if (load_plan(image, plan) == ElfError::Ok) {
		for (u32 i = 0; i < plan.count; i++) {
			take(image.subspan(plan.segments[i].offset, plan.segments[i].file_size));
		}
	}
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	// An exactly-sized heap copy, so any read past the input is an ASan report.
	const std::unique_ptr<u8[]> copy(new u8[size != 0 ? size : 1]);
	std::memcpy(copy.get(), data, size);
	const Bytes in(copy.get(), size);
	read_all(in);
	load(in);
	if (size >= sizeof(Header)) {
		Header h;
		std::memcpy(&h, copy.get(), sizeof h);
		if (h.data_offset >= sizeof h && h.data_offset <= size) {
			h.meta_checksum = meta_checksum(in.first(h.data_offset));
			std::memcpy(copy.get(), &h, sizeof h);
			read_all(in);
			load(in);
		}
	}
	return 0;
}
