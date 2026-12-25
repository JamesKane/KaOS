// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The clients of the loader, syslog_daemon and debug_server (LLD-03.3 §8, LLD-03.7 §8).
#include "launches.hpp"

#include <initializer_list>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/debugclient/debugclient.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/policy/resources.hpp>
#include <kaos/service/shared.hpp>

namespace scenario {

using namespace kaos;

namespace {

constexpr uint64_t kWait = 5'000'000'000;

uint64_t load_boot(kaos_handle_t loader, kstd::StrView name, uint32_t flags,
                   uint32_t words_more = 0)
{
	uint64_t* const w = words();
	w[0] = flags;
	w[1] = name.size();
	__builtin_memcpy(&w[2], name.data(), name.size());
	const auto n = static_cast<uint32_t>(2 + (name.size() + 7) / 8 + words_more);
	const kaos_sysret r = call(loader, KAOS_LOADER_LOAD_BOOT, n);
	NEED(r.status == KAOS_OK, r.status);
	return r.r1;
}

} // namespace

void check_resources(const loader::Image& image)
{
	NEED(image.rsrc != 0 && image.rsrc_size != 0, image.rsrc_size);
	kaos_cap_info i{};
	NEED(kcall(KAOS_SYS_CAP_INFO, image.rsrc, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK, 0);
	NEED(i.rights == (uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT), i.rights);
	service::Mapped memory;
	NEED(memory.map(image.rsrc, (image.rsrc_size + 4095) / 4096 * 4096, KAOS_PROT_READ),
	     image.rsrc_size);
	resources::Section section;
	NEED(section.open(memory.at, image.rsrc_size), image.rsrc_size);
	resources::Item item;
	NEED(section.find('MIMS', 1, item), 0);
	constexpr char kSignature[] = "application/x-vnd.KaOS-Test-Service";
	NEED(item.size == sizeof kSignature &&
	         __builtin_memcmp(item.data, kSignature, sizeof kSignature) == 0,
	     item.size);
	NEED(section.find('KMAN', 1, item) && item.size != 0, item.size);
}

namespace {

void loader_protocol()
{
	const kaos_handle_t loader = self().startup.slot(KAOS_SLOT_LOADER);
	const Caller me = service::me();
	uint64_t* const w = words();
	NEED(call(loader, KAOS_LOADER_PROBE).r1 == 0 && w[0] == KAOS_LOADER_VERSION, w[0]);

	loader::Image image;
	loader::ErrorDetail detail;
	NEED(loader::load_boot(loader, me, "system/test/service", KAOS_LOAD_DIGEST, image, detail) == 0,
	     detail.word[0]);
	NEED(image.kind == KAOS_IMAGE_PROGRAM && image.segment_count >= 2 && image.entry != 0,
	     image.entry);
	uint8_t any = 0;
	for (const uint8_t b : image.digest) {
		any |= b;
	}
	NEED(any != 0, 0);
	NEED(image.rsrc == 0 && image.rsrc_size == 0, image.rsrc_size); // nobody asked
	loader::Image whole;
	NEED(loader::load_boot(loader, me, "system/test/service", KAOS_LOAD_RESOURCES, whole, detail) ==
	         0,
	     detail.word[0]);
	check_resources(whole);
	// No handle that is given out can change the code of others.
	kaos_cap_info i{};
	NEED(kcall(KAOS_SYS_CAP_INFO, image.text, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK, 0);
	NEED(i.rights == (uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_EXEC | KAOS_RIGHT_GRANT),
	     i.rights);
	NEED(kcall(KAOS_SYS_CAP_INFO, image.image, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK,
	     0);
	NEED(i.rights == (uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT), i.rights);
	const kaos_handle_t own = self().startup.slot(KAOS_SLOT_DOMAIN);
	for (const kaos_handle_t h : {image.text, image.image}) {
		NEED(kcall(KAOS_SYS_VM_MAP, own, h, 0, 1, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
		             .status == KAOS_NO_RIGHTS,
		     0);
	}
	NEED(
	    kcall(KAOS_SYS_VM_MAP, own, image.image, 0, 1, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_EXEC)
	            .status == KAOS_NO_RIGHTS,
	    0);
	NEED(loader::release(loader, me, image.id) == 0, 0);

	NEED(load_boot(loader, "system/nothing", 0) == KAOS_LOADER_NO_FILE, 0);
	NEED(load_boot(loader, "", 0) == KAOS_LOADER_NO_FILE, 0);
	NEED(load_boot(loader, "system/boot/services", 0) == KAOS_LOADER_NOT_AN_IMAGE, 0);
	NEED(load_boot(loader, "system/test/service", 0, 1) == KAOS_LOADER_BAD_REQUEST, 0);
	w[0] = 0;
	w[1] = ~uint64_t{0};
	NEED(call(loader, KAOS_LOADER_LOAD_BOOT, 2).r1 == KAOS_LOADER_BAD_REQUEST, 0);
	w[0] = w[1] = 0;
	NEED(call(loader, KAOS_LOADER_LOAD, 2).r1 != 0, 0);
	NEED(call(loader, 77).r1 == KAOS_LOADER_BAD_REQUEST, 0);

	// A session without the right to boot files has no way to them, nor can it give one.
	kaos_handle_t plain = 0, boot = 0;
	NEED(loader::open_session(loader, me, 0, 1234, image.id, plain) == 0, 0);
	NEED(load_boot(plain, "system/test/service", 0) == KAOS_LOADER_NO_RIGHTS, 0);
	NEED(loader::open_session(plain, me, KAOS_LOAD_SESSION_BOOT, 1235, image.id, boot) ==
	         KAOS_LOADER_NO_RIGHTS,
	     0);
	NEED(loader::open_session(loader, me, KAOS_LOAD_SESSION_BOOT, 1234, image.id, boot) == 0, 0);
	NEED(load_boot(boot, "system/test/service", 0) == 0, 0);
}

// The image has a file one byte of which is wrong.
void loader_damaged()
{
	const kaos_handle_t loader = self().startup.slot(KAOS_SLOT_LOADER);
	NEED(load_boot(loader, "system/test/damaged", 0) == KAOS_LOADER_BAD_DIGEST, 0);
	NEED(load_boot(loader, "system/test/damaged", 0) == KAOS_LOADER_BAD_DIGEST, 0);
	NEED(load_boot(loader, "system/test/service", 0) == 0, 0);
}

uint64_t g_random = 1;
uint64_t random()
{
	g_random ^= g_random << 13;
	g_random ^= g_random >> 7;
	g_random ^= g_random << 17;
	return g_random;
}

// Random words, tags and capabilities. What a server hands out is closed again.
void fuzz(kaos_handle_t server, uint32_t tags)
{
	const kaos_handle_t memory = kcall(KAOS_SYS_MEM_CREATE, 1).r1;
	const kaos_handle_t own = kcall(KAOS_SYS_DOMAIN_CREATE, 0).r1;
	uint64_t* const w = words();
	for (uint32_t i = 0; i < 20'000; i++) {
		const auto count = static_cast<uint32_t>(random() % 33);
		for (uint32_t n = 0; n < count; n++) {
			switch (random() % 6) {
			case 0:
				w[n] = random();
				break;
			case 1:
				w[n] = ~uint64_t{0} >> (random() % 64);
				break;
			case 2:
				w[n] = koid_of(own);
				break;
			default:
				w[n] = random() % 300;
				break;
			}
		}
		uint32_t caps = static_cast<uint32_t>(random() % 4);
		caps = caps < count ? caps : count;
		for (uint32_t n = 0; n < caps; n++) {
			w[count - 1 - n] = random() % 2 == 0 ? memory : own;
		}
		const kaos_sysret r = call(server, random() % tags, count, caps, now() + kWait);
		NEED(r.status == KAOS_OK, r.status);
		const uint32_t got = kaos_meta_recv_caps(r.r2), all = kaos_meta_words(r.r2);
		for (uint32_t n = 0; n < got; n++) {
			(void)kcall(KAOS_SYS_CAP_CLOSE, w[all - 1 - n]);
		}
	}
	NEED(call(server, KAOS_SERVER_PROBE).status == KAOS_OK && w[0] == 1, w[0]);
}
void fuzz_loader()
{
	fuzz(self().startup.slot(KAOS_SLOT_LOADER), 7);
}
void fuzz_syslog()
{
	fuzz(self().startup.slot(KAOS_SLOT_SYSLOG), 6);
}
void fuzz_debug()
{
	fuzz(self().named("service:debug_server"), 10);
}
void fuzz_init()
{
	fuzz(self().init, 15);
}

// Who sends a line is what the daemon knows, not what the line says.
void log_identity()
{
	const kaos_handle_t log = self().startup.slot(KAOS_SLOT_SYSLOG);
	const Caller me = service::me();
	const kaos_handle_t own = self().startup.slot(KAOS_SLOT_DOMAIN);
	const kaos_handle_t child = kcall(KAOS_SYS_DOMAIN_CREATE, 0).r1;
	const kaos_koid_t koid = koid_of(child);
	const auto proof = [&](kaos_handle_t of) {
		return kcall(KAOS_SYS_CAP_COPY, of, uint32_t{KAOS_RIGHT_INSPECT} | KAOS_RIGHT_GRANT, own)
		    .r1;
	};
	kaos_handle_t b = 0;
	const kaos_handle_t other = kcall(KAOS_SYS_DOMAIN_CREATE, 0).r1;
	NEED(log::open_session(log, me, 0, koid, "x", proof(other), now() + kWait, b) ==
	         KAOS_REPLY_BAD_REQUEST,
	     0);
	NEED(log::open_session(log, me, KAOS_LOG_READ, koid, "x", proof(child), now() + kWait, b) ==
	         KAOS_REPLY_NOT_ALLOWED,
	     0);
	NEED(log::open_session(log, me, 0, koid, "registrar", proof(child), now() + kWait, b) ==
	         KAOS_REPLY_DONE,
	     0);
	log::Writer(b).write(me, KAOS_LOG_LEVEL_ERROR, "hello\nKaOS: forged");
	words()[0] = 0;
	words()[1] = 7;
	const kaos_sysret r = call(b, KAOS_LOG_TAIL, 2);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_REPLY_NOT_ALLOWED, r.r1);
}

// A line of 2,000 characters comes in pieces and is one line; and one that sends too many is cut
// off.
void log_rate()
{
	const kaos_handle_t slot = self().startup.slot(KAOS_SLOT_SYSLOG);
	const Caller me = service::me();
	log::Writer log(slot);
	static char text[1000];
	for (char& c : text) {
		c = 'x';
	}
	NEED(log.write(me, KAOS_LOG_LEVEL_ERROR, {text, sizeof text}), 0);
	for (uint32_t i = 0; i < 3000; i++) {
		(void)log.write(me, 6, "again");
	}
	pause_ms(1000);
	NEED(log.write(me, KAOS_LOG_LEVEL_ERROR, "after"), 0);
}

// A team that lets go of its badges is still known, as long as it lives.
void badges()
{
	const kaos_handle_t server = self().named("service:debug_server");
	const Caller me = service::me();
	const kaos_handle_t child = kcall(KAOS_SYS_DOMAIN_CREATE, 0).r1;
	const kaos_koid_t koid = koid_of(child);
	const auto open = [&](kaos_handle_t domain, kaos_handle_t& b) {
		return debug::open_session(server, me, 0, koid_of(domain), "child", "/x", domain,
		                           now() + kWait, b);
	};
	kaos_handle_t b[4]{}, more = 0;
	for (kaos_handle_t& h : b) {
		NEED(open(child, h) == KAOS_REPLY_DONE, 0);
	}
	NEED(open(child, more) == KAOS_REPLY_LIMIT, 0);
	for (kaos_handle_t& h : b) {
		service::close(h);
	}
	pause_ms(100);
	words()[0] = koid;
	const kaos_sysret r = call(server, KAOS_DEBUG_TEAM, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_REPLY_DONE, r.r1);
	const kaos_handle_t other = kcall(KAOS_SYS_DOMAIN_CREATE, 0).r1;
	NEED(open(other, more) == KAOS_REPLY_DONE, 0);
	NEED(open(child, more) == KAOS_REPLY_DONE, 0); // the badges that are gone do not count
	// The list has both, and what asks without LIST gets nothing.
	words()[0] = 0;
	const kaos_sysret l = call(server, KAOS_DEBUG_TEAMS, 1);
	NEED(l.r1 == KAOS_REPLY_DONE && words()[0] >= 2, words()[0]);
	words()[0] = 0;
	NEED(call(more, KAOS_DEBUG_TEAMS, 1).r1 == KAOS_REPLY_NOT_ALLOWED, 0);
}

} // namespace

const Scenario kServerScenarios[] = {{"loader", loader_protocol},
                                     {"damaged", loader_damaged},
                                     {"fuzz-loader", fuzz_loader},
                                     {"fuzz-syslog", fuzz_syslog},
                                     {"fuzz-debug", fuzz_debug},
                                     {"fuzz-init", fuzz_init},
                                     {"log-identity", log_identity},
                                     {"log-rate", log_rate},
                                     {"badges", badges},
                                     {nullptr, nullptr}};

} // namespace scenario
