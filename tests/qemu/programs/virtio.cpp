// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// M9's test driver (LLD-02.6 §4.14): QEMU's virtio random-number source and disk, driven from user
// space with a window, a line and a stream. What a device is to read or write is lent to it, and
// its addresses are the ones ATTACH gave. The leases end in order, by their deadline, and with a
// device that has yet to write to a page its memory no longer has. What a driver that died had lent
// is nobody's until its device has been reset, or its supply cut. Where the interrupt controller
// takes messages, the disk sends some.
#include "hw.hpp"
#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "virtio";

namespace {

using u16 = std::uint16_t;

constexpr u64 kFirst = 0x1000'1000;            // QEMU virt's eight transports, a page each...
constexpr u32 kTransports = 8, kFirstLine = 1; // ...and a line each
constexpr u32 kRng = 4, kDisk = 2;             // DeviceID
constexpr u64 kSector = 512, kReads = 1000;

// The transport's registers (virtio 1.2 §4.2.2).
enum Reg : u64 {
	Magic = 0x00,
	Version = 0x04,
	DeviceId = 0x08,
	DeviceFeatures = 0x10,
	DeviceFeaturesSel = 0x14,
	DriverFeatures = 0x20,
	DriverFeaturesSel = 0x24,
	QueueSel = 0x30,
	QueueNumMax = 0x34,
	QueueNum = 0x38,
	QueueReady = 0x44,
	QueueNotify = 0x50,
	InterruptStatus = 0x60,
	InterruptAck = 0x64,
	Status = 0x70,
	QueueDesc = 0x80,
	QueueDriver = 0x90,
	QueueDevice = 0xA0,
};
enum : u32 { Acknowledge = 1, Driver = 2, DriverOk = 4, FeaturesOk = 8 };

// The split queue in page 0 (§2.7).
constexpr u32 kQueue = 8;
struct Desc {
	u64 addr;
	u32 len;
	u16 flags, next;
};
constexpr u16 kNext = 1, kWrite = 2;
struct Avail {
	u16 flags, idx, ring[kQueue];
};
struct Used {
	u16 flags, idx;
	struct {
		u32 id, len;
	} ring[kQueue];
};
struct Page0 {
	Desc desc[kQueue];
	u8 pad0[0x100 - sizeof(Desc) * kQueue];
	Avail avail;
	u8 pad1[0x100 - sizeof(Avail)];
	Used used; // the device's, in blocks of its own
};
static_assert(offsetof(Page0, avail) == 0x100 && offsetof(Page0, used) == 0x200);
constexpr u64 kUsedAt = 0x200;

void dma_fence()
{
	asm volatile("fence iorw, iorw" : : : "memory");
}

struct Seg {
	u64 at; // the device's address
	u32 len;
	bool writes; // the device does
};

u32 g_slot[2]; // the rng's transport and the disk's
u64 device_id(u32 slot)
{
	return (kFirst + slot * kPage) >> 12;
}

class Virtio
{
  public:
	explicit Virtio(u32 slot, kaos_handle_t of = 0) : slot_(slot), lease(of != 0 ? of : root())
	{
		regs = window(lease, kFirst + slot * kPage, 1);
		stream = made(op(KAOS_LEASE_OP_STREAM, lease, device_id(slot)), "a stream");
		kaos_cap_info i{};
		is(call(KAOS_SYS_CAP_INFO, stream, reinterpret_cast<u64>(&i)), KAOS_OK, "cap_info");
		coherent_ = (i.aux1 & KAOS_STREAM_AUX1_COHERENT) != 0;
		mem_ = made(call(KAOS_SYS_MEM_CREATE, 2, KAOS_MEM_EAGER), "a queue's memory");
		ram = map(mem_, 0, 2, kReadWrite);
		check(ram != 0, "a queue's mapping");
		id = attach(mem_, 2, at);
		// The driver before this one may still be on its way out on another core: nobody waited
		// for its lease's CLEAR, after which the line is free for sure.
		kaos_sysret l = op(KAOS_LEASE_OP_LINE, lease, kFirstLine + slot);
		for (const u64 t0 = Watch::now_ns();
		     l.status == KAOS_BUSY && Watch::now_ns() - t0 < 1000 * kMs; yield()) {
			l = op(KAOS_LEASE_OP_LINE, lease, kFirstLine + slot);
		}
		line = made(l, "a line");
		set_ = made(call(KAOS_SYS_WAITSET_CREATE), "a wait set");
		is(call(KAOS_SYS_WAITSET_WATCH, set_, line, KAOS_WS_FIRED, 1), KAOS_OK, "a watch");
		begin();
	}
	Virtio(const Virtio&) = delete;
	Virtio& operator=(const Virtio&) = delete;
	~Virtio()
	{
		if (crashes) {
			(void)call(KAOS_SYS_CAP_CLOSE, lease, KAOS_CAP_CLOSE_DESTROY);
			lease = 0;
		} else {
			(void)op(KAOS_LEASE_OP_DONE, lease); // the device is quiet
		}
		for (const kaos_handle_t h : {set_, line, stream, mem_, lease}) {
			if (h != 0) {
				close(h);
			}
		}
		unmap(ram, 2);
		unmap(regs, 1);
	}

