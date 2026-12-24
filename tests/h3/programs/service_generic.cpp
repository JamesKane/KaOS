// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Clients of the generic device protocol (LLD-05.4 §8): of fake.cpp's `generic` and `sized` devices
// on the host, and of virtio_rng in QEMU.
#include "service_devices.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/deviceclient/device.hpp>
#include <kaos/devices/serial.h>
#include <kaos/fs/namespace.hpp>
#include <new>

namespace scenario {

using namespace kaos;
using devices::Device;
using devices::DeviceInfo;

namespace {

kaos_handle_t open(kstd::StrView name, uint32_t access)
{
	for (const uint64_t until = now() + 30 * kSecond;; pause_ms(20)) {
		devices::NodeRecord n;
		kaos_handle_t h = 0;
		uint32_t tag = manager().find(service::me(), name, n);
		tag = tag == KAOS_DEV_DONE ? manager().open(service::me(), n.id, access, h) : tag;
		if (tag == KAOS_DEV_DONE) {
			return h;
		}
		NEED(now() < until, tag);
	}
}

// A message as a client may make it. The answer's words are in words().
struct Raw {
	kaos_handle_t to = 0;
	uint64_t operator()(uint64_t tag, std::initializer_list<uint64_t> w, uint32_t count,
	                    uint32_t caps = 0) const
	{
		uint32_t i = 0;
		for (const uint64_t v : w) {
			words()[i++] = v;
		}
		const kaos_sysret r = call(to, tag, count, caps);
		NEED(r.status == KAOS_OK, r.status);
		got = kaos_meta_words(r.r2);
		return r.r1;
	}
	mutable uint32_t got = 0;
};
std::byte pattern(uint32_t i)
{
	return static_cast<std::byte>(i * 7 + i / 251);
}

void device_calls()
{
	const char* const name = "input/pipe/0";
	const kaos_handle_t all = open(name, KAOS_ACCESS_ALL);
	const Raw may{all}, reads{open(name, KAOS_ACCESS_READ)}, writes{open(name, KAOS_ACCESS_WRITE)},
	    none{open(name, KAOS_ACCESS_CONTROL)};
	constexpr uint64_t kBad = KAOS_DEV_BAD_REQUEST, kNot = KAOS_DEV_NOT_ALLOWED,
	                   kDone = KAOS_DEV_DONE, kNothing = KAOS_DEV_WOULD_BLOCK;

	NEED(may(KAOS_DEV_PROBE, {}, 0) == kDone && may.got == 3 && words()[0] == 1 &&
	         words()[1] == KAOS_DEVICE_INPUT && words()[2] == 1,
	     may.got);
	NEED(none(KAOS_DEV_INFO, {}, 0) == kDone && none.got == 4 && words()[0] == KAOS_DEVICE_INPUT &&
	         words()[1] == 5 && words()[2] == ~uint64_t{0} && words()[3] == 1,
	     none.got);
	// Access.
	NEED(writes(KAOS_DEV_READ, {0, 1, 0}, 3) == kNot, 0);
	NEED(none(KAOS_DEV_READ, {0, 1, 0}, 3) == kNot, 0);
	NEED(reads(KAOS_DEV_WRITE, {0, 1, 0, 0}, 4) == kNot, 0);
	NEED(none(KAOS_DEV_REGION, {}, 0) == kNot, 0);
	NEED(reads(KAOS_DEV_CONTROL, {2, 0}, 2) == kNot, 0);
	NEED(none(KAOS_DEV_CONTROL, {2, 0}, 2) == kDone && words()[0] == 0, 0);
	NEED(reads(KAOS_DEV_CONTROL, {1, 3, 0x030201}, 3) == kDone && words()[0] == 3 &&
	         (words()[1] & 0xFFFFFF) == 0x010203,
	     words()[1]);
	NEED(may(KAOS_DEV_CONTROL, {99, 0}, 2) == KAOS_DEV_UNSUPPORTED, 0);
	NEED(may(13, {}, 0) == KAOS_DEV_UNSUPPORTED, 0);
	// Sizes and flags.
	NEED(may(KAOS_DEV_READ, {0, 225, 0}, 3) == kBad, 0);
	NEED(may(KAOS_DEV_READ, {0, 224, 0}, 3) == kNothing, 0);
	NEED(may(KAOS_DEV_READ, {0, 1, 2}, 3) == kBad, 0);
	NEED(may(KAOS_DEV_READ, {0, 1}, 2) == kBad, 0);
	NEED(may(KAOS_DEV_READ, {0, 1, 0, 0}, 4) == kBad, 0);
	NEED(may(KAOS_DEV_READ, {0, 1, 1}, 3) == kBad, 0); // it has no region yet
	NEED(may(KAOS_DEV_WRITE, {0, 1, 1}, 3) == kBad, 0);
	NEED(may(KAOS_DEV_WRITE, {0, 9, 0, 0}, 4) == kBad, 0); // nine bytes in one word
	NEED(may(KAOS_DEV_WRITE, {0, 225, 0}, 32) == kBad, 0);
	NEED(may(KAOS_DEV_WRITE, {0, ~uint64_t{0}, 0}, 3) == kBad, 0);
	NEED(may(KAOS_DEV_CONTROL, {1, 217}, 30) == kBad, 0);
	NEED(may(KAOS_DEV_CONTROL, {uint64_t{1} << 32, 0}, 2) == kBad, 0);
	NEED(may(KAOS_DEV_CONTROL, {1}, 1) == kBad, 0);
	NEED(may(KAOS_DEV_BELLS, {}, 0) == kBad, 0);
	NEED(may(KAOS_DEV_REGION, {0}, 1) == kBad, 0);
	// The region: the same one each time, and its bounds.
	NEED(may(KAOS_DEV_REGION, {}, 0) == kDone && may.got == 2 && words()[0] == 65536, may.got);
	kaos_handle_t first = words()[1];
	const uint64_t koid = koid_of(first);
	NEED(may(KAOS_DEV_REGION, {}, 0) == kDone, 0);
	kaos_handle_t second = words()[1];
	NEED(koid_of(second) == koid && koid != 0, koid);
	service::close(first);
	service::close(second);
	NEED(may(KAOS_DEV_READ, {0, 65537, 1}, 3) == kBad, 0);
	NEED(may(KAOS_DEV_READ, {0, 65536, 1}, 3) == kNothing, 0);
	// A whole message there and back.
	for (uint32_t i = 0; i < 28; i++) {
		words()[3 + i] = 0x0101'0101'0101'0101 * i;
	}
	NEED(may(KAOS_DEV_WRITE, {0, 224, 0}, 31) == kDone && words()[0] == 224, words()[0]);
	NEED(reads(KAOS_DEV_READ, {0, 224, 0}, 3) == kDone && words()[0] == 224 && reads.got == 29,
	     words()[0]);
	for (uint32_t i = 0; i < 28; i++) {
		NEED(words()[1 + i] == 0x0101'0101'0101'0101 * i, i);
	}
	// Sixteen regions, and the seventeenth.
	kaos_handle_t many[17]{};
	for (uint32_t i = 0; i < 17; i++) {
		many[i] = open(name, KAOS_ACCESS_READ);
		const uint64_t tag = Raw{many[i]}(KAOS_DEV_REGION, {}, 0);
		NEED(tag == (i < 15 ? uint64_t{KAOS_DEV_DONE} : uint64_t{KAOS_DEV_LIMIT}), i);
		if (tag == KAOS_DEV_DONE) {
			service::close(words()[1]);
		}
	}
	service::close(many[0]); // its region is free for another
	for (const uint64_t until = now() + 5 * kSecond;; pause_ms(1)) {
		if (Raw{many[16]}(KAOS_DEV_REGION, {}, 0) == kDone) {
			service::close(words()[1]);
			break;
		}
		NEED(now() < until, 0);
	}
}

// `vfs` reads what `input_server` writes, in uneven pieces, and each waits for the other.
constexpr uint32_t kStream = 200'000;
void stream_read()
{
	Device d(open("input/pipe/0", KAOS_ACCESS_READ));
	static std::byte bytes[5000];
	uint32_t blocked = 0;
	bool paused = false;
	for (uint32_t at = 0, i = 0; at < kStream; i++) {
		uint32_t n = 0;
		const uint32_t tag =
		    d.read(service::me(), 0, std::span(bytes).first(1 + size_t{i} * 37 % sizeof bytes), n);
		if (tag == KAOS_DEV_WOULD_BLOCK) {
			const uint32_t w = d.wait(service::me(), Device::kReadable, now() + 5 * kSecond);
			NEED(w == KAOS_DEV_DONE, w);
			blocked++;
			continue;
		}
		NEED(tag == KAOS_DEV_DONE && n != 0, tag);
		for (uint32_t k = 0; k < n; k++, at++) {
			NEED(bytes[k] == pattern(at), at);
		}
		if (!paused) {
			paused = true;
			pause_ms(50); // the pipe fills, and the writer has to wait
		}
	}
	NEED(blocked != 0, blocked);
}
void stream_write()
{
	Device d(open("input/pipe/0", KAOS_ACCESS_WRITE | KAOS_ACCESS_CONTROL));
	static std::byte bytes[3000];
	uint32_t blocked = 0;
	bool paused = false;
	for (uint32_t at = 0, i = 0; at < kStream; i++) {
		uint32_t want = 1 + i * 53 % 3000, n = 0;
		want = want < kStream - at ? want : kStream - at;
		for (uint32_t k = 0; k < want; k++) {
			bytes[k] = pattern(at + k);
		}
		const uint32_t tag = d.write(service::me(), 0, std::span(bytes).first(want), n);
		if (tag == KAOS_DEV_WOULD_BLOCK) {
			const uint32_t w = d.wait(service::me(), Device::kWritable, now() + 5 * kSecond);
			NEED(w == KAOS_DEV_DONE, w);
			blocked++;
			continue;
		}
		NEED(tag == KAOS_DEV_DONE && n != 0, tag);
		at += n;
		if (!paused && at > kStream / 2) {
			paused = true;
			pause_ms(50); // it empties, and the reader has to wait
		}
	}
	NEED(blocked != 0, blocked);
}

// A wait ends with the driver.
void stream_ends()
{
	Device d(open("input/pipe/0", KAOS_ACCESS_READ));
	std::byte b[8];
	uint32_t n = 0, w = KAOS_DEV_DONE;
	do {
		NEED(d.read(service::me(), 0, b, n) == KAOS_DEV_WOULD_BLOCK, n);
		w = d.wait(service::me(), Device::kReadable, now() + 5 * kSecond);
	} while (w == KAOS_DEV_DONE);
	NEED(w == KAOS_DEV_NOT_READY, w);
	NEED(d.read(service::me(), 0, b, n) == KAOS_DEV_NOT_READY, 0);
}
void end_pipe()
{
	pause_ms(300);
	Open("input/pipe/0").die();
}

void device_sized()
{
	Device d(open("random/disk/0", KAOS_ACCESS_ALL));
	const Caller me = service::me();
	DeviceInfo i;
	NEED(d.info(me, i) == KAOS_DEV_DONE && i.size == 4096 && i.unit == 512, i.size);
	static std::byte b[8192];
	uint32_t n = 0;
	const uint32_t t = d.read(me, 512, b, n);
	NEED(t == KAOS_DEV_DONE && n == 7 * 512, t * 10000 + n); // cut at the end
	for (uint32_t k = 0; k < n; k++) {
		NEED(b[k] == static_cast<std::byte>(1 + k / 512), k);
	}
	NEED(d.read(me, 4096, std::span(b).first(512), n) == KAOS_DEV_DONE && n == 0, n);
	NEED(d.read(me, ~uint64_t{511}, std::span(b).first(512), n) == KAOS_DEV_DONE && n == 0, n);
	NEED(d.read(me, 1, std::span(b).first(512), n) == KAOS_DEV_BAD_REQUEST, n);
	NEED(d.read(me, 0, std::span(b).first(513), n) == KAOS_DEV_BAD_REQUEST, n);
	for (uint32_t k = 0; k < 1024; k++) {
		b[k] = pattern(k);
	}
	NEED(d.write(me, 3584, std::span(b).first(1024), n) == KAOS_DEV_DONE && n == 512, n);
	NEED(d.read(me, 3584, std::span(b).subspan(2048, 512), n) == KAOS_DEV_DONE && n == 512, n);
	for (uint32_t k = 0; k < 512; k++) {
		NEED(b[2048 + k] == pattern(k), k);
	}
}

// Nothing that a client can say does harm: each call gets an answer of the protocol, and the driver
// is the same one at the end.
void device_fuzz()
{
	const char* const name = "input/pipe/0";
	const Raw good{open(name, KAOS_ACCESS_ALL)};
	const uint32_t start = driver("/soc/pipe@20000000").start_number;
	kaos_handle_t to[4]{};
	uint64_t x = 0x9E37'79B9'7F4A'7C15;
	const auto next = [&x](uint64_t below) {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		return x % below;
	};
	const kaos_handle_t signal = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	constexpr uint64_t kEdges[] = {0,
	                               1,
	                               2,
	                               3,
	                               7,
	                               8,
	                               215,
	                               216,
	                               217,
	                               224,
	                               225,
	                               65535,
	                               65536,
	                               65537,
	                               999,
	                               13,
	                               1 << 20,
	                               ~uint64_t{0},
	                               uint64_t{1} << 32,
	                               uint64_t{1} << 63};
	uint32_t done = 0;
	for (uint32_t i = 0; i < 20'000; i++) {
		kaos_handle_t& h = to[next(4)];
		if (h == 0 || next(500) == 0) {
			service::close(h);
			h = open(name, static_cast<uint32_t>(1 + next(KAOS_ACCESS_ALL)));
		}
		const uint64_t tag = next(20) == 0 ? next(~uint64_t{0}) : next(10);
		// Half of them are nearly right, so that they get past the first look.
		auto count = static_cast<uint32_t>(next(33));
		uint32_t caps = next(8) == 0 ? static_cast<uint32_t>(next(3)) : 0;
		for (uint32_t k = 0; k < 32; k++) {
			words()[k] = next(4) == 0 ? next(~uint64_t{0}) : kEdges[next(std::size(kEdges))];
		}
		if (next(2) == 0) {
			words()[2] = tag == KAOS_DEV_CONTROL ? words()[2] : next(2);
			const uint64_t inlined = words()[1] <= 224 ? (words()[1] + 7) / 8 : 0;
			count = tag == KAOS_DEV_READ ? 3
			        : tag == KAOS_DEV_WRITE
			            ? static_cast<uint32_t>(3 + (words()[2] == 0 ? inlined : 0))
			        : tag == KAOS_DEV_CONTROL
			            ? static_cast<uint32_t>(2 + (words()[1] <= 216 ? inlined : 0))
			        : tag == KAOS_DEV_BELLS ? 2
			                                : 0;
			caps = tag == KAOS_DEV_BELLS ? 2 : 0;
		}
		caps = caps < count ? caps : count;
		for (uint32_t k = 0; k < caps; k++) { // a handle that is no ringer, too
			const kaos_sysret c =
			    kcall(KAOS_SYS_CAP_COPY, signal, uint32_t{KAOS_RIGHT_RAISE} | KAOS_RIGHT_GRANT);
			NEED(c.status == KAOS_OK, c.status);
			words()[count - caps + k] = c.r1;
		}
		const kaos_sysret r = call(h, tag, count, caps);
		NEED(r.status == KAOS_OK && r.r1 <= KAOS_DEV_GONE, r.status * 1000 + r.r1);
		done += r.r1 == KAOS_DEV_DONE ? 1 : 0;
		const uint32_t got = kaos_meta_words(r.r2);
		for (uint32_t k = got - kaos_meta_recv_caps(r.r2); k < got; k++) {
			service::close(words()[k]);
		}
	}
	NEED(done > 2'000, done);
	NEED(driver("/soc/pipe@20000000").start_number == start, start);
	NEED(good(KAOS_DEV_INFO, {}, 0) == KAOS_DEV_DONE, 0);
}

// One thread changes the region all the time, while the other has the driver read it.
std::byte* g_region = nullptr;
uint32_t g_stop = 0;
void device_region()
{
	const Raw d{open("input/pipe/0", KAOS_ACCESS_ALL)};
	NEED(d(KAOS_DEV_REGION, {}, 0) == KAOS_DEV_DONE && words()[0] == 65536, 0);
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, self().startup.slot(KAOS_SLOT_DOMAIN), words()[1], 0,
	                          16, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
	                        .r1;
	NEED(at != 0, 0);
	g_region = reinterpret_cast<std::byte*>(at);
	NEED(service::spawn(
	         [](uint64_t) {
		         for (uint64_t v = 0; __atomic_load_n(&g_stop, __ATOMIC_RELAXED) == 0; v++) {
			         __atomic_store_n(reinterpret_cast<uint64_t*>(g_region) + v % 8192, v * v,
					                  __ATOMIC_RELAXED);
		         }
		         for (;;) {
			         pause_ms(1'000'000);
		         }
	         },
	         0, 90, "scribbler"),
	     0);
	for (uint32_t i = 0; i < 200; i++) {
		const uint64_t tag = d(KAOS_DEV_WRITE, {0, 65536, 1}, 3);
		NEED(tag == KAOS_DEV_DONE || tag == KAOS_DEV_WOULD_BLOCK, tag);
	}
	__atomic_store_n(&g_stop, 1, __ATOMIC_RELAXED);
}

// QEMU's: 64 KiB, of which no 16 bytes may be those before them, and half of the bits are 1.
// A node of each driver in the product's table, and the time that goldfish_rtc gives.
void product()
{
	// Not a static one: its guard would need libc++abi, which most images do not carry.
	void* const room = std::malloc(sizeof(fs::Namespace));
	NEED(room != nullptr, 0);
	fs::Namespace& ns = *new (room) fs::Namespace(self().startup.slot(KAOS_SLOT_VFS));
	const Caller me = service::me();
	const fs::status_t loaded = ns.load(me);
	NEED(loaded == 0, uint64_t(uint32_t(loaded)));
	for (const char* const name :
	     {"disk/virtio_block/0/raw", "net/virtio_net/0", "random/virtio_rng/0", "ports/serial/0"}) {
		Line() << name;
		// As a program does: the node in /dev, and DEVICE on its fid (LLD-06.2 §4.10).
		char path[64] = "/dev/";
		std::copy_n(name, std::strlen(name) + 1, path + 5);
		kaos_handle_t driver = 0;
		for (const uint64_t until = now() + 30 * kSecond; driver == 0; pause_ms(20)) {
			fs::Fid f;
			uint32_t device_class = 0;
			fs::status_t r = ns.open(me, path, 0, KAOS_FS_READ, 0, f);
			if (r == 0) {
				r = ns.device(me, f, KAOS_ACCESS_READ, device_class, driver);
				(void)ns.close(me, f);
			}
			NEED(r == 0 || now() < until, uint64_t(uint32_t(r)));
		}
		Device d(driver);
		DeviceInfo i;
		const uint32_t tag = d.info(service::me(), i);
		NEED(tag == KAOS_DEV_DONE, tag);
	}
	for (const uint64_t until = now() + 5 * kSecond;
	     __atomic_load_n(&self().support->utc_seconds, __ATOMIC_ACQUIRE) == 0; pause_ms(5)) {
		NEED(now() < until, 0);
	}
}
void random_qemu()
{
	Device d(open("random/virtio_rng/0", KAOS_ACCESS_READ));
	DeviceInfo i;
	NEED(d.info(service::me(), i) == KAOS_DEV_DONE && i.device_class == KAOS_DEVICE_RANDOM &&
	         i.size == ~uint64_t{0},
	     i.size);
	static std::byte bytes[65536];
	for (uint32_t at = 0; at < sizeof bytes;) {
		uint32_t n = 0;
		const uint32_t tag = d.read(service::me(), 0, std::span(bytes).subspan(at), n);
		if (tag == KAOS_DEV_WOULD_BLOCK) {
			const uint32_t w = d.wait(service::me(), Device::kReadable, now() + 5 * kSecond);
			NEED(w == KAOS_DEV_DONE, w);
			continue;
		}
		NEED(tag == KAOS_DEV_DONE && n != 0, tag);
		at += n;
	}
	uint32_t ones = 0;
	for (uint32_t k = 0; k < sizeof bytes; k++) {
		ones += static_cast<uint32_t>(__builtin_popcount(static_cast<uint32_t>(bytes[k])));
		NEED(k % 16 != 0 || k < 16 || __builtin_memcmp(&bytes[k], &bytes[k - 16], 16) != 0, k);
	}
	NEED(ones > 260'000 && ones < 264'300, ones); // of 524,288 bits: 6 sigma are 2,172
	uint32_t n = 0;
	NEED(d.write(service::me(), 0, std::span(bytes).first(8), n) == KAOS_DEV_NOT_ALLOWED, 0);
}

// ---- Serial ports -------------------------------------------------------------------------------

constexpr const char* kPort = "ports/serial/0";

template <class In, class Out> uint32_t op(const Device& d, uint32_t which, const In& in, Out& out)
{
	uint32_t n = 0;
	const uint32_t tag = d.control(service::me(), which, std::as_bytes(std::span(&in, 1)),
	                               std::as_writable_bytes(std::span(&out, 1)), n);
	NEED(tag != KAOS_DEV_DONE || n == sizeof out, n);
	return tag;
}
template <class Out> Out get(const Device& d, uint32_t which)
{
	Out out{};
	uint32_t n = 0;
	const uint32_t tag =
	    d.control(service::me(), which, {}, std::as_writable_bytes(std::span(&out, 1)), n);
	NEED(tag == KAOS_DEV_DONE && n == sizeof out, tag);
	return out;
}
template <class In> uint32_t set(const Device& d, uint32_t which, const In& in)
{
	uint32_t n = 0;
	return d.control(service::me(), which, std::as_bytes(std::span(&in, 1)), {}, n);
}
void wait(Device& d, uint32_t what)
{
	const uint32_t w = d.wait(service::me(), what, now() + 5 * kSecond);
	NEED(w == KAOS_DEV_DONE, w);
}
void write_all(Device& d, std::span<const std::byte> bytes)
{
	while (!bytes.empty()) {
		uint32_t n = 0;
		const uint32_t tag = d.write(service::me(), 0, bytes, n);
		if (tag == KAOS_DEV_WOULD_BLOCK) {
			wait(d, Device::kWritable);
			continue;
		}
		NEED(tag == KAOS_DEV_DONE && n != 0, tag);
		bytes = bytes.subspan(n);
	}
}
void write_text(Device& d, kstd::StrView s)
{
	write_all(d, std::as_bytes(std::span(s.data(), s.size())));
}
void read_all(Device& d, std::span<std::byte> bytes)
{
	while (!bytes.empty()) {
		uint32_t n = 0;
		const uint32_t tag = d.read(service::me(), 0, bytes, n);
		if (tag == KAOS_DEV_WOULD_BLOCK) {
			wait(d, Device::kReadable);
			continue;
		}
		NEED(tag == KAOS_DEV_DONE && n != 0, tag);
		bytes = bytes.subspan(n);
	}
}
void drain(Device& d)
{
	for (;;) {
		uint32_t n = 0;
		const uint32_t tag = d.control(service::me(), KAOS_SERIAL_DRAIN, {}, {}, n);
		if (tag != KAOS_DEV_WOULD_BLOCK) {
			NEED(tag == KAOS_DEV_DONE, tag);
			return;
		}
		wait(d, Device::kWritable);
	}
}
bool same(const kaos_serial_line& a, const kaos_serial_line& b)
{
	return __builtin_memcmp(&a, &b, sizeof a) == 0;
}

// The port sends back what it gets. The log is off: then nothing else goes to it.
void serial(bool k1)
{
	Device d(open(kPort, KAOS_ACCESS_ALL));
	const kaos_serial_line first = get<kaos_serial_line>(d, KAOS_SERIAL_GET_LINE);
	NEED(first.data_bits == 8 && first.stop_bits == 1 && first.parity == 0 && first.flow == 0, 0);
	NEED(first.baud == (k1 ? 117'187U : 115'200U), first.baud);

	// What it can do and what not; a refusal changes nothing.
	kaos_serial_line l = first, is{};
	const auto refused = [&](uint32_t want) {
		const uint32_t tag = op(d, KAOS_SERIAL_SET_LINE, l, is);
		NEED(tag == want, tag);
		NEED(same(get<kaos_serial_line>(d, KAOS_SERIAL_GET_LINE), first), 0);
		l = first;
	};
	l.baud = 150'000; // 3 % off, and 4
	refused(KAOS_DEV_UNSUPPORTED);
	l.baud = 4'000'000;
	refused(KAOS_DEV_UNSUPPORTED);
	l.baud = 1;
	refused(KAOS_DEV_UNSUPPORTED);
	l.baud = 0;
	refused(KAOS_DEV_BAD_REQUEST);
	l.data_bits = 9;
	refused(KAOS_DEV_BAD_REQUEST);
	l.reserved[1] = 1;
	refused(KAOS_DEV_BAD_REQUEST);
	l.flow = KAOS_SERIAL_XON_XOFF;
	refused(KAOS_DEV_UNSUPPORTED);
	l.stop_bits = 2;
	if (k1) {
		refused(KAOS_DEV_UNSUPPORTED);
		l.data_bits = 6;
		refused(KAOS_DEV_UNSUPPORTED);
		l.flow = KAOS_SERIAL_RTS_CTS;
	} else {
		l.data_bits = 5;
		refused(KAOS_DEV_UNSUPPORTED);
		l.stop_bits = 2;
	}
	l.baud = 9600;
	l.data_bits = 7;
	l.parity = KAOS_SERIAL_EVEN;
	NEED(op(d, KAOS_SERIAL_SET_LINE, l, is) == KAOS_DEV_DONE, 0);
	NEED(is.baud > 9408 && is.baud < 9792 && is.data_bits == 7 && is.parity == KAOS_SERIAL_EVEN &&
	         is.stop_bits == l.stop_bits && is.flow == l.flow,
	     is.baud);
	NEED(op(d, KAOS_SERIAL_SET_LINE, first, is) == KAOS_DEV_DONE, 0);

	// Out and back, more than either buffer has.
	static std::byte out[3000], in[3000];
	for (uint32_t round = 0; round < 10; round++) {
		for (uint32_t i = 0; i < sizeof out; i++) {
			out[i] = pattern(i + round);
		}
		write_all(d, out);
		read_all(d, in);
		NEED(__builtin_memcmp(out, in, sizeof in) == 0, round);
	}
	drain(d);
	kaos_serial_errors e = get<kaos_serial_errors>(d, KAOS_SERIAL_ERRORS);
	NEED((e.overrun | e.parity | e.framing | e.breaks | e.dropped) == 0, e.overrun);

	// The signals, and what goes wrong on a line: DTR's fall brings it.
	NEED(get<uint32_t>(d, KAOS_SERIAL_GET_SIGNALS) ==
	         (uint32_t{KAOS_SERIAL_DTR} | KAOS_SERIAL_RTS | KAOS_SERIAL_CTS | KAOS_SERIAL_DSR |
	          KAOS_SERIAL_DCD),
	     0);
	const uint32_t dtr[2] = {KAOS_SERIAL_DTR, 0}, wrong[2] = {KAOS_SERIAL_CTS, 0};
	NEED(set(d, KAOS_SERIAL_SET_SIGNALS, wrong) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(set(d, KAOS_SERIAL_SET_SIGNALS, dtr) == KAOS_DEV_DONE, 0);
	NEED(get<uint32_t>(d, KAOS_SERIAL_GET_SIGNALS) == (uint32_t{KAOS_SERIAL_RTS} | KAOS_SERIAL_CTS),
	     0);
	const uint32_t fifo = k1 ? 64 : 16;
	read_all(d, std::span(in).first(fifo));
	NEED(in[0] == std::byte{'p'} && in[1] == std::byte{'f'} && in[fifo - 1] == std::byte{'o'}, 0);
	const uint32_t on = 1, off = 0;
	NEED(set(d, KAOS_SERIAL_BREAK, on) == KAOS_DEV_DONE, 0);
	NEED(set(d, KAOS_SERIAL_BREAK, off) == KAOS_DEV_DONE, 0);
	pause_ms(1);
	e = get<kaos_serial_errors>(d, KAOS_SERIAL_ERRORS);
	NEED(e.overrun == 1 && e.parity == 1 && e.framing == 1 && e.breaks == 1 && e.dropped == 0,
	     e.overrun * 1000 + e.parity * 100 + e.framing * 10 + e.breaks);

	// Nobody reads: 16 KiB are kept, the first ones, and the rest is counted.
	for (uint32_t i = 0; i < 7; i++) {
		for (uint32_t k = 0; k < sizeof out; k++) {
			out[k] = pattern(i * 3000 + k);
		}
		write_all(d, out);
	}
	drain(d);
	pause_ms(1);
	e = get<kaos_serial_errors>(d, KAOS_SERIAL_ERRORS);
	NEED(e.dropped == 21'000 - 16'384, e.dropped);
	for (uint32_t at = 0; at < 16'384;) {
		const uint32_t n = 16'384 - at < sizeof in ? 16'384 - at : uint32_t{sizeof in};
		read_all(d, std::span(in).first(n));
		for (uint32_t k = 0; k < n; k++, at++) {
			NEED(in[k] == pattern(at), at);
		}
	}
	uint32_t n = 0;
	NEED(d.read(service::me(), 0, in, n) == KAOS_DEV_WOULD_BLOCK, n);
	write_text(d, "gone");
	drain(d);
	pause_ms(1);
	NEED(set(d, KAOS_SERIAL_FLUSH, on) == KAOS_DEV_DONE, 0);
	NEED(d.read(service::me(), 0, in, n) == KAOS_DEV_WOULD_BLOCK, n);
}
void serial_pc()
{
	serial(false);
}
void serial_k1()
{
	serial(true);
}

void one_reader()
{
	const Caller me = service::me();
	Device a(open(kPort, KAOS_ACCESS_READ | KAOS_ACCESS_WRITE)), b(open(kPort, KAOS_ACCESS_ALL));
	std::byte in[4];
	uint32_t n = 0;
	NEED(a.read(me, 0, in, n) == KAOS_DEV_WOULD_BLOCK, 0);
	NEED(b.read(me, 0, in, n) == KAOS_DEV_BUSY, 0);
	write_text(b, "text"); // anybody writes
	read_all(a, in);
	NEED(b.read(me, 0, in, n) == KAOS_DEV_BUSY, 0);
	a.close();
	for (const uint64_t until = now() + 5 * kSecond;; pause_ms(1)) {
		const uint32_t tag = b.read(me, 0, in, n);
		if (tag == KAOS_DEV_WOULD_BLOCK) {
			return;
		}
		NEED(tag == KAOS_DEV_BUSY && now() < until, tag);
	}
}

void serial_found()
{
	const Device d(open(kPort, KAOS_ACCESS_READ));
	const kaos_serial_line l = get<kaos_serial_line>(d, KAOS_SERIAL_GET_LINE);
	NEED(l.baud == 9600 && l.data_bits == 7 && l.stop_bits == 1 && l.parity == KAOS_SERIAL_EVEN,
	     l.baud);
}

// ---- The console, in QEMU -----------------------------------------------------------------------

// As `vfs`: whole lines and one without an end, between the log's.
void port_lines()
{
	Device d(open(kPort, KAOS_ACCESS_WRITE));
	for (uint32_t i = 1; i <= 100; i++) {
		service::TextOf<64> t;
		t << "port: " << i << " of 100\r\n";
		write_text(d, t.view());
		if (i % 10 == 0) {
			Line() << "between, " << i;
		}
	}
	drain(d);
	pause_ms(200); // the log is out
	write_text(d, "prompt>");
	drain(d);
	Line() << "after a prompt";
	pause_ms(200);
}
// As `debug_server`: the driver ends in between, with the device_manager.
void handover()
{
	const auto lines = [](uint32_t from, uint32_t to) {
		for (uint32_t i = from; i < to; i++) {
			Line() << "line " << i << " of 500";
			if (i % 50 == 0) {
				pause_ms(5);
			}
		}
	};
	lines(0, 200);
	pause_ms(300); // they are out: what a dead driver had not written is only in the log
	end_manager_once();
	lines(200, 400); // of the kernel's, and then of the next driver's
	uint64_t n = 0;
	for (const uint64_t until = now() + 20 * kSecond;; pause_ms(20)) {
		devices::DriverRecord r;
		uint64_t at = 0;
		do {
			NEED(manager().drivers(service::me(), at, r) == KAOS_DEV_DONE, at);
			n += r.path_view() == "/soc/serial@10000000" && r.state == KAOS_PART_RUNNING ? 1 : 0;
		} while (at != 0);
		if (n != 0) {
			break;
		}
		NEED(now() < until, 0);
	}
	lines(400, 500);
	pause_ms(100);
}
// What is typed comes back, line by line, with the log in between.
void console_echo()
{
	Device d(open(kPort, KAOS_ACCESS_READ | KAOS_ACCESS_WRITE));
	Line() << "type now";
	char text[128];
	for (uint32_t lines = 0, size = 0; lines < 400;) {
		read_all(d, std::as_writable_bytes(std::span(&text[size], 1)));
		if (text[size] != '\n') {
			size++;
			NEED(size < sizeof text, size);
			continue;
		}
		service::TextOf<160> t;
		t << "<" << kstd::StrView(text, size) << ">\r\n";
		write_text(d, t.view());
		size = 0;
		lines++;
		if (lines % 20 == 0) {
			Line() << "it typed " << lines;
		}
	}
	drain(d);
}

} // namespace

const Scenario kGenericScenarios[] = {
    {"device-calls", device_calls}, {"stream-read", stream_read},
    {"stream-write", stream_write}, {"stream-ends", stream_ends},
    {"end-pipe", end_pipe},         {"device-sized", device_sized},
    {"device-fuzz", device_fuzz},   {"device-region", device_region},
    {"random-qemu", random_qemu},   {"product", product},
    {"serial-pc", serial_pc},       {"serial-k1", serial_k1},
    {"one-reader", one_reader},     {"serial-found", serial_found},
    {"port-lines", port_lines},     {"handover", handover},
    {"console-echo", console_echo}, {nullptr, nullptr}};

} // namespace scenario
