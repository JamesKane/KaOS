// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-kernel-symbols' control for LLD-01.7 §5: a kernel that reads the image's tables.
#include <kaos/bootfs/bootfs.hpp>

bool fixture_reads_tables(kaos::bootfs::Bytes image, const kaos::bootfs::Header& h)
{
	return kaos::bootfs::validate_tables(image, h) == kaos::bootfs::BootfsError::Ok;
}