	u64 attach(kaos_handle_t memory, u32 pages, u64* to) const
	{
		const kaos_attach_req q{
		    .memory = memory, .first_page = 0, .page_count = pages, .direction = 3, .reserved = 0};
		const kaos_sysret r =
		    op(KAOS_LEASE_OP_ATTACH, stream, reinterpret_cast<u64>(&q), reinterpret_cast<u64>(to));
		check(r.status == KAOS_OK && r.r2 == pages, "an ATTACH");
		return r.r1;
	}
	void reset() const
	{
		store(regs + Status, 0);
		check(load(regs + Status) == 0, "a reset");
	}
	// What the device reads or writes of page 1, handed over before a request and after it.
	void hand(u64 offset, u64 length, u64 way) const
	{
		if (!coherent_) {
			is(op(KAOS_LEASE_OP_STREAM_SYNC, stream, id, offset, length, way), KAOS_OK,
			   "a STREAM_SYNC");
		}
	}
	// One chain, and its interrupt; the bytes that the device says it wrote.
	u32 request(const Seg* seg, u32 n)
	{
		post(seg, n);
		return complete();
	}
	void post(const Seg* seg, u32 n)
	{
		auto* const q = reinterpret_cast<volatile Page0*>(ram);
		for (u32 i = 0; i < n; i++) {
			q->desc[i].addr = seg[i].at;
			q->desc[i].len = seg[i].len;
			q->desc[i].flags = u16((i + 1 < n ? kNext : 0U) | (seg[i].writes ? kWrite : 0U));
			q->desc[i].next = u16(i + 1);
		}
		q->avail.ring[sent_ % kQueue] = 0;
		dma_fence();
		q->avail.idx = ++sent_;
		hand(0, kUsedAt, KAOS_SYNC_TO_DEVICE);
		dma_fence();
		store(regs + QueueNotify, 0);
	}
	u32 complete()
	{
		kaos_wait_event e{};
		const kaos_sysret r = call(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<u64>(&e), 1,
		                           Watch::now_ns() + 2000 * kMs);
		if (r.status != KAOS_OK || e.bits != KAOS_WS_FIRED || e.timestamp_ns == 0) {
			give_up("a request without its interrupt");
		}
		const u32 why = load(regs + InterruptStatus);
		check(why == 1, "InterruptStatus");
		store(regs + InterruptAck, why);
		is(op(KAOS_LEASE_OP_ACK, line), KAOS_OK, "an ACK");
		hand(kUsedAt, sizeof(Used), KAOS_SYNC_AFTER_DEVICE_WRITE);
		dma_fence();
		const auto* const q = reinterpret_cast<const volatile Page0*>(ram);
		if (q->used.idx != sent_) {
			give_up("the used ring");
		}
		return q->used.ring[(sent_ - 1) % kQueue].len;
	}
	u16 requests() const { return sent_; }
	u32 source() const { return kFirstLine + slot_; }

