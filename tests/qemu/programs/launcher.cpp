// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The first program where the program under test is a real one, with runtime_loader and libroot: it
// plays `init` and the loader service (LLD-03.1 §4.1, LLD-03.3 §4.7) for every file of the boot
// image under system/test/run/, one after the other, and logs how each ended:
//   launcher: <name> ended <code>
//   launcher: <name> did not start: <runtime_loader's words>
#include "p1.hpp"

#include <kaos/abi/ipc.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/launch/launch.hpp>
#include <kaos/loader/boot.hpp>
#include <libc-min/string.h>

using namespace p1;
namespace launch = kaos::launch;
namespace loader = kaos::loader;

const char* const p1::kProgram = "launcher";

namespace {

constexpr kstd::StrView kPrefix = "system/test/run/";
constexpr u64 kSession = 1, kFaults = 2; // badges

loader::BootImages g_images;
launch::Launcher g_launcher;
kaos_handle_t g_endpoint;

kaos_handle_t badge(u64 value)
{
	const kaos_sysret r = call(KAOS_SYS_BADGE_MINT, g_endpoint, value);
	check(r.status == KAOS_OK, "badge_mint");
	return r.r1;
}

struct Hex {
	explicit Hex(u64 v)
	{
		for (u32 i = 0; i < 16; i++) {
			text[i] = "0123456789abcdef"[v >> (60 - 4 * i) & 15];
		}
	}
	char text[17]{};
};

// Serves the team until its session is gone: then it has ended.
void serve()
{
	auto* const words = reinterpret_cast<u64*>(g_start->msg_page);
	for (;;) {
		const kaos_sysret r = call_short(KAOS_SYS_IPC_RECV, g_endpoint);
		if (r.status != KAOS_OK) {
			give_up("ipc_recv");
		}
		if (kaos_meta_from_kernel(r.r2) != 0) {
			if (r.r1 == KAOS_KMSG_BADGE_GONE) {
				if (r.r3 == kSession) {
					return;
				}
				continue;
			}
			Line() << "launcher: fault " << words[KAOS_FAULT_W_KIND] << " at "
			       << Hex(words[KAOS_FAULT_W_ADDRESS]).text << " pc "
			       << Hex(words[KAOS_FAULT_W_PC]).text << " sp "
			       << Hex(words[KAOS_FAULT_W_SP]).text;
			words[0] = KAOS_EXIT_FAULT;
			(void)call(KAOS_SYS_IPC_REPLY, r.r4, KAOS_VERDICT_KILL_DOMAIN, kaos_meta(1, 0));
			continue;
		}
		for (u32 i = 0; i < kaos_meta_recv_caps(r.r2); i++) { // no request of ours has any
			close(words[kaos_meta_words(r.r2) - 1 - i]);
		}
		u64 tag = KAOS_LOADER_BAD_REQUEST, meta = kaos_meta(0, 0);
		loader::Image image;
		if (r.r1 == KAOS_LOADER_LOAD_BOOT) {
			tag = g_images.serve(words, r.r2, meta, image);
		} else if (r.r1 == KAOS_LOADER_RELEASE) {
			tag = 0;
		}
		(void)call(KAOS_SYS_IPC_REPLY, r.r4, tag, meta);
		loader::BootImages::close(image);
	}
}

void run(kstd::StrView file)
{
	char path[256] = "/";
	memcpy(path + 1, file.data(), file.size());
	const char* const name = path + 1 + kPrefix.size();
	loader::Image image;
	loader::ErrorDetail detail;
	if (const u32 e = g_images.load(file, 0, image, detail); e != 0) {
		check(false, loader::error_text(e));
		return;
	}
	const kaos_handle_t session = badge(kSession), faults = badge(kFaults);
	const char* const argv[] = {path, "one", "two words"};
	const char* const envp[] = {"KAOS_TEST=yes", "EMPTY="};
	launch::Request r;
	r.exe = &image;
	r.path = path;
	r.argv = argv;
	r.argc = 3;
	r.envp = envp;
	r.envc = 2;
	r.flags = KAOS_STARTUP_BOOT;
	r.authorities = KAOS_AUTH_LOG;
	r.loader = session;
	r.sched = g_start->sched;
	r.faults = faults;
	r.boot_image = g_start->bootfs;
	launch::Team team;
	const u64 status = g_launcher.launch(r, team);
	loader::BootImages::close(image);
	close(session);
	if (status != KAOS_OK) {
		Line() << "launcher: " << name << " cannot be launched: status " << status;
		g_bad++;
		serve(); // the session of the team that was undone
		close(faults);
		return;
	}
	serve();
	kaos_domain_info d{};
	while (call(KAOS_SYS_DOMAIN_INFO, team.domain, reinterpret_cast<u64>(&d)).status == KAOS_OK &&
	       d.state != KAOS_DOMAIN_DEAD) {
		yield();
	}
	launch::Failure why;
	if (g_launcher.read_failure(team, why)) {
		Line() << "launcher: " << name << " did not start: " << why.text;
	}
	Line() << "launcher: " << name << " ended " << u64(d.exit_code);
	g_bad += d.exit_code != 0 ? 1 : 0;
	launch::Launcher::close(team);
	close(faults);
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	kaos_cap_info i{};
	check(call(KAOS_SYS_CAP_INFO, start->bootfs, reinterpret_cast<u64>(&i)).status == KAOS_OK,
	      "the boot image");
	const kaos::bootfs::Bytes bytes(view<u8>(start->bootfs, i.aux0), i.aux0 * kPage);
	loader::Image rld;
	loader::ErrorDetail detail;
	if (!g_images.open(start->bootfs, bytes, support)) {
		give_up("no image");
	}
	if (const u32 e = g_images.load("system/runtime_loader", 0, rld, detail); e != 0) {
		give_up(loader::error_text(e));
	}
	u8 seed[32];
	memcpy(seed, view<kaos_entropy_page>(start->entropy, 1)->seed, sizeof seed);
	g_launcher.open(support, start->domain, rld, seed);
	const kaos_sysret e = call(KAOS_SYS_ENDPOINT_CREATE);
	check(e.status == KAOS_OK, "endpoint_create");
	g_endpoint = e.r1;
	const kaos::bootfs::Bootfs& fs = g_images.files();
	u32 programs = 0;
	for (u32 n = 0; n < fs.count(); n++) {
		const kstd::StrView name = fs.name(n);
		if (name.size() > kPrefix.size() &&
		    memcmp(name.data(), kPrefix.data(), kPrefix.size()) == 0) {
			run(name);
			programs++;
		}
	}
	Line() << "launcher: programs=" << programs << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
