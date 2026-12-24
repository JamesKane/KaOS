// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// kfs_check (LLD-06.4 §4.13): a volume that is not mounted, or an image, read and compared with
// itself. It reads only.
#pragma once

#include <functional>
#include <kaos/kfs/node.hpp>
#include <string>
#include <vector>

namespace kaos::kfs {

struct CheckOptions {
	bool data = false; // every data block's checksum too
};

struct CheckReport {
	std::vector<std::string> problems;
	u64 txn = 0, nodes = 0, tree_nodes = 0, data_blocks = 0, free_blocks = 0;
	bool stepped_back = false; // the newest transaction was not whole: the one before is checked
	bool ok() const { return problems.empty(); }
};

using ReadAt = std::function<bool(u64 offset, std::span<u8> to)>;

CheckReport check_volume(const ReadAt& read, u64 bytes, const CheckOptions& options = {});

} // namespace kaos::kfs