  private:
	void queue_at(u64 reg, u64 to) const
	{
		store(regs + reg, u32(to));
		store(regs + reg + 4, u32(to >> 32));
	}
	void begin() const
	{
		reset();
		store(regs + Status, Acknowledge);
		store(regs + Status, u32{Acknowledge} | Driver);
		store(regs + DeviceFeaturesSel, 1);
		check((load(regs + DeviceFeatures) & 1) != 0, "VIRTIO_F_VERSION_1");
		store(regs + DriverFeaturesSel, 0);
		store(regs + DriverFeatures, 0);
		store(regs + DriverFeaturesSel, 1);
		store(regs + DriverFeatures, 1);
		store(regs + Status, u32{Acknowledge} | Driver | FeaturesOk);
		check((load(regs + Status) & FeaturesOk) != 0, "FEATURES_OK");
		store(regs + QueueSel, 0);
		check(load(regs + QueueNumMax) >= kQueue, "QueueNumMax");
		store(regs + QueueNum, kQueue);
		queue_at(QueueDesc, at[0]);
		queue_at(QueueDriver, at[0] + offsetof(Page0, avail));
		queue_at(QueueDevice, at[0] + offsetof(Page0, used));
		store(regs + QueueReady, 1);
		store(regs + Status, u32{Acknowledge} | Driver | FeaturesOk | DriverOk);
	}

	u32 slot_;
	u16 sent_ = 0;
	bool coherent_ = true;
	kaos_handle_t set_ = 0, mem_ = 0;

