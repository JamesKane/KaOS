// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// KFS's own server on the real kernel core (LLD-06.4, LLD-06.8 §8; LLD-06.2 §8's `fs.restart` and
// `fs.version`): the vfs finds a volume that this test made with the engine, starts the server
// for it, and a client uses it through the file protocol and through mappings. Afterwards the
// disk is checked as `kfs_check` does it, whether the machine was turned off or just ended.
#include "devices_boot.hpp"
#include "harness.hpp"
#include "partition_fixture.hpp"

#include <deque>
#include <kaos/kfs/check.hpp>
#include <sys/mman.h>
#include <unistd.h>

using namespace kaos::hosttest;
namespace kfs = kaos::kfs;

namespace {

constexpr uint32_t kDiskSectors = 72 * 2048, kFirst = 2048, kVolumeSectors = 64 * 2048;

std::string pattern(size_t n, uint64_t seed)
{
	std::string text(n, '\0');
	for (size_t i = 0; i < n; i++) {
		text[i] = char('a' + (i * 7 + seed * 11 + i / 4096) % 26);
	}
	return text;
}

constexpr const char* kUuid = "10111213-1415-1617-1819-1a1b1c1d1e1f"; // of the volume

// A disk with one partition, and in it a KFS volume `work` with a few files. `system`: its
// superblock says that it is the one with the system; `var`: it has that directory too.
std::shared_ptr<VirtioDisk> made(bool system = false, bool var = false,
                                 const char* marker_text = "the system of the volume")
{
	auto disk = std::make_shared<VirtioDisk>(kDiskSectors);
	partition_fixture::Disk image(512, kDiskSectors);
	image.gpt({{.first = kFirst, .last = kFirst + kVolumeSectors - 1, .name = u"data", .type = 1}});
	kaos::test::BlockSim sim({.units = kVolumeSectors, .seed = 7});
	{
		kaos::test::Fs fs(sim);
		kfs::u64 hello = 0, docs = 0, deep = 0, dir = 0, home = 0, marker = 0, note = 0;
		kfs::FormatOptions options{.name = "work"};
		options.system = system;
		for (uint8_t i = 0; i < 16; i++) {
			options.uuid[i] = uint8_t(0x10 + i);
		}
		const bool ok =
		    fs.format(options).done() && fs.mount().done() &&
		    fs.create(kfs::kRootIno, "system", kfs::kModeDir | 0755, dir).done() &&
		    fs.create(dir, "marker", kfs::kModeFile | 0644, marker).done() &&
		    fs.write(marker, 0, marker_text).done() &&
		    fs.create(kfs::kRootIno, "home", kfs::kModeDir | 0755, home).done() &&
		    fs.create(home, "note", kfs::kModeFile | 0644, note).done() &&
		    fs.write(note, 0, "a note").done() &&
		    (!var || fs.create(kfs::kRootIno, "var", kfs::kModeDir | 0755, dir).done()) &&
		    fs.create(kfs::kRootIno, "hello", kfs::kModeFile | 0644, hello).done() &&
		    fs.write(hello, 0, "hello from the test").done() &&
		    fs.create(kfs::kRootIno, "docs", kfs::kModeDir | 0755, docs).done() &&
		    fs.create(docs, "deep", kfs::kModeFile | 0644, deep).done() &&
		    fs.write(deep, 0, pattern(20000, 3)).done() && fs.unmount().done();
		if (!ok) {
			return nullptr;
		}
	}
	std::copy(sim.image().begin(), sim.image().end(),
	          image.bytes.begin() + ptrdiff_t{kFirst} * 512);
	disk->bytes() = image.bytes;
	return disk;
}

kfs::CheckReport checked(const VirtioDisk& disk_const)
{
	auto& disk = const_cast<VirtioDisk&>(disk_const);
	const std::vector<uint8_t>& bytes = disk.bytes();
	return kfs::check_volume(
	    [&](kfs::u64 offset, std::span<kfs::u8> to) {
		    std::memcpy(to.data(), &bytes[size_t{kFirst} * 512 + offset], to.size());
		    return true;
	    },
	    kfs::u64{kVolumeSectors} * 512, {.data = true});
}

// The volume as the next mount finds it.
struct After {
	kaos::test::BlockSim sim;
	kaos::test::Fs fs;
	explicit After(VirtioDisk& disk)
	    : sim({.units = kVolumeSectors, .seed = 9},
		      std::vector<kfs::u8>(disk.bytes().begin() + ptrdiff_t{kFirst} * 512,
		                           disk.bytes().begin() +
		                               ptrdiff_t{kFirst + kVolumeSectors} * 512)),
	      fs(sim)
	{
	}
};

// The vfs, KFS's server (or the one with the control's flaw), and a client that runs
// `scenario`. With `off` the system is then turned off. False: the scenario failed. `program`:
// the client, if it is not the tests' service.
bool kfs_run(const std::shared_ptr<VirtioDisk>& disk, const std::string& scenario,
             const char* control = nullptr, bool off = false, const std::string& root = "",
             std::string* log = nullptr, const std::string& program = "", const Files& files = {},
             const std::shared_ptr<VirtioDisk>& second = nullptr, int file = -1,
             const std::vector<std::string>& words = {})
{
	if (disk == nullptr) {
		return false;
	}
	Options o;
	// A disk's quiet time is this host's, so the machine's clock has to be too.
	for (const auto& each : {disk, second}) {
		if (each != nullptr &&
		    (each->quiet_from_start.count() != 0 || each->quiet_from_read.count() != 0 ||
		     each->quiet_from_flush.count() != 0)) {
			o.clock = kaos::syshost::ClockMode::Real;
			o.wall_limit = 60'000'000'000; // also with a flaw: it has to come to its end
		}
	}
	const bool flawed = control != nullptr && flaw(control);
	const bool of_vfs = flawed && std::string(control).starts_with("any-");
	const std::string server = flawed && !of_vfs ? "kfs-real-" + std::string(control) : "kfs-real";
	const std::string vfs = of_vfs                    ? "vfs-" + std::string(control)
	                        : scenario == "crash-vfs" ? "vfs-orders"
	                                                  : "vfs"; // a variant has a path of its own
	o.bootfs = {"file system/servers/" + vfs + " " + vfs + " exec",
	            "file system/servers/" + server + " " + server + " exec"};
	std::string table = "service vfs\n\timage system/servers/" + vfs +
	                    "\n\tsignature application/x-vnd.kaos-vfs\n"
	                    "\tpolicy critical\n\tgrant bootfs\n\tfaults init\n\tstop 10\n"
	                    "\tneeds syslog_daemon device_manager loader\n\targ kfs=system/servers/" +
	                    server + "\n" + root;
	std::string client = service("t", "run=" + scenario,
	                             once_long() + "\tneeds vfs device_manager loader" +
	                                 (files.on ? " syslog_daemon debug_server\n" : "\n"));
	if (!program.empty()) {
		const std::string image = "system/test/service\n";
		client.replace(client.find(image), image.size() - 1, "system/test/" + program);
		o.bootfs.push_back("file system/test/" + program + " " + program + " exec");
	}
	table += client;
	if (off) {
		table += service("registrar", "ready run=turn-off wait", "\tpolicy restart\n\tneeds t\n");
	}
	std::vector<FakeDevice> disks{{.name = "virtio_block",
	                               .extra = "\tclass block\n\tdma yes\n",
	                               .line = true,
	                               .program = "virtio_block",
	                               .virtio = disk}};
	if (file >= 0) { // the disk's blocks are in a file, and its driver takes these words
		o.files = {file};
		disks = {{.name = "fake_block",
		          .words = words,
		          .extra = "\tclass block\n\tdma yes\n",
		          .program = "fake_block"}};
	}
	if (second != nullptr) {
		disks.push_back(disks.front());
		disks.back().page = 1;
		disks.back().virtio = second;
	}
	DeviceBoot b(disks, table, {}, o, false, files);
	if (!off) {
		const bool passed = b.passes(scenario);
		if (log != nullptr) {
			*log = b.host().log();
		}
		return passed;
	}
	b.host().wait_log("safe to turn off");
	const bool in_time = b.host().log().find("did not stop in time") == std::string::npos;
	return b.ends() && in_time;
}

} // namespace

