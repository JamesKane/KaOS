// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The file protocol between teams on the real kernel core (LLD-06.2 §8): the server library's
// transport and the client library's session. The teams are programs/service_files.cpp.
#include "devices_boot.hpp"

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
	Boot b(table("files-rings"));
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
	       "\tpolicy critical\n\tgrant bootfs\n\tfaults init\n" +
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