  public:
	kaos_handle_t lease, stream = 0, line = 0;
	u64 regs = 0, ram = 0; // here
	u64 at[2]{};           // the queue's page and the buffers', to the device
	u64 id = 0;            // the attachment of both
	bool crashes = false;  // it goes without a word
};

// What a bus manager does for a device whose driver died: the pages that its reset frees.
u64 reset(u32 slot)
{
	const kaos_handle_t l = root();
	const u64 token = op(KAOS_LEASE_OP_STOP_BEGIN, l, device_id(slot)).r1;
	const u64 regs = window(l, kFirst + slot * kPage, 1);
	store(regs + Status, 0);
	check(load(regs + Status) == 0, "a reset");
	const kaos_sysret r = op(KAOS_LEASE_OP_STOP_PROVED, l, device_id(slot), token);
	is(r, KAOS_OK, "STOP_PROVED");
	unmap(regs, 1);
	close(l);
	return r.r1;
}
u64 lost(kaos_handle_t lease)
{
	return op(KAOS_LEASE_OP_UNCONFINED, lease).r2;
}

// ---- The disk's requests, in page 1: the header, the status, and from 512 on the data -----------

constexpr u64 kStatusAt = 16, kDataAt = 512;

u8* data(const Virtio& d)
{
	return reinterpret_cast<u8*>(d.ram + kPage + kDataAt);
}
void transfer(Virtio& d, u64 sector, u32 sectors, bool write, u64 to = 0)
{
	struct Header {
		u32 type, reserved;
		u64 sector;
	};
	const u64 page = d.ram + kPage;
	*reinterpret_cast<Header*>(page) = {write ? 1U : 0U, 0, sector}; // a fence follows
	auto* const status = reinterpret_cast<volatile u8*>(page + kStatusAt);
	*status = 0xFF;
	const u32 bytes = u32(sectors * kSector);
	const Seg seg[3] = {{d.at[1], sizeof(Header), false},
	                    {to != 0 ? to : d.at[1] + kDataAt, bytes, !write},
	                    {d.at[1] + kStatusAt, 1, true}};
	d.hand(kPage, kPage, KAOS_SYNC_BEFORE_DEVICE_WRITE);
	const u32 wrote = d.request(seg, 3);
	d.hand(kPage, kPage, KAOS_SYNC_AFTER_DEVICE_WRITE);
	check(wrote == (write ? 1 : bytes + 1) && *status == 0, "the disk's answer");
}
bool holds(const Virtio& d, u64 sector, u32 sectors)
{
	for (u32 i = 0; i < sectors * kSector; i++) {
		if (data(d)[i] != u8(sector + i / kSector + i % kSector)) {
			return false;
		}
	}
	return true;
}

// ---- The scenarios -----------------------------------------------------------------------------

void find()
{
	const kaos_handle_t l = root();
	const u64 va = window(l, kFirst, kTransports);
	g_slot[0] = g_slot[1] = kTransports;
	for (u32 i = 0; i < kTransports; i++) {
		const u64 t = va + i * kPage;
		check(load(t + Magic) == 0x7472'6976 && load(t + Version) == 2, "a transport");
		const u32 is = load(t + DeviceId);
		g_slot[0] = is == kRng ? i : g_slot[0];
		g_slot[1] = is == kDisk ? i : g_slot[1];
	}
	unmap(va, kTransports);
	close(l);
	if (g_slot[0] == kTransports || g_slot[1] == kTransports) {
		give_up("no devices");
	}
}

void random()
{
	constexpr u32 kBytes = 256;
	Virtio d(g_slot[0]);
	auto* const to = reinterpret_cast<volatile u8*>(d.ram + kPage);
	for (u32 round = 0; round < 4; round++) {
		const Seg seg{d.at[1], kBytes, true};
		d.hand(kPage, kBytes, KAOS_SYNC_BEFORE_DEVICE_WRITE);
		const u32 wrote = d.request(&seg, 1);
		d.hand(kPage, kBytes, KAOS_SYNC_AFTER_DEVICE_WRITE);
		check(wrote == kBytes, "the bytes of the rng");
		u32 set = 0;
		for (u32 i = 0; i < kBytes; i++) {
			set += u32(__builtin_popcount(to[i]));
			to[i] = 0;
		}
		check(set > 4 * kBytes - 400 && set < 4 * kBytes + 400, "random bytes");
	}
	const kaos_sysret i = op(KAOS_LEASE_OP_INFO, d.line);
	check(i.status == KAOS_OK && i.r1 != 0 && i.r2 == d.requests() && i.r3 == d.source(), "INFO");

	// The device writes to pages that their memory has let go of; they are nobody else's yet.
	const kaos_handle_t m = made(call(KAOS_SYS_MEM_CREATE, 4, KAOS_MEM_RESIZABLE, 4), "a memory");
	u64 lent[4];
	const u64 id = d.attach(m, 4, lent);
	is(call(KAOS_SYS_MEM, KAOS_MEM_OP_RESIZE, m, 0), KAOS_OK, "a shrink under a loan");
	const Seg seg{lent[3], kPage, true};
	check(d.request(&seg, 1) == kPage, "a write to a page on loan");
	is(op(KAOS_LEASE_OP_DETACH, d.stream, id), KAOS_OK, "a DETACH");
	close(m);
	d.reset();
}

void disk()
{
	Virtio d(g_slot[1]);
	transfer(d, 0, 4, false);
	check(holds(d, 0, 4), "sectors 0 to 3");
	for (u32 i = 0; i < 2 * kSector; i++) {
		data(d)[i] = 0xA5;
	}
	transfer(d, 8, 1, true);
	transfer(d, 7, 1, false);
	check(holds(d, 7, 1), "the sector before the written one");
	transfer(d, 8, 1, false);
	bool same = true;
	for (u32 i = 0; i < kSector; i++) {
		same = same && data(d)[i] == 0xA5;
	}
	check(same, "the written sector");
	u32 bad = 0;
	for (u64 i = 0; i < kReads; i++) {
		const u64 sector = 16 + i % 100;
		transfer(d, sector, 1, false);
		bad += holds(d, sector, 1) ? 0 : 1;
	}
	check(bad == 0, "a sector read wrong");
	const kaos_sysret i = op(KAOS_LEASE_OP_INFO, d.line);
	check(i.r2 == d.requests() && i.r2 == kReads + 4, "an interrupt too many or too few");
	d.reset();
}

// §4.3 with a device at work: its driver stops it and says DONE, or its deadline passes.
void ends()
{
	for (const bool answered : {true, false}) {
		Virtio d(g_slot[1]);
		transfer(d, 0, 4, false);
		const Watch w(d.lease, KAOS_WS_CLEAR);
		const u64 t0 = Watch::now_ns();
		is(op(KAOS_LEASE_OP_END, d.lease), KAOS_BUSY, "END");
		check(op(KAOS_LEASE_OP_STATE, d.lease).r1 == KAOS_LEASE_QUIESCING, "it is not quiescing");
		if (answered) {
			d.reset();
			is(op(KAOS_LEASE_OP_DETACH, d.stream, d.id), KAOS_OK, "a DETACH as the lease ends");
			is(op(KAOS_LEASE_OP_DONE, d.lease), KAOS_OK, "DONE");
		}
		check(w.next(1000 * kMs) == KAOS_WS_CLEAR, "it is not clear");
		check(answered || Watch::now_ns() - t0 < 200 * kMs, "a deadline of 50 ms");
		check(op(KAOS_LEASE_OP_STATE, d.lease).r1 == KAOS_LEASE_CLEAR, "STATE");
		check(!survives(try_load, d.regs), "a load after the end of the lease");
		is(op(KAOS_LEASE_OP_ACK, d.line), KAOS_REVOKED, "an ACK after it");
		is(op(KAOS_LEASE_OP_DETACH, d.stream, d.id), KAOS_REVOKED, "a DETACH after it");
	}
	check(reset(g_slot[1]) == 2, "the pages of a driver that did not answer");
}

// §4.8 to §4.10: the disk as a part, with the supply it needs. Its driver dies, and another has it;
// then the supply goes from under that one.
void shared()
{
	const u32 slot = g_slot[1];
	const kaos_handle_t l = root();
	const kaos_handle_t power = made(call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_CREATE), "a supply");
	kaos_lease_spec s = no_spec();
	s.mmio[0] = {kFirst + slot * kPage, 1};
	s.wires[0] = {kFirstLine + slot, 1};
	s.dma[0].flags = KAOS_DMA_COHERENT;
	s.dma[0].first = u32(device_id(slot));
	s.dma[0].count = 1;
	s.dma[0].nwin = 1;
	s.dma[0].win[0] = {0, ~u64{0}, 0};
	const kaos_handle_t part =
	    made(op(KAOS_LEASE_OP_PART_OFFER, l, reinterpret_cast<u64>(&s),
		        reinterpret_cast<u64>(&power), 1, KAOS_LEASE_DIVIDE_PASS_DMA_DIRECT),
		     "a part");
	is(op(KAOS_LEASE_OP_WINDOW, l, kFirst + slot * kPage, 1), KAOS_CONFLICT, "what is a part's");
	{
		Virtio d(slot, made(op(KAOS_LEASE_OP_PART_CLAIM, part), "a claim"));
		is(op(KAOS_LEASE_OP_PART_CLAIM, part), KAOS_BUSY, "a second claim");
		is(op(KAOS_LEASE_OP_WINDOW, d.lease, kFirst + g_slot[0] * kPage, 1), KAOS_OUT_OF_RANGE,
		   "another transport");
		transfer(d, 16, 1, false);
		check(holds(d, 16, 1), "a part's disk");
		d.crashes = true;
	}
	kaos_sysret again = op(KAOS_LEASE_OP_PART_CLAIM, part);
	for (const u64 t0 = Watch::now_ns();
	     again.status == KAOS_BUSY && Watch::now_ns() - t0 < 1000 * kMs; yield()) {
		again = op(KAOS_LEASE_OP_PART_CLAIM, part);
	}
	check(lost(l) == 2, "a dead driver's pages are not kept");
	check(reset(slot) == 2 && lost(l) == 0, "a reset does not free them");
	{
		Virtio d(slot, made(again, "a claim after a death"));
		transfer(d, 17, 1, false);
		check(holds(d, 17, 1), "the disk's next driver");
		const Watch over(power, KAOS_WS_CLEAR), asked(d.lease, KAOS_WS_QUIESCING);
		const kaos_sysret e = call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_END, power);
		check(e.status == KAOS_OK && e.r1 == KAOS_SUPPLY_END_BEGUN, "END of a supply");
		check(asked.told(KAOS_WS_QUIESCING, 1000 * kMs), "a driver is not asked");
		check(over.told(KAOS_WS_CLEAR, 1000 * kMs), "a supply's end does not end");
		check(!survives(try_load, d.regs), "a load from a device that may be cut");
		check(lost(l) == 2, "the pages of one whose supply went");
	}
	(void)reset(slot); // as the cut does; it proves them too, if it comes first
	const kaos_sysret cut = call(KAOS_SYS_SUPPLY, KAOS_SUPPLY_OP_DONE, power);
	check(cut.status == KAOS_OK && lost(l) == 0, "DONE of a supply");
	is(op(KAOS_LEASE_OP_PART_CLAIM, part), KAOS_REVOKED, "a part without its supply");
	for (const kaos_handle_t h : {part, power, l}) {
		close(h);
	}
}