// Images from a volume's files, and a program started from one (LLD-03.3 §8).
KTEST_CASE(kfs, loader)
{
	const auto disk = made();
	CHECK(kfs_run(disk, "kfs-loader"));
}
KTEST_CASE(kfs, launch_swap)
{
	CHECK(kfs_run(made(), "launch-swap", nullptr, false, "", nullptr,
	              flaw("again") ? "service-again" : ""));
}
// Mounting, files, `cache.same` and `cache.unmapped`.
KTEST_CASE(kfs, files)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	CHECK(kfs_run(disk, "kfs-files"));
	// The machine ended like a power cut: what is on the disk is a whole volume.
	const kfs::CheckReport r = checked(*disk);
	CHECK_MSG(r.ok(), r.problems.empty() ? "" : r.problems[0].c_str());
	After a(*disk);
	REQUIRE(a.fs.mount().done());
	kfs::DirEntry e;
	std::string text;
	REQUIRE(a.fs.run([&] { return a.fs.engine.lookup(kfs::kRootIno, "data.bin", e); }).done());
	REQUIRE(a.fs.read_all(e.ino, text).done());
	// The sync and the commits after it: also what was stored through the mappings.
	CHECK(text.size() == 3 << 20 && text[(2 << 20) - 1] == 'p' && text[2 << 20] == 'q' &&
	      text[4096 * 9 + 7] == '#' && text[(2 << 20) + 17] == '%');
}

