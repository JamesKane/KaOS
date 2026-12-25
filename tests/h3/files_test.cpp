// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The file protocol between teams on the real kernel core (LLD-06.2 §8): the server library's
// transport and the client library's session. The teams are programs/service_files.cpp.
#include "devices_boot.hpp"
#include "partition_fixture.hpp"

using namespace kaos::hosttest;

namespace {

std::string table(const std::string& scenario)
{
	return service("fs", "ready run=files-serve", "\tpolicy restart\n\tendpoint keep\n") +
	       service("t", "run=" + scenario, once_long() + "\tneeds fs\n");
}

} // namespace

KTEST_CASE(fs, rings)
{
	Boot b(table("files-rings"), program("service", "one-pair"));
	b.wait_log("t ended with code 0");
	CHECK(count(b.log(), "fs ended") == 0);
	CHECK(fine(b));
}
// A client that writes rubbish in its cursors, slots and areas hurts itself alone.
KTEST_CASE(fs, rubbish)
{
	Boot b(table("files-rubbish"), program("service", "slot-twice"));
	b.wait_log("t ended with code 0");
	CHECK_MSG(count(b.log(), "fs ended") == 0, "the server ended");
	CHECK(fine(b));
}
// The server ends four times: fids and badges go on, rings are opened again.
KTEST_CASE(fs, restart)
{
	Boot b(table("files-restart"));
	b.wait_log("t ended with code 0");
	CHECK(count(b.log(), "fs ended with code 9") == 4);
	CHECK(fine(b));
}

// ---- The vfs ----

namespace {

std::string vfs_block(const std::string& needs = {})
{
	return "service vfs\n\timage system/servers/vfs\n\tsignature application/x-vnd.kaos-vfs\n"
	       "\tpolicy critical\n\tgrant bootfs\n\tfaults init\n\tstop 10\n" +
	       needs;
}

} // namespace

// `bootfs.volume` (LLD-06.7 §8) and the mounts: the image that the machine started from, read
// through the vfs.
KTEST_CASE(vfs, files)
{
	Options o;
	const std::string vfs = flaw("dir-twice") ? "vfs-dir-twice" : "vfs";
	o.bootfs = {"file system/servers/" + vfs + " " + vfs + " exec"};
	std::string table =
	    vfs_block() + service("t", "run=vfs-files", once_long() + "\tneeds vfs\n\tgrant bootfs\n");
	if (vfs != "vfs") {
		table.replace(table.find("system/servers/vfs"), 18, "system/servers/" + vfs);
	}
	Boot b(table, {}, false, {}, o);
	b.wait_log("t ended with code 0");
	CHECK(fine(b));
}

// `vfs.dev`: a disk's node in /dev, opened, and read by the block protocol.
KTEST_CASE(vfs, dev)
{
	Options o;
	const std::string vfs = flaw("device-rights") ? "vfs-device-rights" : "vfs";
	o.bootfs = {"file system/servers/" + vfs + " " + vfs + " exec"};
	std::string table =
	    vfs_block("\tneeds device_manager\n") +
	    service("t", "run=vfs-dev", once_long() + "\tneeds vfs device_manager loader\n");
	if (vfs != "vfs") {
		table.replace(table.find("system/servers/vfs"), 18, "system/servers/" + vfs);
	}
	DeviceBoot b({{.name = "virtio_block",
	               .extra = "\tclass block\n\tdma yes\n",
	               .line = true,
	               .program = "virtio_block",
	               .virtio = std::make_shared<VirtioDisk>()}},
	             table, {}, o);
	CHECK(b.passes("vfs-dev"));
}

// ---- Volumes on a disk ----

namespace {

// A disk with three partitions: two volumes that are both called `one`, and one that no file
// system knows.
std::shared_ptr<VirtioDisk> labelled()
{
	auto disk = std::make_shared<VirtioDisk>();
	partition_fixture::Disk image(512, VirtioDisk::kSectors);
	image.gpt({{.first = 64, .last = 1063, .name = u"first", .type = 1},
	           {.first = 2048, .last = 3047, .name = u"second", .type = 1},
	           {.first = 4096, .last = 4195, .name = u"other", .type = 1}});
	const auto label = [&](uint64_t block, uint8_t id) {
		uint8_t* const b = image.at(block);
		std::memset(b, 0, 512);
		constexpr std::string_view magic = "KAOSMEMF", name = "one";
		std::copy(magic.begin(), magic.end(), b);
		std::fill_n(b + 16, 16, id);
		std::copy(name.begin(), name.end(), b + 32);
	};
	label(64, 0xA1);
	label(2048, 0xB2);
	disk->bytes() = image.bytes;
	return disk;
}

// The vfs, the stand-in for KFS's server, and a client that runs `scenario`. With `off`, the
// system is then turned off: each server must have written that it was told to stop.
bool mounted_run(const std::string& scenario, const char* control = nullptr, bool off = false)
{
	Options o;
	const std::shared_ptr<VirtioDisk> disk = labelled();
	const std::string vfs =
	    control != nullptr && flaw(control) ? "vfs-" + std::string(control) : "vfs";
	o.bootfs.push_back("file system/servers/" + vfs + " " + vfs + " exec");
	o.bootfs.emplace_back("file system/servers/kfs kfs exec");
	std::string table =
	    vfs_block("\tneeds syslog_daemon device_manager loader\n") +
	    service("t", "run=" + scenario, once_long() + "\tneeds vfs device_manager loader\n");
	if (vfs != "vfs") {
		table.replace(table.find("system/servers/vfs"), 18, "system/servers/" + vfs);
	}
	if (off) {
		table += service("registrar", "ready run=turn-off wait", "\tpolicy restart\n\tneeds t\n");
	}
	DeviceBoot b({{.name = "virtio_block",
	               .extra = "\tclass block\n\tdma yes\n",
	               .line = true,
	               .program = "virtio_block",
	               .virtio = disk}},
	             table, {{"service", "up-stays"}}, o);
	if (!off) {
		return b.passes(scenario);
	}
	b.host().wait_log("safe to turn off");
	const std::string log = b.host().log();
	const bool in_time = log.find("did not stop in time") == std::string::npos;
	const bool fine = b.ends();
	const auto told = [&](size_t block) {
		return std::memcmp(&disk->bytes()[block * 512], "STOPPED", 8) == 0;
	};
	return in_time && fine && told(65) && told(2049);
}

} // namespace

// `fs.cross` (LLD-06.2 §8): mount, cross, `..` back, a second volume of the same name, unmount
// under use, and mount again.
KTEST_CASE(vfs, cross)
{
	CHECK(mounted_run("vfs-mount"));
}
// `path.walk` (LLD-10.1 §8): libroot's paths in a confined program's namespace.
KTEST_CASE(vfs, paths)
{
	CHECK(mounted_run("path-walk"));
}
// §4.12: a server that ends is started again, and the fids go on; the third end in a minute
// is the volume's.
KTEST_CASE(vfs, server_ends)
{
	CHECK(mounted_run("vfs-ends"));
}
// `vfs.hang`: a server that stops answering is replaced within 40 s; the other volume notices
// nothing.
KTEST_CASE(vfs, hang)
{
	CHECK(mounted_run("vfs-hang", "no-probe"));
}
// `loader.hang` (LLD-03.3 §8): one volume's server does not answer; images from others come.
KTEST_CASE(vfs, loader_hang)
{
	CHECK(mounted_run("loader-hang"));
}
// §4.14: `init`'s STOP reaches each volume's server, and the vfs ends in its time.
KTEST_CASE(vfs, stop)
{
	CHECK(mounted_run("vfs-mounted", nullptr, true));
}
