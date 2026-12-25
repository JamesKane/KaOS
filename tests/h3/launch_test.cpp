// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The registrar starts programs from a volume (LLD-03.4 §8): init, the vfs and KFS's real server,
// and applications (programs/app.cpp) that registered with it.
#include "devices_boot.hpp"
#include "harness.hpp"
#include "partition_fixture.hpp"

#include <fstream>
#include <iterator>
#include <map>

using namespace kaos::hosttest;
namespace kfs = kaos::kfs;

namespace {

constexpr uint32_t kDiskSectors = 72 * 2048, kFirst = 2048, kVolumeSectors = 64 * 2048;

std::string stub(const std::string& name)
{
	std::ifstream in(std::string(KAOS_HOST_STUBS "/") + name, std::ios::binary);
	return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct Volume {
	kaos::test::BlockSim sim{{.units = kVolumeSectors, .seed = 7}};
	kaos::test::Fs fs{sim};
	std::map<std::string, kfs::u64> directories{{"", kfs::kRootIno}};
	bool good = false;

	Volume()
	{
		kfs::FormatOptions options{.name = "system"};
		options.system = true;
		good = fs.format(options).done() && fs.mount().done();
	}
	kfs::u64 directory(const std::string& path)
	{
		if (const auto known = directories.find(path); known != directories.end()) {
			return known->second;
		}
		const size_t slash = path.rfind('/');
		const kfs::u64 above = directory(path.substr(0, slash));
		kfs::u64 ino = 0;
		good = good && fs.create(above, path.substr(slash + 1), kfs::kModeDir | 0755, ino).done();
		directories[path] = ino;
		return ino;
	}
	kfs::u64 file(const std::string& path, const std::string& text)
	{
		const size_t slash = path.rfind('/');
		kfs::u64 ino = 0;
		const kfs::u64 above = directory(path.substr(0, slash));
		good = good &&
		       fs.create(above, path.substr(slash + 1), kfs::kModeFile | 0755, ino).done() &&
		       fs.write(ino, 0, text).done();
		return ino;
	}
	void attribute(kfs::u64 ino, const char* name, uint32_t type, const std::string& value)
	{
		const std::string whole = value + '\0';
		good =
		    good && fs.run([&] {
			              return fs.engine.attr_write(
			                  ino, name, type, 0,
			                  {reinterpret_cast<const uint8_t*>(whole.data()), whole.size()}, true);
		              }).done();
	}
	void program(const std::string& path, const std::string& name, const std::string& signature)
	{
		attribute(file(path, stub(name)), "BEOS:APP_SIG", 'MIMS', "application/x-vnd." + signature);
	}
};

std::shared_ptr<VirtioDisk> made(bool services)
{
	Volume v;
	(void)v.file("/system/marker", "the system of the volume");
	for (const char* const d : {"/var/lib/registrar/mime_claims", "/var/log", "/tmp",
	                            "/home/config/settings/mime_db", "/home/config/cache"}) {
		(void)v.directory(d);
	}
	v.program("/apps/single/app", "app-single", "test-single");
	v.program("/apps/many/app", "app-many", "test-many");
	v.program("/apps/exclusive/app", "app-exclusive", "test-exclusive");
	v.program("/system/apps/tool/app", "app-tool", "test-tool");
	v.program("/apps/tool/app", "app-tool", "test-tool"); // the system's comes first
	v.program("/home/bin/app", "app-home", "test-home");
	v.program("/apps/liar/app", "app-many", "test-liar");
	(void)v.file("/apps/broken", std::string("\x7f"
	                                         "ELF",
	                                         4) +
	                                 std::string(5000, 'x'));
	(void)v.file("/home/secret", "a secret");
	if (services) {
		(void)v.file("/system/servers/launcher", stub("service-serves"));
		(void)v.file("/system/servers/two/launcher", stub("service-dies"));
		(void)v.file("/system/settings/services/10-serves",
		             "service serves # and more\n image /system/servers/launcher\n"
		             " signature application/x-vnd.test-serves\n arg serves\n arg word=2\n"
		             " needs vfs syslog_daemon\n authority realtime\n ready 60\n");
		(void)v.file("/system/settings/services/20-dies",
		             "service dies\n image /system/servers/two/launcher\n"
		             " signature application/x-vnd.test-dies\n arg dies\n"
		             " needs vfs serves\n ready 60\n");
	}
	v.attribute(v.file("/home/Documents/letter", "a letter"), "BEOS:TYPE", 'MIMS', "text/x-letter");
	v.attribute(v.directory("/system/data/mime_db/text"), "META:PREF_APP", 'MSIG',
	            "application/x-vnd.test-single");
	if (!v.good || !v.fs.settle().done() || !v.fs.unmount().done()) {
		return nullptr;
	}
	auto disk = std::make_shared<VirtioDisk>(kDiskSectors);
	partition_fixture::Disk image(512, kDiskSectors);
	image.gpt({{.first = kFirst, .last = kFirst + kVolumeSectors - 1, .name = u"data", .type = 1}});
	std::copy(v.sim.image().begin(), v.sim.image().end(),
	          image.bytes.begin() + ptrdiff_t{kFirst} * 512);
	disk->bytes() = image.bytes;
	return disk;
}

std::string own() // the registrar, or the control's
{
	for (const char* const f : {"own-exe", "wide-mount", "no-entry", "service-mounts", "all-types",
	                            "ref-ids", "any-policy", "no-wait"}) {
		if (flaw(f)) {
			return std::string("registrar-") + f;
		}
	}
	return "registrar";
}

bool launch_run(const std::string& scenario)
{
	const auto disk = made(scenario == "services");
	if (disk == nullptr) {
		return false;
	}
	Options o;
	o.bootfs = {"file system/servers/vfs vfs exec", "file system/servers/kfs-real kfs-real exec",
	            "file system/servers/" + own() + " " + own() + " exec",
	            "file system/test/launcher launcher exec"};
	std::string client =
	    service("t", "run=" + scenario, once_long() + "\tneeds vfs syslog_daemon registrar\n");
	const std::string from = "system/test/service";
	client.replace(client.find(from), from.size(), "system/test/launcher");
	const std::string table =
	    "service vfs\n\timage system/servers/vfs\n\tsignature application/x-vnd.kaos-vfs\n"
	    "\tpolicy critical\n\tgrant bootfs\n\tfaults init\n\tstop 10\n"
	    "\tneeds syslog_daemon device_manager loader\n\targ kfs=system/servers/kfs-real\n"
	    "\targ root=flag\n"
	    "service registrar\n\timage system/servers/" +
	    own() +
	    "\n\tsignature application/x-vnd.kaos-registrar\n\tpolicy restart\n\tendpoint keep\n"
	    "\tfaults init\n\tauthority log realtime\n\tmay-give realtime\n\tgrant domain-factory\n"
	    "\tneeds syslog_daemon loader vfs debug_server\n" +
	    client;
	DeviceBoot b({{.name = "virtio_block",
	               .extra = "\tclass block\n\tdma yes\n",
	               .line = true,
	               .program = "virtio_block",
	               .virtio = disk}},
	             table, {}, o, false, Files{.on = true});
	return b.passes(scenario);
}

} // namespace

KTEST_CASE(launch, one)
{
	CHECK(launch_run("one"));
}
KTEST_CASE(launch, queue)
{
	CHECK(launch_run("queue"));
}
KTEST_CASE(launch, single)
{
	CHECK(launch_run("single"));
}
KTEST_CASE(launch, names)
{
	CHECK(launch_run("names"));
}
KTEST_CASE(launch, own_exe)
{
	CHECK(launch_run("own-exe"));
}
KTEST_CASE(launch, restart)
{
	CHECK(launch_run("restart"));
}
KTEST_CASE(launch, mime)
{
	CHECK(launch_run("mime"));
}
KTEST_CASE(launch, kit)
{
	CHECK(launch_run("kit"));
}
KTEST_CASE(launch, mime_classes)
{
	CHECK(launch_run("mime-classes"));
}
KTEST_CASE(launch, papers)
{
	CHECK(launch_run("papers"));
}
KTEST_CASE(launch, shutdown)
{
	CHECK(launch_run("shutdown"));
}
KTEST_CASE(launch, services)
{
	CHECK(launch_run("services"));
}
