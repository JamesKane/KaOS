// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The disk as KFS's engine sees it (LLD-12.5 §5): requests go in, completions come out in any
// order. The server's is over LLD-05.5's rings; a test's is `blocksim`.
#pragma once

#include <kaos/kfs/xxh3.hpp>

namespace kaos::kfs {

struct BlockInfo {
	u64 units = 0;     // the size of the device
	u32 unit = 512;    // bytes: what a request counts in
	bool cache = true; // it has a volatile cache: FLUSH means something
	bool fua = true;
	bool discard = false;
};

struct BlockRequest {
	enum Op : u8 { Read, Write, Flush, Discard };
	u32 id = 0;
	Op op = Read;
	bool fua = false;
	bool sync = false; // somebody waits for it; the rest may come behind (LLD-05.5 §4.4)
	u64 first = 0;
	u32 units = 0;
	u8* data = nullptr; // stays the caller's, and valid until the completion
};

struct BlockCompletion {
	u32 id = 0;
	bool ok = true;
	bool medium = false; // the place is bad; elsewhere it might work
};

class BlockDevice
{
  public:
	virtual ~BlockDevice() = default;
	virtual BlockInfo info() const = 0;
	virtual bool submit(const BlockRequest& request) = 0; // false: the queue is full
	virtual bool next(BlockCompletion& out) = 0;          // false: none is ready
};

} // namespace kaos::kfs
