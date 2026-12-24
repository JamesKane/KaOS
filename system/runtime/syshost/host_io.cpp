// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "rt.hpp"

#include <kaos/syshost/host_io.h>

namespace {

using namespace kaos::syshost;

// A piece at a time: a thread is not stopped inside a call.
std::int64_t all(HostIo op, u64 file, u64 at, u64 memory, u64 bytes)
{
	std::int64_t done = 0;
	while (bytes != 0) {
		const u64 part = bytes < kHostIoBytes ? bytes : kHostIoBytes;
		const auto n = static_cast<std::int64_t>(rt::host_io(op, file, at, memory, part));
		if (n < 0) {
			return -1;
		}
		done += n;
		if (static_cast<u64>(n) != part) {
			break;
		}
		at += part;
		memory += part;
		bytes -= part;
	}
	return done;
}

} // namespace

extern "C" int64_t kaos_host_file_size(uint32_t file)
{
	return static_cast<int64_t>(rt::host_io(HostIo::Size, file, 0, 0, 0));
}
extern "C" int64_t kaos_host_file_read(uint32_t file, uint64_t offset, void* to, uint64_t bytes)
{
	return all(HostIo::Read, file, offset, reinterpret_cast<u64>(to), bytes);
}
extern "C" int64_t kaos_host_file_write(uint32_t file, uint64_t offset, const void* from,
                                        uint64_t bytes)
{
	return all(HostIo::Write, file, offset, reinterpret_cast<u64>(from), bytes);
}
extern "C" int64_t kaos_host_dma_read(uint64_t at, void* to, uint64_t bytes)
{
	return all(HostIo::DmaRead, 0, at, reinterpret_cast<u64>(to), bytes);
}
extern "C" int64_t kaos_host_dma_write(uint64_t at, const void* from, uint64_t bytes)
{
	return all(HostIo::DmaWrite, 0, at, reinterpret_cast<u64>(from), bytes);
}
