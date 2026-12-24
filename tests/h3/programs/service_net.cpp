// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Clients of the network protocol (LLD-05.6 §8), over virtio_net. On the host its card is
// tests/h3/virtio_model.hpp, which gets back what it sends; in QEMU two cards are on one hub and a
// third is on QEMU's own network.
#include "service_devices.hpp"

#include <iterator>
#include <kaos/abi/ipc.h>
#include <kaos/deviceclient/device.hpp>
#include <kaos/deviceclient/network.hpp>

namespace scenario {

using namespace kaos;
using devices::Network;

namespace {

constexpr uint32_t kHeader = 14, kShortest = 60, kLongest = 1514;
constexpr uint64_t kEveryone = 0xFFFF'FFFF'FFFF;
constexpr uint16_t kPlain = 0x88B5, kPull = 0x88B6, kStop = 0x88B7, kFlood = 0x88B8;

// The n-th card. While its driver starts again, it is not there.
kaos_handle_t open(uint32_t n = 0, uint32_t access = KAOS_ACCESS_ALL)
{
	char name[] = "net/virtio_net/0";
	name[sizeof name - 2] = static_cast<char>('0' + n);
	for (const uint64_t until = now() + 200 * kSecond;; pause_ms(20)) {
		devices::NodeRecord r;
		kaos_handle_t h = 0;
		uint32_t tag = manager().find(service::me(), name, r);
		tag = tag == KAOS_DEV_DONE ? manager().open(service::me(), r.id, access, h) : tag;
		if (tag == KAOS_DEV_DONE) {
			return h;
		}
		NEED(now() < until, tag);
	}
}
uint64_t address_of(const kaos_net_info& i)
{
	uint64_t a = 0;
	__builtin_memcpy(&a, i.address, sizeof i.address);
	return a;
}
kaos_net_frame frame(uint32_t buffer, uint32_t offset, uint32_t length)
{
	kaos_net_frame f{};
	f.buffer = buffer;
	f.offset = static_cast<uint16_t>(offset);
	f.length = static_cast<uint16_t>(length);
	return f;
}
std::byte byte_of(uint64_t number, uint32_t i)
{
	return static_cast<std::byte>((number * 0x9E37'79B9 >> i % 24) + i);
}
void header(std::byte* at, uint64_t to, uint64_t from, uint16_t type)
{
	__builtin_memcpy(at, &to, 6);
	__builtin_memcpy(at + 6, &from, 6);
	at[12] = static_cast<std::byte>(type >> 8);
	at[13] = static_cast<std::byte>(type);
}
uint16_t type_of(const std::byte* at)
{
	return static_cast<uint16_t>(static_cast<uint32_t>(at[12]) << 8 |
	                             static_cast<uint32_t>(at[13]));
}
uint32_t length_of(uint64_t number) // of the numbered frames
{
	return kHeader + 8 + static_cast<uint32_t>(number * 7919 % (kLongest - kHeader - 8 + 1));
}
void fill(std::byte* at, uint64_t to, uint64_t from, uint64_t number)
{
	header(at, to, from, kPlain);
	__builtin_memcpy(at + kHeader, &number, 8);
	for (uint32_t i = kHeader + 8; i < length_of(number); i++) {
		at[i] = byte_of(number, i);
	}
}

// `count` numbered frames from `a` to `b`, which may be one card, each once, whole and in order.
void flow(Network& a, uint64_t from, Network& b, uint64_t to, uint64_t count)
{
	constexpr uint32_t kWindow = 64;
	uint64_t sent = 0, came = 0;
	b.give(kWindow * 2 - b.waiting());
	b.ring();
	// They are the device's only once the driver has seen them.
	for (kaos_net_info i{}; b.info(service::me(), i) != KAOS_DEV_DONE;) {
		NEED(false, 0);
	}
	while (came < count) {
		for (uint32_t buffer = 0; sent < count && sent - came < kWindow && a.take(buffer); sent++) {
			const uint32_t offset = static_cast<uint32_t>(sent * 13 % 512);
			fill(a.buffer(buffer).data() + offset, to, from, sent);
			NEED(a.send(frame(buffer, offset, length_of(sent))), sent);
		}
		a.ring();
		const uint32_t w = b.wait(now() + 100 * kSecond);
		NEED(w == KAOS_DEV_DONE, came * 100 + w);
		for (kaos_net_frame f{}; b.next_received(f); b.put(f.buffer)) {
			const std::byte* const at = b.buffer(f.buffer).data() + f.offset;
			if (f.length == 0 || type_of(at) != kPlain) {
				continue;
			}
			uint64_t number = 0;
			__builtin_memcpy(&number, at + kHeader, 8);
			NEED(number == came, came);
			const uint32_t length = length_of(number);
			NEED(f.length == (length < kShortest ? kShortest : length), f.length);
			for (uint32_t i = kHeader + 8; i < f.length; i++) {
				NEED(at[i] == (i < length ? byte_of(number, i) : std::byte{0}), i);
			}
			came++;
		}
		b.give(kWindow * 2 - b.waiting());
		b.ring();
		for (kaos_net_done d{}; a.next_sent(d); a.put(d.buffer)) {
			NEED(d.status == KAOS_DEV_DONE, d.status);
		}
		NEED(!a.broken() && !b.broken(), came);
	}
	while (a.sending() != 0) {
		kaos_net_done d{};
		while (a.next_sent(d)) {
			a.put(d.buffer);
		}
		NEED(a.sending() == 0 || a.wait(now() + 100 * kSecond, a.sending()) == KAOS_DEV_DONE,
		     a.sending());
	}
}
void send_one(Network& n, uint64_t to, uint64_t from, uint16_t type, uint32_t word = 0)
{
	uint32_t b = 0;
	NEED(n.take(b), type);
	std::byte* const at = n.buffer(b).data();
	header(at, to, from, type);
	__builtin_memcpy(at + kHeader, &word, 4);
	NEED(n.send(frame(b, 0, 100)), type);
	n.ring();
}
uint32_t status_of(Network& n, const kaos_net_frame& f)
{
	NEED(n.send(f), f.length);
	kaos_net_done d{};
	while (!n.next_sent(d)) {
		const uint32_t w = n.wait(now() + 100 * kSecond, 1);
		NEED(w == KAOS_DEV_DONE, w);
		kaos_net_frame r{};
		while (n.next_received(r)) {
			n.put(r.buffer);
		}
	}
	NEED(d.buffer == f.buffer, d.buffer);
	return d.status;
}
bool comes(Network& n, kaos_net_frame& out) // a frame, in a second
{
	const uint64_t until = now() + kSecond;
	while (!n.next_received(out)) {
		if (n.wait(until) != KAOS_DEV_DONE) {
			return false;
		}
	}
	return true;
}

// ---- Calls, checks, the filter ------------------------------------------------------------------

void net_calls()
{
	const Caller me = service::me();
	Network n(open()), other(open()), reader(open(0, KAOS_ACCESS_READ));
	kaos_net_info i{};
	NEED(n.info(me, i) == KAOS_DEV_DONE, 0);
	NEED(i.mtu_max == 1500 && i.ring_sets == 1 && (i.address[0] & 1) == 0 && i.flags == 0 &&
	         i.offloads == (uint32_t{KAOS_NET_CHECKSUM_OUT} | KAOS_NET_CHECKSUM_IN),
	     i.offloads);
	const uint64_t mine = address_of(i);
	Network::Link l;
	NEED(n.link(me, l) == KAOS_DEV_DONE && l.up && l.changes == 0, l.changes);
	NEED(n.open(me, 0, 32) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(n.open(me, 0, 64, 128) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(reader.open(me) == KAOS_DEV_NOT_ALLOWED, 0);
	NEED(reader.filter(me, KAOS_NET_PROMISCUOUS, {}) == KAOS_DEV_NOT_ALLOWED, 0);
	NEED(n.open(me, ~0U, 64, 256) == KAOS_DEV_DONE && n.offloads() == i.offloads, n.offloads());
	NEED(other.open(me) == KAOS_DEV_BUSY, 0);

	// What is no frame comes back, and the session goes on.
	uint32_t b = 0;
	NEED(n.take(b), 0);
	const auto bad = [&](auto&& change) {
		kaos_net_frame f = frame(b, 0, 100);
		change(f);
		NEED(status_of(n, f) == KAOS_DEV_BAD_REQUEST, f.length);
	};
	header(n.buffer(b).data(), mine, mine, kPlain);
	bad([](kaos_net_frame& f) { f.length = 13; });
	bad([](kaos_net_frame& f) { f.length = 1519; });
	bad([](kaos_net_frame& f) { f.offset = 1949; });
	bad([](kaos_net_frame& f) { f.offset = 0xFFFF; });
	for (const uint32_t flag : {0U, 2U, 3U, 4U, 5U, 6U, 7U, 15U}) {
		bad([flag](kaos_net_frame& f) { f.flags = static_cast<uint16_t>(1U << flag); });
	}
	bad([](kaos_net_frame& f) { f.segment = 1; });
	bad([](kaos_net_frame& f) { f.checksum_start = 34; });
	bad([](kaos_net_frame& f) {
		f.flags = KAOS_NET_CHECKSUM;
		f.checksum_start = 34;
		f.checksum_offset = 65;
	});
	bad([](kaos_net_frame& f) {
		f.flags = KAOS_NET_CHECKSUM;
		f.checksum_start = 0xFFFF;
		f.checksum_offset = 0xFFFF;
	});
	n.give(16);
	n.ring();
	NEED(n.info(me, i) == KAOS_DEV_DONE, 0);
	kaos_net_frame got{};

	// The shortest, at the end of its buffer: it is filled up with zeroes.
	header(n.buffer(b).data() + 2034, mine, mine, kPlain);
	NEED(status_of(n, frame(b, 2034, 14)) == KAOS_DEV_DONE, 0);
	NEED(n.sending() == 0, 0);
	n.put(b);
	send_one(n, mine, mine, kPlain, 7); // the first may have gone by in status_of()
	NEED(comes(n, got), 0);
	NEED(got.length >= kShortest && (got.flags & KAOS_NET_CHECKSUM) != 0, got.length);
	n.put(got.buffer);
	while (comes(n, got)) {
		n.put(got.buffer);
	}

	// The device makes a checksum: those bytes and it add up to all ones.
	NEED(n.take(b), 0);
	std::byte* const at = n.buffer(b).data();
	header(at, mine, mine, kPlain);
	for (uint32_t k = kHeader; k < 101; k++) {
		at[k] = byte_of(3, k);
	}
	at[50] = at[51] = std::byte{0};
	kaos_net_frame sum = frame(b, 0, 101);
	sum.flags = KAOS_NET_CHECKSUM;
	sum.checksum_start = 34;
	sum.checksum_offset = 16;
	NEED(n.send(sum), 0);
	NEED(comes(n, got) && got.length == 101, got.length);
	uint32_t total = 0;
	for (uint32_t k = 34; k < 101; k++) {
		total += static_cast<uint32_t>(n.buffer(got.buffer)[got.offset + k])
		         << (k % 2 == 0 ? 8U : 0U);
	}
	total = (total & 0xFFFF) + (total >> 16);
	NEED((total & 0xFFFF) + (total >> 16) == 0xFFFF, total);
	n.put(got.buffer);

	// Whom a frame is for.
	const uint64_t group = 0x0100'005E'0001, stranger = 0x9988'7766'5502;
	const auto hears = [&](uint64_t to) {
		n.give(8);
		send_one(n, to, mine, kPlain);
		kaos_net_frame f{};
		const bool came = comes(n, f);
		if (came) {
			n.put(f.buffer);
		}
		kaos_net_done d{};
		while (n.next_sent(d)) {
			n.put(d.buffer);
		}
		return came;
	};
	NEED(hears(mine) && hears(kEveryone) && !hears(group) && !hears(stranger), 0);
	uint64_t groups[40];
	for (uint64_t& g : groups) {
		g = 0x0100'005E'0001 + (static_cast<uint64_t>(&g - groups) << 40);
	}
	NEED(n.filter(me, 0, groups) == KAOS_DEV_DONE && hears(groups[39]) && !hears(0x0301), 0);
	NEED(n.filter(me, KAOS_NET_ALL_MULTICAST, {}) == KAOS_DEV_DONE && hears(0x0301), 0);
	NEED(!hears(stranger) && n.filter(me, KAOS_NET_PROMISCUOUS, {}) == KAOS_DEV_DONE, 0);
	NEED(hears(stranger) && n.filter(me, 0, {}) == KAOS_DEV_DONE && !hears(stranger), 0);
	const uint64_t single[] = {stranger};
	NEED(n.filter(me, 0, single) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(n.address(me, stranger) == KAOS_DEV_DONE && hears(stranger) && !hears(mine), 0);
	NEED(n.address(me, group) == KAOS_DEV_BAD_REQUEST, 0);
	NEED(n.address(me, mine) == KAOS_DEV_DONE, 0);
	kaos_net_counters c{};
	NEED(n.counters(me, c) == KAOS_DEV_DONE, 0);
	NEED(c.frames_out > 10 && c.frames_in > 5 && c.filtered >= 6 && c.resets == 0, c.filtered);

	n.end();
	uint32_t tag = KAOS_DEV_BUSY; // the badge is what ends it
	NEED(other.open(me) == tag, 0);
	n.close();
	for (uint32_t k = 0; k < 1000 && tag == KAOS_DEV_BUSY; k++, pause_ms(1)) {
		tag = other.open(me);
	}
	NEED(tag == KAOS_DEV_DONE && other.buffers() == KAOS_NET_BUFFERS, tag);
	flow(other, mine, other, mine, 200);
}

void net_flow()
{
	const Caller me = service::me();
	Network n(open());
	kaos_net_info i{};
	NEED(n.info(me, i) == KAOS_DEV_DONE && n.open(me, 0, 64, 512) == KAOS_DEV_DONE, 0);
	flow(n, address_of(i), n, address_of(i), 20'000);
}

// The card has frames of its own, and the client is slow to give buffers.
void net_dry()
{
	const Caller me = service::me();
	Network n(open());
	kaos_net_info i{};
	NEED(n.info(me, i) == KAOS_DEV_DONE && n.open(me) == KAOS_DEV_DONE, 0);
	uint32_t left = 500;
	send_one(n, address_of(i), address_of(i), kFlood, left);
	pause_ms(5);
	while (left != 0) {
		n.give(4);
		const uint32_t w = n.wait(now() + 100 * kSecond);
		NEED(w == KAOS_DEV_DONE, left);
		for (kaos_net_frame f{}; n.next_received(f); n.put(f.buffer)) {
			uint32_t word = 0;
			__builtin_memcpy(&word, n.buffer(f.buffer).data() + f.offset + kHeader, 4);
			NEED(word == left, left);
			left--;
		}
		pause_ms(1); // the driver and the card have nothing more to do
	}
}

void net_link()
{
	const Caller me = service::me();
	Network n(open());
	kaos_net_info i{};
	NEED(n.info(me, i) == KAOS_DEV_DONE && n.open(me) == KAOS_DEV_DONE, 0);
	const uint64_t mine = address_of(i);
	flow(n, mine, n, mine, 100);
	const auto wait_for = [&](bool up) {
		Network::Link l;
		for (const uint64_t until = now() + 1000 * kSecond; l.changes == 0 || l.up != up;
		     pause_ms(1)) {
			NEED(n.link(me, l) == KAOS_DEV_DONE && now() < until, l.changes);
		}
		return l.changes;
	};
	send_one(n, mine, mine, kPull);
	NEED(wait_for(false) == 1, 0);
	NEED(n.wait(now() + kSecond) == KAOS_DEV_DONE && n.link_changed(), 0);
	// They come back, and never arrive. The link may be up again before the last.
	for (uint32_t k = 0; k < 50; k++) {
		send_one(n, mine, mine, kPull);
	}
	while (n.sending() != 0) {
		kaos_net_done d{};
		while (n.next_sent(d)) {
			NEED(d.status == KAOS_DEV_DONE, d.status);
			n.put(d.buffer);
		}
		NEED(n.sending() == 0 || n.wait(now() + 100 * kSecond, 1) == KAOS_DEV_DONE, n.sending());
		(void)n.link_changed();
	}
	(void)wait_for(true);
	pause_ms(5);
	(void)wait_for(true);
	(void)n.link_changed();
	flow(n, mine, n, mine, 500);
}

// The card sends nothing more: what it has comes back with an error, and then all is well.
void net_stops()
{
	const Caller me = service::me();
	Network n(open());
	kaos_net_info i{};
	NEED(n.info(me, i) == KAOS_DEV_DONE && n.open(me) == KAOS_DEV_DONE, 0);
	const uint64_t mine = address_of(i);
	flow(n, mine, n, mine, 100);
	send_one(n, mine, mine, kStop);
	kaos_net_done d{};
	NEED(n.wait(now() + 10 * kSecond, 1) == KAOS_DEV_DONE && n.next_sent(d), 0);
	n.put(d.buffer);
	const uint64_t from = now();
	for (uint32_t k = 0; k < 20; k++) {
		send_one(n, mine, mine, kPlain);
	}
	NEED(n.wait(now() + 100 * kSecond, 20) == KAOS_DEV_DONE, n.sending());
	NEED(now() - from >= 2 * kSecond && now() - from < 5 * kSecond, now() - from);
	for (uint32_t k = 0; k < 20; k++) {
		NEED(n.next_sent(d) && d.status == KAOS_DEV_IO_ERROR, d.status);
		n.put(d.buffer);
	}
	kaos_net_counters c{};
	NEED(n.counters(me, c) == KAOS_DEV_DONE && c.resets == 1 && c.errors_out == 20, c.resets);
	flow(n, mine, n, mine, 500);
}

// ---- Deaths -------------------------------------------------------------------------------------

// As much as there is room for, on the way in both directions.
void load(Network& n, uint64_t mine)
{
	n.give(128);
	for (uint32_t b = 0, k = 0; k < 64 && n.take(b); k++) {
		fill(n.buffer(b).data(), mine, mine, k);
		NEED(n.send(frame(b, 0, length_of(k))), k);
	}
	n.ring();
}

void net_death()
{
	const Caller me = service::me();
	uint32_t ends = 0;
	uint64_t mine = 0;
	for (bool lives = false; !lives;) {
		Network n(open());
		kaos_net_info i{};
		if (n.info(me, i) != KAOS_DEV_DONE || n.open(me) != KAOS_DEV_DONE) {
			ends++;
			NEED(ends < 200, ends);
			continue;
		}
		mine = address_of(i);
		NEED(n.unused() == KAOS_NET_BUFFERS, n.unused());
		lives = true;
		load(n, mine);
		// The driver ends 40 s after its start, if this is not the last.
		for (const uint64_t until = now() + 50 * kSecond; now() < until;) {
			const uint32_t w = n.wait(now() + kSecond, 1);
			if (w == KAOS_DEV_NOT_READY) {
				NEED(!n.broken(), ends);
				lives = false;
				ends++;
				break;
			}
			kaos_net_frame f{};
			while (n.next_received(f)) {
				n.put(f.buffer);
			}
			kaos_net_done d{};
			while (n.next_sent(d)) {
				n.put(d.buffer);
			}
			if (w == KAOS_DEV_DONE) {
				load(n, mine);
				pause_ms(100);
			}
		}
	}
	NEED(ends >= KAOS_DIES / 2, ends);
	Network n(open());
	uint32_t tag = KAOS_DEV_BUSY;
	for (uint32_t k = 0; k < 1000 && tag == KAOS_DEV_BUSY; k++, pause_ms(1)) {
		tag = n.open(me);
	}
	NEED(tag == KAOS_DEV_DONE, tag);
	flow(n, mine, n, mine, 1000);
}

// The client goes in the middle of it.
void net_gone()
{
	const Caller me = service::me();
	kaos_net_info i{};
	for (uint32_t k = 0; k < 60; k++) {
		Network n(open());
		NEED(n.info(me, i) == KAOS_DEV_DONE, k);
		uint32_t tag = KAOS_DEV_BUSY;
		for (uint32_t t = 0; t < 1000 && tag == KAOS_DEV_BUSY; t++, pause_ms(1)) {
			tag = n.open(me, 0, 256, KAOS_NET_BUFFERS_MAX);
		}
		NEED(tag == KAOS_DEV_DONE && n.buffers() == KAOS_NET_BUFFERS_MAX, tag);
		load(n, address_of(i));
		if (k % 3 == 0) {
			(void)n.wait(now() + kSecond);
		}
		if (k == 59) {
			flow(n, address_of(i), n, address_of(i), 0);
		}
	}
	Network n(open());
	uint32_t tag = KAOS_DEV_BUSY;
	for (uint32_t t = 0; t < 1000 && tag == KAOS_DEV_BUSY; t++, pause_ms(1)) {
		tag = n.open(me);
	}
	NEED(tag == KAOS_DEV_DONE, tag);
	flow(n, address_of(i), n, address_of(i), 1000);
}

// ---- A client that does not hold to the protocol ------------------------------------------------

// The rings that it writes, by hand.
struct Rough {
	using Out = ring::Producer<ring::UserWorld>;
	static constexpr uint64_t kSlots = 64, kPage = 4096;
	service::Mapped mine, theirs;
	kaos_handle_t signal = 0, bells[2]{}, ringer = 0;
	std::optional<Out> send, free;

	uint32_t open(kaos_handle_t to)
	{
		const uint64_t frames = kaos_net_frames_bytes(kSlots), done = kaos_net_done_bytes(kSlots),
		               size = kaos_net_region_bytes(kSlots);
		signal = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
		kaos_handle_t ringers[2]{};
		for (uint32_t i = 0; i < 2; i++) {
			const kaos_sysret b = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal, 1);
			bells[i] = b.r1;
			ringers[i] = b.r2;
		}
		using In = ring::Consumer<ring::UserWorld>;
		NEED(
		    mine.make(size) &&
		        Out::format(mine.at, frames, sizeof(kaos_net_frame), kSlots, KAOS_NET_FRAMES) &&
		        Out::format(mine.at + frames, done, sizeof(kaos_net_done), kSlots, KAOS_NET_DONE) &&
		        In::format(mine.at + frames + done, kPage) &&
		        In::format(mine.at + frames + done + kPage, kPage) && mine.seal(),
		    0);
		const uint64_t w[] = {
		    KAOS_NET_VERSION, kSlots,    256, 0, 0, service::copy_for(mine.memory, false),
		    ringers[0],       ringers[1]};
		__builtin_memcpy(words(), w, sizeof w);
		const kaos_sysret r = call(to, KAOS_NET_SESSION, 8, 3);
		NEED(r.status == KAOS_OK, r.status);
		if (r.r1 != KAOS_DEV_DONE) {
			return static_cast<uint32_t>(r.r1);
		}
		kaos_handle_t view = words()[4], pool = words()[6];
		ringer = words()[5];
		NEED(theirs.take(view, size, KAOS_PROT_READ), 0);
		service::close(view);
		service::close(pool);
		send = Out::attach(mine.at, frames, theirs.at + frames + done, kPage,
		                   sizeof(kaos_net_frame), KAOS_NET_FRAMES);
		free = Out::attach(mine.at + frames, done, theirs.at + frames + done + kPage, kPage,
		                   sizeof(kaos_net_done), KAOS_NET_DONE);
		NEED(send && free, 0);
		return KAOS_DEV_DONE;
	}
	void close()
	{
		mine.drop();
		theirs.drop();
		service::close(ringer);
		service::close(bells[0]);
		service::close(bells[1]);
		service::close(signal);
	}
	~Rough() { close(); }
	void sends(uint32_t buffer)
	{
		const kaos_net_frame f = frame(buffer, 0, 100);
		ring::there(send).put(0, &f);
		(void)ring::there(send).publish(1);
	}
	void gives(uint32_t buffer)
	{
		const kaos_net_done f{.buffer = buffer, .status = 0};
		ring::there(free).put(0, &f);
		(void)ring::there(free).publish(1);
	}
	void ring() const { (void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, ringer); }
};

void net_owner()
{
	const Caller me = service::me();
	kaos_handle_t h = open();
	for (uint32_t k = 0; k < 30; k++) {
		Rough r;
		uint32_t tag = KAOS_DEV_BUSY; // until the driver has seen what became of the last one
		for (uint32_t t = 0; t < 1000 && tag == KAOS_DEV_BUSY; t++, pause_ms(1)) {
			tag = r.open(h);
			if (tag != KAOS_DEV_DONE) {
				r.close();
			}
		}
		NEED(tag == KAOS_DEV_DONE, k * 100 + tag);
		r.gives(1);
		r.sends(2);
		switch (k % 6) {
		case 0: // twice to be filled
			r.gives(1);
			break;
		case 1: // to be sent, while the card fills it
			r.sends(1);
			break;
		case 2:
			r.gives(256);
			break;
		case 3:
			r.sends(~0U);
			break;
		case 4:
			__atomic_store_n(reinterpret_cast<uint64_t*>(r.mine.at + KAOS_RING_OFF_TAIL),
			                 uint64_t{1} << 40, __ATOMIC_RELEASE);
			break;
		default: // what it has read of a ring that has nothing
			__atomic_store_n(reinterpret_cast<uint64_t*>(
			                     r.mine.at + kaos_net_frames_bytes(Rough::kSlots) +
			                     kaos_net_done_bytes(Rough::kSlots) + KAOS_RING_OFF_HEAD),
			                 uint64_t{77}, __ATOMIC_RELEASE);
		}
		r.ring();
	}
	service::close(h);
	Network n(open());
	kaos_net_info i{};
	uint32_t tag = KAOS_DEV_BUSY;
	for (uint32_t t = 0; t < 1000 && tag == KAOS_DEV_BUSY; t++, pause_ms(1)) {
		tag = n.open(me);
	}
	NEED(tag == KAOS_DEV_DONE && n.info(me, i) == KAOS_DEV_DONE, tag);
	flow(n, address_of(i), n, address_of(i), 500);
}

// ---- QEMU ---------------------------------------------------------------------------------------

uint16_t checksum(std::span<const std::byte> bytes)
{
	uint32_t sum = 0;
	for (size_t i = 0; i < bytes.size(); i++) {
		sum += static_cast<uint32_t>(bytes[i]) << (i % 2 == 0 ? 8U : 0U);
	}
	sum = (sum & 0xFFFF) + (sum >> 16);
	return static_cast<uint16_t>(~((sum & 0xFFFF) + (sum >> 16)));
}
void big(std::byte* at, uint32_t v)
{
	at[0] = static_cast<std::byte>(v >> 8);
	at[1] = static_cast<std::byte>(v);
}

// QEMU's own network has a router at 10.0.2.2. First ARP, then echoes of every size.
void ping(Network& n, uint64_t mine)
{
	const Caller me = service::me();
	constexpr uint8_t kMe[] = {10, 0, 2, 15}, kRouter[] = {10, 0, 2, 2};
	uint64_t router = 0;
	n.give(64);
	n.ring();
	const auto answer = [&](std::byte* bytes, uint32_t length, auto&& is) {
		uint32_t b = 0;
		NEED(n.take(b), length);
		__builtin_memcpy(n.buffer(b).data(), bytes, length);
		NEED(n.send(frame(b, 0, length)), length);
		for (const uint64_t until = now() + 20 * kSecond;;) {
			NEED(n.wait(until) == KAOS_DEV_DONE, length);
			bool found = false;
			for (kaos_net_frame f{}; !found && n.next_received(f); n.put(f.buffer)) {
				found = is(n.buffer(f.buffer).data() + f.offset, uint32_t{f.length});
			}
			kaos_net_done d{};
			while (n.next_sent(d)) {
				n.put(d.buffer);
			}
			n.give(64 - n.waiting());
			if (found) {
				return;
			}
		}
	};
	static std::byte out[kLongest];
	header(out, kEveryone, mine, 0x0806);
	constexpr uint8_t kAsk[] = {0, 1, 8, 0, 6, 4, 0, 1};
	__builtin_memcpy(out + 14, kAsk, 8);
	__builtin_memcpy(out + 22, &mine, 6);
	__builtin_memcpy(out + 28, kMe, 4);
	__builtin_memset(out + 32, 0, 6);
	__builtin_memcpy(out + 38, kRouter, 4);
	answer(out, 42, [&](const std::byte* at, uint32_t length) {
		if (length < 42 || type_of(at) != 0x0806 || at[21] != std::byte{2} ||
		    __builtin_memcmp(at + 28, kRouter, 4) != 0) {
			return false;
		}
		__builtin_memcpy(&router, at + 22, 6);
		return true;
	});
	NEED(router != 0, 0);
	uint32_t echoes = 0;
	for (uint32_t size = 1; size <= 1472; size += size < 64 || size > 1460 ? 1 : 13, echoes++) {
		header(out, router, mine, 0x0800);
		std::byte* const ip = out + 14;
		__builtin_memset(ip, 0, 28);
		ip[0] = std::byte{0x45};
		big(ip + 2, 28 + size);
		big(ip + 4, size);
		ip[8] = std::byte{64};
		ip[9] = std::byte{1};
		__builtin_memcpy(ip + 12, kMe, 4);
		__builtin_memcpy(ip + 16, kRouter, 4);
		big(ip + 10, checksum({ip, 20}));
		ip[20] = std::byte{8};
		big(ip + 24, 0x4B61);
		big(ip + 26, size);
		for (uint32_t k = 0; k < size; k++) {
			ip[28 + k] = byte_of(size, k);
		}
		big(ip + 22, checksum({ip + 20, 8 + size}));
		answer(out, 42 + size, [&](const std::byte* at, uint32_t length) {
			if (length < 42 + size || type_of(at) != 0x0800 || at[23] != std::byte{1} ||
			    at[34] != std::byte{0}) {
				return false;
			}
			NEED(checksum({at + 34, 8 + size}) == 0, size);
			for (uint32_t k = 0; k < size; k++) {
				NEED(at[42 + k] == byte_of(size, k), size);
			}
			return true;
		});
	}
	kaos_net_counters c{};
	NEED(n.counters(me, c) == KAOS_DEV_DONE && c.frames_in > echoes, c.frames_in);
	Line() << "echoes " << echoes;
}

void net_qemu()
{
	const Caller me = service::me();
	Network a(open(0)), b(open(1)), c(open(2));
	Network* const all[] = {&a, &b, &c};
	Network* hub[2]{};
	uint64_t at[2]{}, mine = 0;
	Network* user = nullptr;
	for (Network* n : all) { // which is which, their addresses tell
		kaos_net_info i{};
		NEED(n->info(me, i) == KAOS_DEV_DONE, 0);
		if (i.address[5] < 2) {
			hub[i.address[5]] = n;
			at[i.address[5]] = address_of(i);
		} else {
			user = n;
			mine = address_of(i);
		}
		NEED(n->open(me) == KAOS_DEV_DONE, i.address[5]);
	}
	NEED(hub[0] != nullptr && hub[1] != nullptr && user != nullptr, 0);
	constexpr uint64_t kFrames = 100'000;
	flow(*hub[0], at[0], *hub[1], at[1], kFrames);
	flow(*hub[1], at[1], *hub[0], at[0], kFrames);
	ping(*user, mine);
}

} // namespace

const Scenario kNetScenarios[] = {{"net-calls", net_calls}, {"net-flow", net_flow},
                                  {"net-dry", net_dry},     {"net-link", net_link},
                                  {"net-stops", net_stops}, {"net-death", net_death},
                                  {"net-gone", net_gone},   {"net-owner", net_owner},
                                  {"net-qemu", net_qemu},   {nullptr, nullptr}};

} // namespace scenario
