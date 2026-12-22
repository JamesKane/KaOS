// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "bootimage.hpp"

#include "console.hpp"
#include "kmem.hpp"

#include <kaos/bootfs/bootfs.hpp>

namespace kaos::crucible {

void boot_image_check(const boot::BootFacts& f)
{
	if (f.initrd.size == 0) {
		return;
	}
	const bootfs::Bytes image(reinterpret_cast<const u8*>(dmap_va(f.initrd.base)), f.initrd.size);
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
