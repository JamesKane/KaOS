// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// startup.fuzz (LLD-03.1 §8): startup_open() and every accessor over mutated blocks, under
// libFuzzer with ASan and UBSan. Without the check of the string area
// (KAOS_STARTUP_FLAW_NO_STRING_BOUND) it must fault.
#include <cstring>
#include <kaos/startup.hpp>
#include <memory>

using namespace kaos;

namespace {

volatile size_t g_sum; // so that no read is left out as unused

void take(const char* s)
{
	g_sum = g_sum + (s != nullptr ? std::strlen(s) : 0);
}

StartupContents contents()
{
	static const char* const argv[] = {"program", "an argument"};
	static const char* const envp[] = {"PATH=/system/bin", "HOME=/home"};
	static StartupContents::Slot slots[18]{
	    {.name = "domain", .handle = 1, .kind = 1, .flags = 0, .aux = 0}};
	static const StartupContents::Mount mounts[] = {
	    {.path = "/system", .slot = 16, .flags = 0, .rights = 1, .volume = 1}};
	static const kaos_startup_fd fds[] = {{.fd = 1,
	                                       .kind = KAOS_FD_FILE,
	                                       .slot = 17,
	                                       .slots = 1,
	                                       .reserved0 = 0,
	                                       .record = 1,
	                                       .offset = 0,
	                                       .status_flags = 0,
	                                       .reserved1 = 0}};
	StartupContents c;
	c.exe_path = "/system/bin/program";
	c.argv = argv;
	c.envp = envp;
	c.slots = slots;
	c.mounts = mounts;
	c.fds = fds;
	c.argc = c.envc = 2;
	c.slot_count = 18;
	c.mount_count = c.fd_count = 1;
	return c;
}

} // namespace

extern "C" size_t LLVMFuzzerMutate(uint8_t* data, size_t size, size_t max_size);

// A good block to start from, and half the time one word of its header or tables is changed.
extern "C" size_t LLVMFuzzerCustomMutator(uint8_t* data, size_t size, size_t max_size,
                                          unsigned seed)
{
	if (size < sizeof(kaos_startup_header)) {
		const StartupContents c = contents();
		const uint64_t n = startup_size(c);
		std::memset(data, 0, n);
		startup_build(c, data);
		return n;
	}
	if ((seed & 1) == 0) {
		return LLVMFuzzerMutate(data, size, max_size);
	}
	const uint32_t value = (seed >> 11) % (size + 64);
	std::memcpy(data + (seed >> 1) % (size / 4) * 4, &value, sizeof value);
	return size;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	if (size < sizeof(kaos_startup_header)) {
		return 0;
	}
	kaos_startup_header h{};
	std::memcpy(&h, data, sizeof h);
	if (h.total_size > size) { // the loader maps as many pages as it says
		return 0;
	}
	// An exactly-sized heap copy, so any read past the block is an ASan report.
	const std::unique_ptr<uint64_t[]> copy(new uint64_t[(size + 7) / 8]);
	std::memcpy(copy.get(), data, size);
	Startup s;
	if (startup_open(copy.get(), s) != StartupError::Ok) {
		return 0;
	}
	take(s.exe_path());
	take(s.string(s.header().cwd_path));
	take(s.string(s.header().signature));
	take(s.environment("HOME"));
	g_sum = g_sum + (s.find("terminal") != nullptr);
	for (uint32_t i = 0; i < h.argc; i++) {
		take(s.argument(i));
	}
	for (uint32_t i = 0; i < h.envc; i++) {
		take(s.variable(i));
	}
	for (uint32_t i = 0; i < h.mount_count; i++) {
		take(s.string(s.mounts()[i].path));
		g_sum = g_sum + s.slot(s.mounts()[i].slot);
	}
	for (uint32_t i = 0; i < h.fd_count; i++) {
		for (uint32_t k = 0; k < s.fds()[i].slots; k++) {
			g_sum = g_sum + s.slot(s.fds()[i].slot + k);
		}
	}
	for (uint32_t i = 0; i < h.segment_count; i++) {
		g_sum = g_sum + s.segments()[i].vaddr;
	}
	return 0;
}