// LLD-06.4 §4.9: the disk has places that take no write. The clients see nothing of it.
KTEST_CASE(kfs, worn)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	{
		After a(*disk);
		REQUIRE(a.fs.mount(true).done());
		for (const auto& [at, blocks] : a.fs.engine.tree_free().runs()) {
			for (const uint64_t far : {3, 50, 700, 1500}) {
				if (blocks > far + 8) {
					disk->worn[kFirst + (at + far) * 8] = kFirst + (at + far) * 8 + 8;
				}
			}
		}
	}
	CHECK(kfs_run(disk, "kfs-files"));
	CHECK(disk->refused > 3); // each is tried three times
	const kfs::CheckReport r = checked(*disk);
	CHECK_MSG(r.ok(), r.problems.empty() ? "" : r.problems[0].c_str());
}

// `cache.supplied-dirty`, and the cache at its budget.
KTEST_CASE(kfs, pressure)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	CHECK(kfs_run(disk, "kfs-pressure", "trust-kernel"));
	CHECK(checked(*disk).ok());
}

// LLD-06.5: indexes, queries and tokens through the real server.
KTEST_CASE(kfs, query)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	CHECK(kfs_run(disk, "kfs-query"));
	CHECK(checked(*disk).ok());
}

// HLD-06 §5.2: the Storage Kit's classes, libbe's own, in a team of their own against the vfs and
// the real server.
KTEST_CASE(kfs, storage_kit)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	std::string program = "storagekit";
	for (const char* control : {"one-page", "all-rights", "no-bound", "stop-late", "type-counts"}) {
		if (flaw(control)) {
			program += std::string("-") + control;
		}
	}
	CHECK(kfs_run(disk, "storage-kit", nullptr, false, "", nullptr, program));
	CHECK(checked(*disk).ok());
}

// `notice.restart` through the kit: its thread registers the watches again with the new server,
// and tells the targets that they may have missed something.
KTEST_CASE(kfs, storage_kit_restart)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	CHECK(kfs_run(disk, "storage-kit-restart", nullptr, false, "", nullptr,
	              flaw("no-rewatch") ? "storagekit-no-rewatch" : "storagekit"));
}

// LLD-06.6: a session's notices, watches and a live query's updates through the real server.
KTEST_CASE(kfs, notices)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	CHECK(kfs_run(disk, "kfs-notices"));
	CHECK(checked(*disk).ok());
}

// `notice.restart`.
KTEST_CASE(kfs, notices_restart)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	CHECK(kfs_run(disk, "kfs-notices-restart"));
}

// `cache.unmapped` with a program that ends without a word.
KTEST_CASE(kfs, mapped_dies)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	CHECK(kfs_run(disk, "kfs-mapped", nullptr, false,
	              service("u", "run=kfs-mapped-dies", once_long() + "\tneeds vfs\n")));
	CHECK(checked(*disk).ok());
}

