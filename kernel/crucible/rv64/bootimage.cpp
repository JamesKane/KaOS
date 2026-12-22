// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "bootimage.hpp"

#include "console.hpp"
#include "facts/report.hpp"
#include "kmem.hpp"
#include "kthreads.hpp"

#include <libc-min/string.h>
#include <vm/vm.hpp>

namespace kaos::crucible {
namespace {

using KernelVm = core::vm::Vm<KernelPlatform>;
constinit BootImage g_image;

bootfs::Bytes initrd(const boot::BootFacts& f)
{
	return {reinterpret_cast<const u8*>(dmap_va(f.initrd.base)), f.initrd.size};
}

// The blob's original held the rng-seed, and the copy is what everyone uses (LLD-01.6 §4.8).
void drop_blob(const boot::BootFacts& f, const BootMemory& bm)
{
	for (u32 i = 0; i < f.reserved_count; i++) {
		const boot::MemRange& r = f.reserved[i];
		if ((r.flags & boot::MEM_NO_MAP) != 0 && r.base < f.dtb_pa + f.dtb_size &&
		    f.dtb_pa < r.base + r.size) {
			return; // the direct map has not got it
		}
	}
	memset(phys_to_virt(f.dtb_pa), 0, f.dtb_size);
	boot_range_free(f, bm, f.dtb_pa, f.dtb_size);
}

} // namespace

const BootImage& boot_image()
{
	return g_image;
}

void boot_image_claim(const boot::BootFacts& f, const BootMemory& bm, boot::Report& report)
{
	drop_blob(f, bm);
	if (f.initrd.size == 0) {
		return;
	}
	bootfs::Bytes image = initrd(f);
	bootfs::Header h;
	bootfs::Entry e;
	(void)bootfs::validate_header(image, h); // it was good at boot_image_check
	image = image.first(h.total_size);
	BootImage& b = g_image;
	b.pages = h.total_size / PAGE_SIZE;
	b.found = bootfs::init_file(image, h, e);
	if (b.found == bootfs::BootfsError::Ok) {
		b.program_page = e.data_offset / PAGE_SIZE;
		b.loadable = bootfs::load_plan(image.subspan(e.data_offset, e.size), b.plan);
	}

	const u32 odd = u32(f.initrd.base % PAGE_SIZE);
	b.copied = odd != 0;
	auto s = object::Status::ok;
	if (b.copied) {
		s = KernelVm::create_of(
		    b.pages, core_koids(),
		    [&](u64 page) {
			    const u32 p = frame_alloc(false);
			    if (p == 0) {
				    kpanic("no frames for the boot image's copy", page);
			    }
			    memcpy(phys_to_virt(mem::pa_of(p)), image.data() + page * PAGE_SIZE, PAGE_SIZE);
			    return p;
		    },
		    b.memory);
		sync_icache_local(); // the others start after this
		console::printf("KaOS bootfs: copied, loaded %u bytes into a page\n", odd);
		report.add(boot::ReportKind::Initrd, boot::Severity::Info, 1, f.initrd.base, h.total_size,
		           "initrd copied: not on a page");
		boot_range_free(f, bm, f.initrd.base, f.initrd.size);
	} else {
		boot_range_take(f.initrd.base, b.pages);
		s = KernelVm::create_of(
		    b.pages, core_koids(), [&](u64 page) { return u32(mem::pfn_of(f.initrd.base) + page); },
		    b.memory);
		boot_range_free(f, bm, f.initrd.base + h.total_size, f.initrd.size - h.total_size);
	}
	if (s != object::Status::ok) {
		kpanic("no boot Memory", u64(s));
	}
}

void boot_image_check(const boot::BootFacts& f)
{
	if (f.initrd.size == 0) {
		return;
	}
	const bootfs::Bytes image = initrd(f);
	bootfs::Header h;
	const bootfs::BootfsError e = bootfs::validate_header(image, h);
	if (e != bootfs::BootfsError::Ok) {
		console::printf("KaOS bootfs: BOOTFS_INVALID %s\n", bootfs::error_name(e));
		kpanic("BOOTFS_INVALID", u64(e));
	}
	if (image.size() < h.total_size) {
		kpanic("BOOTFS_TRUNCATED", h.total_size);
	}
	console::printf("KaOS bootfs: %u files, %llu KiB at 0x%llx\n", h.entry_count,
	                static_cast<unsigned long long>(h.total_size >> 10),
	                static_cast<unsigned long long>(f.initrd.base));
}

} // namespace kaos::crucible
