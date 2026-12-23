// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Images of boot files (LLD-03.3 §4.4, §4.7): nothing is copied, `text` and `image` are slices of
// the boot image. For `init`, the loader service, and the tests' launcher.
#pragma once

#include <kaos/abi/support.h>
#include <kaos/bootfs/bootfs.hpp>
#include <kaos/loader/client.hpp>

namespace kaos::loader {

// After open(), any thread may use it: a file is hashed twice at worst.
class BootImages
{
  public:
	// `memory` is the boot image, with MAP_READ, MAP_EXEC and GRANT; `mapped` its bytes here, which
	// stay mapped.
	bool open(kaos_handle_t memory, bootfs::Bytes mapped, const kaos_support_page* support);
	const bootfs::Bootfs& files() const { return fs_; }

	// The same answer as load_boot's; its handles are new ones of this team's.
	uint32_t load(kstd::StrView name, uint32_t flags, Image& out, ErrorDetail& detail);

	// A LOAD_BOOT request as it came: writes the reply's words, and gives its tag and meta word.
	// The reply moves copies of the handles; close_sent() ends this team's.
	uint64_t serve(uint64_t* words, uint64_t meta, uint64_t& reply_meta, Image& image);
	static void close(Image& image);

  private:
	static constexpr uint32_t kVerifiedMax = 1024;
	bool verified(uint32_t index);

	kaos_handle_t memory_ = 0;
	bootfs::Bootfs fs_;
	const kaos_support_page* support_ = nullptr;
	uint64_t good_[kVerifiedMax / 64]{}; // files whose digest was right, by index
};

} // namespace kaos::loader