// `kfs.stall` with the real server: while a sync waits for a disk that takes its time, others are
// served.
KTEST_CASE(kfs, stall)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	disk->quiet_from_flush = std::chrono::milliseconds(300);
	CHECK(kfs_run(disk, "kfs-stall", "wait-here", false,
	              service("u", "run=kfs-stall-sync", once_long() + "\tneeds vfs\n")));
	CHECK(checked(*disk).ok());
}

// `cache.fault-storm`.
KTEST_CASE(kfs, storm)
{
	CHECK(kfs_run(made(), "kfs-storm"));
}

// `fs.restart` and `fs.version` with the real server.
KTEST_CASE(kfs, restart)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	CHECK(kfs_run(disk, "kfs-restart"));
	CHECK(checked(*disk).ok());
}

// `kfs.driver-death`: the driver ends at one command or another, with what the disk's cache had
// and without. No server ends, no sync fails, and the disk has everything.
KTEST_CASE(kfs, driver_death)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	REQUIRE(disk != nullptr);
	const std::vector<uint8_t> image = disk->bytes();
	static std::deque<std::string> texts; // a failure keeps the pointer
	for (uint32_t run = 0; run < 48; run++) {
		// Each command up to the 40th without the cache, and a few with it.
		const bool with_cache = run >= 40;
		const uint32_t cut = with_cache ? 1 + (run - 40) * 5 : run + 1;
		const std::string words[] = {"file=0", "cut=" + std::to_string(cut),
		                             with_cache ? "kept=1" : "kept=0"};
		std::string& text = texts.emplace_back(words[1] + " " + words[2]);
		const int file = memfd_create("disk", MFD_CLOEXEC);
		REQUIRE(file >= 0 && pwrite(file, image.data(), image.size(), 0) == ssize_t(image.size()));
		std::string log;
		CHECK_MSG(kfs_run(disk, "kfs-driver-death", "forget", false, "", &log, "", {}, nullptr,
		                  file, {words[0], words[1], words[2]}),
		          text.c_str());
		CHECK_MSG(count(log, "): ended, 9") == 1, text.c_str());
		CHECK_MSG(count(log, " vfs: ") == 0, text.c_str()); // no server ended
		CHECK(pread(file, disk->bytes().data(), image.size(), 0) == ssize_t(image.size()));
		const kfs::CheckReport r = checked(*disk);
		const std::string& problem =
		    texts.emplace_back(text + (r.problems.empty() ? "" : ": " + r.problems[0]));
		CHECK_MSG(r.ok(), problem.c_str());
		close(file);
	}
}