// §4.5.4: a line that its device fires by a write. The disk writes a sector with the number in it.
u32 messages()
{
	u32 sent = 0;
	const kaos_handle_t l = root();
	const u64 other = g_support->cores_online > 1 ? 1 : 0;
	for (const u64 core : {u64{KAOS_LEASE_MSI_THIS_CORE}, other}) {
		const kaos_sysret m = op(KAOS_LEASE_OP_MSI, l, core);
		if (m.status == KAOS_UNSUPPORTED) {
			break; // a PLIC
		}
		const kaos_handle_t line = made(m, "a line of messages");
		const Watch w(line, KAOS_WS_FIRED);
		Virtio d(g_slot[1]);
		for (u32 i = 0; i < kSector; i++) {
			data(d)[i] = i < 4 ? u8(m.r3 >> (8 * i)) : 0;
		}
		transfer(d, 8, 1, true);
		const auto fire = [&] { transfer(d, 8, 1, false, m.r2); };
		const auto fired = [&](u64 ms) { return w.next(ms * kMs) == KAOS_WS_FIRED; };
		fire();
		check(fired(1000), "a message is lost");
		fire();
		check(!fired(5), "a message before its ACK");
		is(op(KAOS_LEASE_OP_ACK, line), KAOS_OK, "an ACK");
		check(fired(1000), "a message that came before the ACK is lost");
		is(op(KAOS_LEASE_OP_LINE_MASK, line, 1), KAOS_OK, "LINE_MASK");
		is(op(KAOS_LEASE_OP_ACK, line), KAOS_OK, "an ACK");
		fire();
		check(!fired(5), "a message through a mask");
		is(op(KAOS_LEASE_OP_LINE_MASK, line, 0), KAOS_OK, "LINE_MASK");
		check(fired(1000), "a message that came while it was masked is lost");
		const kaos_sysret i = op(KAOS_LEASE_OP_INFO, line);
		check(i.r2 == 3, "the messages told of");
		sent += u32(i.r2);
		is(op(KAOS_LEASE_OP_DESTROY_DERIVED, l, line), KAOS_OK, "DESTROY_DERIVED");
		close(line);
		d.reset();
	}
	close(l);
	return sent;
}

