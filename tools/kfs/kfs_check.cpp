// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// kfs_check [--data] <image or device>: LLD-06.4 §4.13. It reads only. Exit 0: nothing found;
// 1: problems, one on each line; 2: it could not be read.
#include "filedisk.hpp"

#include <cstring>
#include <kaos/kfs/check.hpp>

int main(int argc, char** argv)
{
	kaos::kfs::CheckOptions options;
	const char* path = nullptr;
	for (int i = 1; i < argc; i++) {
		if (std::strcmp(argv[i], "--data") == 0) {
			options.data = true;
		} else if (argv[i][0] != '-' && path == nullptr) {
			path = argv[i];
		} else {
			path = nullptr;
			break;
		}
	}
	if (path == nullptr) {
		std::fprintf(stderr, "usage: kfs_check [--data] <image or device>\n");
		return 2;
	}
	kaos::tools::FileDisk disk;
	if (!disk.open(path, false, 0)) {
		std::fprintf(stderr, "kfs_check: %s cannot be read\n", path);
		return 2;
	}
	const kaos::kfs::CheckReport report = kaos::kfs::check_volume(
	    [&](kaos::kfs::u64 offset, std::span<kaos::kfs::u8> to) {
		    return disk.read_at(offset, to);
	    },
	    disk.bytes(), options);
	for (const std::string& problem : report.problems) {
		std::printf("%s\n", problem.c_str());
	}
	if (report.stepped_back) {
		std::printf("the newest transaction is not whole; this is the one before it\n");
	}
	std::printf(
	    "transaction %llu: %llu nodes, %llu blocks of data, %llu of trees, %llu free%s\n",
	    static_cast<unsigned long long>(report.txn), static_cast<unsigned long long>(report.nodes),
	    static_cast<unsigned long long>(report.data_blocks),
	    static_cast<unsigned long long>(report.tree_nodes),
	    static_cast<unsigned long long>(report.free_blocks), report.ok() ? "; nothing found" : "");
	return report.ok() ? 0 : 1;
}