// The system is turned off: the server is told to stop, commits, and marks the volume clean.
KTEST_CASE(kfs, stop)
{
	const std::shared_ptr<VirtioDisk> disk = made();
	CHECK(kfs_run(disk, "kfs-mounted", nullptr, true));
	const kfs::CheckReport r = checked(*disk);
	CHECK_MSG(r.ok(), r.problems.empty() ? "" : r.problems[0].c_str());
	After a(*disk);
	REQUIRE(a.fs.mount().done());
	CHECK_MSG((a.fs.engine.superblock().flags & kfs::kSuperClean) != 0 ||
	              a.fs.engine.mounted_txn() != 0,
	          "mounted");
	kfs::DirEntry e;
	std::string text;
	REQUIRE(a.fs.run([&] { return a.fs.engine.lookup(kfs::kRootIno, "at-the-end", e); }).done());
	REQUIRE(a.fs.read_all(e.ino, text).done());
	CHECK(text == pattern(70'000, 7)); // no sync had seen it
}

// `vfs.boot` (LLD-06.2 §8): the volume whose superblock says SYSTEM gives `/system` and `/home`.
KTEST_CASE(kfs, root_flag)
{
	CHECK(kfs_run(made(true), "kfs-root", nullptr, false, "\targ root=flag\n"));
}
// The volume that `kaos.root` names by its UUID, whatever its superblock says.
KTEST_CASE(kfs, root_uuid)
{
	CHECK(kfs_run(made(), "kfs-root", nullptr, false, std::string("\targ root=") + kUuid + "\n"));
}
// Two that say SYSTEM: the first in LIST's order is taken, also when its disk is slow.
KTEST_CASE(kfs, root_order)
{
	const auto first = made(true), second = made(true, false, "another system");
	first->quiet_from_read = std::chrono::milliseconds(700);
	CHECK(kfs_run(first, "kfs-root-order", "any-order", false, "\targ root=flag\n", nullptr, "", {},
	              second));
}
// ... but not for ever: at the end of the wait it is the one that is there.
KTEST_CASE(kfs, root_order_late)
{
	const auto first = made(true, false, "another system"), second = made(true);
	first->quiet_from_read = std::chrono::milliseconds(3000);
	CHECK(kfs_run(first, "kfs-root-order", nullptr, false,
	              "\targ root=flag\n\targ boot-wait=1500\n", nullptr, "", {}, second));
}
// A disk that comes late is waited for.
KTEST_CASE(kfs, root_late)
{
	const auto disk = made(true);
	disk->quiet_from_start = std::chrono::milliseconds(1500);
	std::string log;
	CHECK(kfs_run(disk, "kfs-root", nullptr, false, "\targ root=flag\n", &log));
	CHECK(count(log, "/system is the boot image") == 0);
}
// Its server ends three times: the volume is given up, and `/system` is the boot image's.
KTEST_CASE(kfs, root_lost)
{
	std::string log;
	CHECK(kfs_run(made(true), "kfs-root-lost", nullptr, false, "\targ root=flag\n", &log));
	CHECK(count(log, "/system is the boot image: the volume with the system is gone") == 1);
}
// The named volume never comes, and one that says SYSTEM is there: after the wait `/system` is
// the boot image's, and the vfs is ready then.
KTEST_CASE(kfs, root_never)
{
	std::string log;
	CHECK(kfs_run(made(true), "kfs-noroot", "any-root", false,
	              "\targ root=00000000-0000-0000-0000-000000000001\n\targ boot-wait=1500\n", &log));
	CHECK(count(log, "the volume with the system did not come") == 1);
}
// `kaos.root=none`: nothing is waited for, whatever a volume says.
KTEST_CASE(kfs, root_none)
{
	std::string log;
	CHECK(kfs_run(made(true), "kfs-noroot", nullptr, false, "\targ root=none\n", &log));
	CHECK(count(log, "did not come") == 0);
}

// ---- The log and the crash reports (LLD-03.7 §8) ----

namespace {

bool files_run(const std::shared_ptr<VirtioDisk>& disk, const std::string& scenario,
               const std::string& log = "", const std::string& daemon = "",
               const std::string& debug = "")
{
	Files files{.on = true, .log = log};
	if (!daemon.empty()) {
		files.other = {"syslog_daemon", daemon};
	} else if (!debug.empty()) {
		files.other = {"debug_server", debug};
	}
	return kfs_run(disk, scenario, nullptr, false, "\targ root=flag\n", nullptr, "", files);
}

} // namespace

// `log.rotate`, `log.early`.
KTEST_CASE(kfs, log_files)
{
	const auto disk = made(true, true);
	CHECK(files_run(disk, "log-files", "\targ file-max=32768\n"));
	CHECK(checked(*disk).ok());
}
// `log.restart`, of the daemon and of the volume's server.
KTEST_CASE(kfs, log_restart)
{
	std::string daemon = "syslog_daemon-orders";
	for (const char* c : {"trust", "no-stamp"}) {
		daemon = flaw(c) ? std::string("syslog_daemon-") + c : daemon;
	}
	CHECK(files_run(made(true, true), "log-restart", "", daemon));
}
KTEST_CASE(kfs, log_block)
{
	CHECK(files_run(made(true, true), "log-block", "", flaw("waits") ? "syslog_daemon-waits" : ""));
}
KTEST_CASE(kfs, crash_files)
{
	const auto disk = made(true, true);
	CHECK(files_run(disk, "crash-files"));
	CHECK(checked(*disk).ok());
}
// `crash.vfs`: the vfs itself faults; and a volume hangs.
KTEST_CASE(kfs, crash_vfs)
{
	CHECK(files_run(made(true, true), "crash-vfs"));
}
KTEST_CASE(kfs, crash_hang)
{
	CHECK(files_run(made(true, true), "crash-hang", "", "",
	                flaw("report-first") ? "debug_server-report-first" : ""));
}
