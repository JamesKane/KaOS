// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The clients of virtio.cpp's drivers, on the emulated machine alone: tests/qemu/devices*.qtest.
#include "service_devices.hpp"

#include <kaos/abi/structs.h>
#include <kaos/abi/support.h>

namespace scenario {

using namespace kaos;
using devices::DriverRecord;
using devices::TrustedRecord;

namespace {

constexpr const char* kDisk = "disk/disk/0/raw";

uint64_t frames_free()
{
	return __atomic_load_n(&self().support->frames_free, __ATOMIC_RELAXED);
}
// The driver with that name.
DriverRecord named(kstd::StrView name, uint32_t state, uint32_t start = 0)
{
	for (const uint64_t until = now() + 30 * kSecond;; pause_ms(10)) {
		uint64_t at = 0;
		do {
			TrustedRecord t;
			if (manager().trusted(service::me(), at, t) != KAOS_DEV_DONE) {
				break;
			}
			if (t.driver() == name && t.live) {
				const DriverRecord d = driver(t.path());
				if (d.state == state && d.start_number >= start) {
					return d;
				}
			}
		} while (at != 0);
		NEED(now() < until, state);
	}
}
// 4096 bytes of the disk that tools/qemu-run makes.
uint64_t hash_at(uint64_t sector)
{
	uint64_t h = fake::kHashStart;
	for (uint32_t i = 0; i < 4096; i++) {
		h = fake::hash(h, static_cast<uint8_t>(sector + i / 512 + i % 512));
	}
	return h;
}

// The whole disk, and random numbers.
void virtio_io()
{
	Open disk(kDisk), random("random/random/0");
	for (uint64_t sector = 0; sector < 128; sector += 8) {
		const uint64_t s = disk.ask(fake::kRead, sector);
		NEED(s == KAOS_DEV_DONE, s);
		NEED(disk.one == hash_at(sector), sector);
	}
	uint64_t last = 0;
	for (uint32_t i = 0; i < 20; i++) {
		const uint64_t s = random.ask(fake::kRead);
		NEED(s == KAOS_DEV_DONE && random.one != last, s);
		last = random.one;
	}
}

// The driver is ended while its device has two megabytes to write.
void proof()
{
	(void)named("disk", KAOS_PART_RUNNING);
	{
		Open disk(kDisk);
		NEED(disk.ask(fake::kRun) == KAOS_DEV_DONE, 0);
		disk.die();
	}
	bool quarantined = false;
	for (const uint64_t until = now() + 20 * kSecond;; pause_ms(1)) {
		// Its pages are nobody's, until the next one has stopped the device.
		uint64_t at = 0;
		bool held = false, live = false;
		do {
			TrustedRecord t;
			if (manager().trusted(service::me(), at, t) != KAOS_DEV_DONE) {
				break; // it has become shorter
			}
			if (t.driver() == "disk") {
				held = held || (t.quarantined && t.pages >= 512);
				live = live || t.live;
			}
		} while (at != 0);
		quarantined = quarantined || held;
		if (quarantined && live && !held) {
			break;
		}
		NEED(now() < until, held);
	}
	(void)named("disk", KAOS_PART_RUNNING, 2);
	Open disk(kDisk);
	NEED(disk.ask(fake::kRead, 0) == KAOS_DEV_DONE, 0);
}

// `vfs`, while `debug_server` ends the manager twice.
void load()
{
	uint64_t generation = 0, first = 0, before = 0;
	find_manager(first);
	generation = first;
	for (uint32_t good = 0, starts = 0; starts < 2 || good < 200;) {
		for (const Open disk(kDisk);;) {
			const uint64_t sector = uint64_t{8} * (good % 16);
			const kaos_sysret r = disk.raw(fake::kRead, sector);
			if (r.status != KAOS_OK || r.r1 != KAOS_DEV_DONE || words()[0] != KAOS_DEV_DONE) {
				break;
			}
			NEED(words()[1] == hash_at(sector), sector);
			if (++good == 50 && starts == 0) {
				pause_ms(700); // the kernel writes it now and then
				before = frames_free();
			}
			if (good >= 200 && starts == 2) {
				break;
			}
		}
		if (starts < 2) {
			while (generation == first + starts) { // the next one
				find_manager(generation);
			}
			starts++;
			good = 0;
		}
	}
	pause_ms(700);
	const uint64_t after = frames_free();
	NEED(after + 256 > before, before - after); // the driver has 512 and more
}
void end_manager()
{
	for (uint32_t twice = 0; twice < 2; twice++) {
		(void)named("disk", KAOS_PART_RUNNING);
		pause_ms(2000); // it is in use
		end_manager_once();
	}
}

} // namespace

void end_manager_once()
{
	for (uint32_t i = 0;; i++) {
		words()[0] = i;
		const kaos_sysret r = call(self().init, KAOS_INIT_SERVICE, 1);
		NEED(r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE, i);
		if (kstd::StrView(reinterpret_cast<const char*>(&words()[6]), words()[5]) ==
		    "device_manager") {
			words()[0] = i;
			break;
		}
	}
	uint64_t before = 0, after = 0;
	const uint64_t index = words()[0];
	find_manager(before);
	words()[0] = index;
	const kaos_sysret r = call(self().init, KAOS_INIT_SERVICE_DOMAIN, 1);
	NEED(r.status == KAOS_OK && r.r1 == KAOS_INIT_DONE, r.r1);
	kaos_handle_t domain = words()[kaos_meta_words(r.r2) - 1];
	NEED(kcall(KAOS_SYS_DOMAIN_KILL, domain, 9).status == KAOS_OK, 0);
	service::close(domain);
	do {
		find_manager(after);
	} while (after == before);
}

const Scenario kVirtioScenarios[] = {{"virtio-io", virtio_io},
                                     {"proof", proof},
                                     {"load", load},
                                     {"end-manager", end_manager},
                                     {nullptr, nullptr}};

} // namespace scenario
