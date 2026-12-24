// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A file system for the vfs's tests, where the image has it in the place of KFS's server
// (LLD-06.2 §4.11, §4.12). Its volume is in memory; the partition's first block says only that
// it is one, and what it is called:
//
//   0  "KAOSMEMF"   8  flags: bit 0 it has the system   16  UUID   32  the name, up to 31 bytes
//
// With `--probe` it looks and reports. Else it serves, and a walk to one of these names in the
// root is an order of the test: `die!` ends it, `hang!` makes it deaf. When it is told to stop
// it writes so in the partition's second block.
#include "memvolume.hpp"

#include <cstdlib>
#include <cstring>
#include <kaos/abi/ipc.h>
#include <kaos/deviceclient/disk.hpp>
#include <kaos/fs/protocol.h>
#include <kaos/fsserver/service.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/service.hpp>
#include <kaos/service/shared.hpp>

using namespace kaos;
using service::kcall;
using service::self;

namespace {

constexpr uint64_t kSecond = 1'000'000'000;

struct Label {
	char magic[8];
	uint32_t flags, reserved;
	uint8_t uuid[16];
	char name[32];
};

// The range that the vfs gave, for as long as this lives.
devices::Disk* g_disk;

// One block, read or written by the pool's start.
bool block_io(const Caller& me, uint16_t op, uint64_t block)
{
	if (!g_disk->submit({.tag = 1,
	                     .op = op,
	                     .flags = 0,
	                     .blocks = 1,
	                     .first = block,
	                     .offset = 0,
	                     .reserved = {}})) {
		return false;
	}
	g_disk->ring();
	kaos_block_completion c{};
	while (!g_disk->next(c)) {
		if (g_disk->wait(service::now(*me.support) + 4 * kSecond) != KAOS_DEV_DONE) {
			return false;
		}
	}
	return c.status == KAOS_DEV_DONE;
}

// The first block of the range.
bool read_label(const Caller& me, Label& out)
{
	static devices::Disk disk(self().named("block"));
	g_disk = &disk;
	kaos_block_info info{};
	if (disk.info(me, info) != KAOS_DEV_DONE || disk.open(me) != KAOS_DEV_DONE ||
	    !block_io(me, KAOS_BLOCK_READ, 0)) {
		return false;
	}
	std::memcpy(&out, disk.pool().data(), sizeof out);
	out.name[sizeof out.name - 1] = 0;
	return std::memcmp(out.magic, "KAOSMEMF", 8) == 0;
}

// PROBED and SERVING have the same words. 0: status; 1: flags; 2, 3: the UUID; 4: the name's
// length, and the name.
uint64_t report(const Caller& me, uint64_t tag, const Label* label)
{
	uint32_t words = 2;
	me.words[0] = label != nullptr ? 0 : 1;
	me.words[1] = label != nullptr ? label->flags : 0;
	if (label != nullptr) {
		const size_t size = std::strlen(label->name);
		std::memcpy(&me.words[2], label->uuid, 16);
		me.words[4] = size;
		me.words[5] = me.words[6] = me.words[7] = me.words[8] = 0;
		std::memcpy(&me.words[5], label->name, size);
		words = 5 + uint32_t((size + 7) / 8);
	}
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, self().named("vfs"), tag, kaos_meta(words, 0),
		                   service::now(*me.support) + 4 * kSecond, 0);
	return r.status == KAOS_OK ? r.r1 : uint64_t{KAOS_FS_NOT_READY};
}

// The test's orders. The library answers the walk itself: this only sees it go by.
bool orders(void* /*self*/, service::Ask& ask)
{
	if (ask.tag == KAOS_FS_STOP && !ask.kernel && ask.badge == KAOS_FS_BADGE_MASTER) {
		// What a real one does with its superblock: the second block says that it was told.
		std::memset(g_disk->pool().data(), 0, 512);
		std::memcpy(g_disk->pool().data(), "STOPPED", 8);
		(void)block_io(service::me(), KAOS_BLOCK_WRITE, 1);
		return false; // the library commits and answers
	}
	if (ask.tag != KAOS_FS_WALK || ask.kernel) {
		return false;
	}
	const uint32_t words = ask.count - ask.caps;
	const uint64_t size = words > 5 ? ask.words[4] : 0; // only a text that came inline
	const char* const text = reinterpret_cast<const char*>(&ask.words[5]);
	const std::string_view path(text, size <= (uint64_t{words} - 5) * 8 ? size : 0);
	if (path == "die!") {
		(void)kcall(KAOS_SYS_DOMAIN_KILL, self().startup.slot(KAOS_SLOT_DOMAIN), 9);
	}
	if (path == "hang!") {
		(void)ask.take_token(); // not even this one is answered
		for (;;) {
			service::sleep_until(service::now(*service::me().support) + 3600 * kSecond);
		}
	}
	return false;
}

} // namespace

int kaos::service::service_main()
{
	const Caller me = service::me();
	const service::Self& s = self();
	Label label{};
	const bool mine = read_label(me, label);
	// `--probe`, or `volume=<number>`.
	const char* const order = s.startup.header().argc > 1 ? s.startup.argument(1) : "";
	if (std::strcmp(order, "--probe") == 0) {
		(void)report(me, KAOS_VFS_PROBED, mine ? &label : nullptr);
		return 0;
	}
	const auto number =
	    uint32_t(std::strncmp(order, "volume=", 7) == 0 ? std::strtoul(order + 7, nullptr, 10) : 0);
	service::Mapped state;
	if (!mine || number == 0 || s.endpoint == 0) {
		return !mine ? 20 : number == 0 ? 21 : 22;
	}
	if (!state.map(s.named("state"), fsserver::kStateBytes,
	               uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)) {
		return 23;
	}
	// The same nodes with the same numbers at each start: a fid of before the end goes on.
	static test::MemVolume volume;
	volume.capacity = uint64_t{16} << 20;
	(void)volume.make("hello", KAOS_MODE_FILE | 0644, std::string("hello from ") + label.name);
	(void)volume.make("dir/deep/file", KAOS_MODE_FILE | 0644, "deep");
	(void)volume.make("dir/up", KAOS_MODE_LINK | 0777, "../hello");
	static fsserver::Core core(
	    volume, {reinterpret_cast<uint8_t*>(state.at), fsserver::kStateBytes}, number);
	core.adopt();
	static fsserver::Service files(core, volume, s.endpoint, me);
	files.other = orders;
	if (report(me, KAOS_VFS_SERVING, &label) != KAOS_FS_DONE) {
		return 3;
	}
	files.run();
	return 0;
}