// §4.12: a line that another domain has a handle of ends for it too.
void derived(Loader& l)
{
	const kaos_handle_t lease = root();
	const kaos_handle_t line =
	    made(op(KAOS_LEASE_OP_LINE, lease, kFirstLine + g_slot[1]), "a line to grant");
	for (const u64 want : {u64{KAOS_OK}, u64{KAOS_REVOKED}}) {
		Child c;
		if (l.load("system/test/virtiopeer", KAOS_AUTH_LOG, c) != nullptr) {
			give_up("no peer");
		}
		c.start->word[0] = Loader::grant(c, line, KAOS_RIGHT_ACK);
		if (want == KAOS_REVOKED) {
			is(op(KAOS_LEASE_OP_DESTROY_DERIVED, lease, line), KAOS_OK, "DESTROY_DERIVED");
		}
		check(Loader::start(c, KAOS_INIT_PRIORITY, true), "the peer did not start");
		check(u64(Loader::finish(c)) == want, "the peer's ACK");
	}
	close(line);
	close(lease);
}

} // namespace

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	Loader l;
	if (!l.open()) {
		give_up("no image");
	}
	find();
	Line() << "virtio: rng " << device_id(g_slot[0]) << " disk " << device_id(g_slot[1]);
	u64 frames = 0;
	u32 sent = 0;
	for (u32 round = 0; round < 2; round++) { // the first has this program's own tables grow
		random();
		disk();
		ends();
		derived(l);
		shared();
		sent += messages();
		const u64 now = settled();
		check(round == 0 || now == frames, "frames are left behind");
		frames = now;
	}
	Line() << "virtio: messages=" << sent;
	Line() << "virtio: reads=" << 2 * kReads << " selftest=" << (g_bad != 0 ? "FAIL" : "ok");
	exit(g_bad);
}
