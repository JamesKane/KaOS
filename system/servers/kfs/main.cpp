// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The KFS server (LLD-06.4, LLD-06.8): one volume on the range of a disk that the vfs gave it.
// With `--probe` it says whether the range has a KFS volume and ends; with `volume=<number>` it
// mounts it and serves the file protocol until it is told to stop. One thread: the endpoint's
// calls, the sessions' rings, the page faults of mappings and the commits take turns, and a
// request that needs the disk waits for it here.
#include "volume.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <kaos/abi/ipc.h>
#include <kaos/abi/rights.h>
#include <kaos/deviceclient/disk.hpp>
#include <kaos/fs/protocol.h>
#include <kaos/fsserver/service.hpp>
#include <kaos/logclient/logclient.hpp>
#include <kaos/service/ask.hpp>
#include <kaos/service/service.hpp>
#include <kaos/service/shared.hpp>
#include <unordered_map>

using namespace kaos;
using service::kcall;
using service::self;

namespace {

constexpr uint64_t kSecond = 1'000'000'000;
constexpr uint64_t kPool = KAOS_BLOCK_POOL_MAX, kUnit = KAOS_BLOCK_POOL_UNIT;
constexpr uint64_t kFilesCookie = 1, kPagerCookie = 3;
// Pages of the cache. The vfs will divide half of the machine's memory among its servers
// (LLD-06.8 §2); until it does, each has this much. A test's build has little, so that pages go.
#if defined(KAOS_KFS_TEST_ORDERS)
constexpr uint64_t kBudget = 256;
#else
constexpr uint64_t kBudget = 16384;
#endif

// The driver's rings as the engine's device. A request's bytes are in the pool from its
// submission to its completion (LLD-05.5 §4.3); the engine's own buffers stay its own.
class RingDisk final : public kfs::BlockDevice
{
  public:
	RingDisk(devices::Disk& disk, const kaos_block_info& info) : disk_(disk), info_(info)
	{
		used_.resize(disk.pool().size() / kUnit, false);
	}
	kfs::BlockInfo info() const override
	{
		return {.units = info_.blocks,
		        .unit = info_.block_size,
		        .cache = (info_.flags & KAOS_BLOCK_CACHE) != 0,
		        .fua = (info_.flags & KAOS_BLOCK_FUA) != 0,
		        .discard = (info_.flags & KAOS_BLOCK_CAN_DISCARD) != 0};
	}
	bool submit(const kfs::BlockRequest& r) override
	{
		const bool data = r.op == kfs::BlockRequest::Read || r.op == kfs::BlockRequest::Write;
		const uint64_t bytes = data ? uint64_t{r.units} * info_.block_size : 0;
		const uint64_t units = (bytes + kUnit - 1) / kUnit;
		uint32_t slot = 0;
		while (slot < kSlots && open_[slot].busy) {
			slot++;
		}
		uint64_t at = 0;
		if (slot == kSlots || !place(units, at)) {
			return false;
		}
		if (r.op == kfs::BlockRequest::Write) {
			std::memcpy(disk_.pool().data() + at * kUnit, r.data, bytes);
		}
		constexpr uint16_t kOps[] = {KAOS_BLOCK_READ, KAOS_BLOCK_WRITE, KAOS_BLOCK_FLUSH,
		                             KAOS_BLOCK_DISCARD};
		// No more in one request than the driver takes (LLD-05.5 §3.2): a long one goes in
		// pieces, and is done when the last of them is.
		const uint32_t most = !data                        ? r.units
		                      : info_.transfer_blocks != 0 ? info_.transfer_blocks
		                                                   : 128;
		uint32_t pieces = 0;
		for (uint32_t done = 0; done < r.units || pieces == 0;) {
			const uint32_t n = std::min(r.units - done, most);
			queue_.push_back({.tag = slot,
			                  .op = kOps[r.op],
			                  .flags = uint16_t(r.fua ? KAOS_BLOCK_WITH_FUA : 0),
			                  .blocks = n,
			                  .first = r.first + done,
			                  .offset = at * kUnit + uint64_t{done} * info_.block_size,
			                  .reserved = {}});
			done += n;
			pieces++;
		}
		std::fill_n(used_.begin() + ptrdiff_t(at), units, true);
		open_[slot] = {.id = r.id,
		               .data = r.data,
		               .at = at,
		               .units = units,
		               .bytes = bytes,
		               .left = pieces,
		               .read = r.op == kfs::BlockRequest::Read,
		               .busy = true,
		               .ok = true,
		               .medium = false};
		send();
		return true;
	}
	bool next(kfs::BlockCompletion& out) override
	{
		send();
		for (kaos_block_completion c{}; disk_.next(c);) {
			if (c.tag >= kSlots || !open_[c.tag].busy) {
				continue;
			}
			Open& o = open_[c.tag];
			o.ok = o.ok && c.status == KAOS_DEV_DONE;
			o.medium = o.medium || c.status == KAOS_BLOCK_MEDIUM;
			if (--o.left != 0) {
				continue;
			}
			out = {.id = o.id, .ok = o.ok, .medium = o.medium};
			if (o.read && o.ok) {
				std::memcpy(o.data, disk_.pool().data() + o.at * kUnit, o.bytes);
			}
			std::fill_n(used_.begin() + ptrdiff_t(o.at), o.units, false);
			o.busy = false;
			send();
			return true;
		}
		return false;
	}
	// Until a completion may be there. False: the driver is gone.
	bool wait()
	{
		send();
		return disk_.wait(0) == KAOS_DEV_DONE;
	}

  private:
	static constexpr uint32_t kSlots = KAOS_BLOCK_DEPTH;
	struct Open {
		kfs::u32 id = 0;
		kfs::u8* data = nullptr;
		uint64_t at = 0, units = 0, bytes = 0;
		uint32_t left = 0; // pieces that are not done yet
		bool read = false, busy = false, ok = true, medium = false;
	};
	// As many of the pieces that wait as the driver's ring has room for.
	void send()
	{
		bool any = false;
		while (!queue_.empty() && disk_.submit(queue_.front())) {
			queue_.pop_front();
			any = true;
		}
		if (any) {
			disk_.ring();
		}
	}
	// The first run of free units that is long enough.
	bool place(uint64_t units, uint64_t& at) const
	{
		uint64_t run = 0;
		for (uint64_t i = 0; i < used_.size() && units != 0; i++) {
			run = used_[i] ? 0 : run + 1;
			if (run == units) {
				at = i + 1 - units;
				return true;
			}
		}
		return units == 0;
	}

	devices::Disk& disk_;
	kaos_block_info info_;
	std::vector<bool> used_;
	std::deque<kaos_block_request> queue_;
	Open open_[kSlots];
};

// LLD-06.8's calls to the kernel (LLD-02.4 §4.11, §4.18, §4.19).
class KernelPages final : public fsserver::PageKernel
{
  public:
	explicit KernelPages(kaos_handle_t pager) : pager_(pager)
	{
		scratch_memory_ = kcall(KAOS_SYS_MEM_CREATE, fsserver::kScratchPages, KAOS_MEM_EAGER).r1;
		scratch_ = reinterpret_cast<uint8_t*>(kcall(KAOS_SYS_VM_MAP, domain(), scratch_memory_, 0,
		                                            fsserver::kScratchPages, 0,
		                                            uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
		                                          .r1);
	}
	bool ready() const { return scratch_ != nullptr; }

	uint64_t create(uint64_t max, uint64_t value) override
	{
		kaos_handle_t badge = kcall(KAOS_SYS_BADGE_MINT, pager_, value).r1;
		const kaos_handle_t memory =
		    badge != 0 ? kcall(KAOS_SYS_MEM_CREATE, 0,
			                   uint32_t{KAOS_MEM_PAGED} | KAOS_MEM_RESIZABLE, max, badge)
		                     .r1
			           : 0;
		if (memory == 0) {
			service::close(badge);
			return 0;
		}
		badges_[memory] = badge;
		return memory;
	}
	void close(uint64_t memory) override
	{
		(void)kcall(KAOS_SYS_CAP_CLOSE, memory);
		if (const auto it = badges_.find(memory); it != badges_.end()) {
			service::close(it->second);
			badges_.erase(it);
		}
	}
	bool resize(uint64_t memory, uint64_t pages) override
	{
		return kcall(KAOS_SYS_MEM, KAOS_MEM_OP_RESIZE, memory, pages).status == KAOS_OK;
	}
	std::span<uint8_t> scratch() override
	{
		return {scratch_, fsserver::kScratchPages * fsserver::kPageBytes};
	}
	bool supply(uint64_t memory, uint64_t first, uint64_t scratch_first, uint64_t pages) override
	{
		return kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SUPPLY, memory, first, scratch_memory_,
		             scratch_first, pages)
		           .status == KAOS_OK;
	}
	bool discard(uint64_t memory, uint64_t first, uint64_t pages, uint64_t& kept) override
	{
		const kaos_sysret r = kcall(KAOS_SYS_MEM, KAOS_MEM_OP_DISCARD, memory, first, pages);
		kept = r.r2;
		return r.status == KAOS_OK;
	}
	bool scan(uint64_t memory, uint64_t first, uint64_t pages, uint32_t kind, bool clear,
	          uint64_t* bits, uint64_t& refs) override
	{
		const uint64_t what =
		    (kind == Accessed ? uint64_t{KAOS_MEM_SCAN_ACCESSED} : uint64_t{KAOS_MEM_SCAN_DIRTY}) |
		    (clear ? uint64_t{KAOS_MEM_SCAN_CLEAR} : 0);
		const kaos_sysret r = kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SCAN, memory, first, pages, what,
		                            reinterpret_cast<uint64_t>(bits));
		refs = r.r2;
		return r.status == KAOS_OK;
	}
	uint64_t share(uint64_t memory, bool write) override
	{
		// §4.7: to map it, and nothing else: never MANAGE, never MAP_EXEC.
		return kcall(KAOS_SYS_CAP_COPY, memory,
		             uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_GRANT |
		                 (write ? uint32_t{KAOS_RIGHT_MAP_WRITE} : 0U))
		    .r1;
	}
	uint8_t* map(uint64_t memory, uint64_t first, uint64_t pages) override
	{
		return reinterpret_cast<uint8_t*>(kcall(KAOS_SYS_VM_MAP, domain(), memory, first, pages, 0,
		                                        uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
		                                      .r1);
	}
	void unmap(uint8_t* at, uint64_t pages) override
	{
		(void)kcall(KAOS_SYS_VM_UNMAP, domain(), reinterpret_cast<uint64_t>(at), pages);
	}

  private:
	static kaos_handle_t domain() { return self().startup.slot(KAOS_SLOT_DOMAIN); }
	kaos_handle_t pager_, scratch_memory_ = 0;
	uint8_t* scratch_ = nullptr;
	std::unordered_map<uint64_t, kaos_handle_t> badges_;
};

// The time of day if the machine knows it; else from the kernel's start, in 2026.
struct WallClock final : kfs::Clock {
	const kaos_support_page* support = nullptr;
	kfs::i64 now() override
	{
		const uint64_t up = service::now(*support);
		for (;;) {
			const uint64_t seq = __atomic_load_n(&support->utc_seq, __ATOMIC_ACQUIRE);
			const uint64_t seconds = support->utc_seconds, nanos = support->utc_nanoseconds,
			               at = kaos_ticks_to_ns(support, support->utc_ticks_at);
			if ((seq & 1) != 0 || seq != __atomic_load_n(&support->utc_seq, __ATOMIC_ACQUIRE)) {
				continue;
			}
			if (seconds == 0) {
				return kfs::i64(1'798'761'600 * kSecond + up);
			}
			return kfs::i64(seconds * kSecond + nanos + (up - at));
		}
	}
};

// PROBED and SERVING have the same words. 0: status; 1: flags; 2, 3: the UUID; 4: the name's
// length, and the name.
uint64_t report(const Caller& me, uint64_t tag, const kfs::Superblock* sb)
{
	uint32_t words = 2;
	me.words[0] = sb != nullptr ? 0 : 1;
	me.words[1] = sb != nullptr && (sb->flags & kfs::kSuperSystem) != 0 ? 1 : 0;
	if (sb != nullptr) {
		const size_t size = std::min<size_t>(strnlen(sb->name, sizeof sb->name), 31);
		std::memcpy(&me.words[2], sb->uuid, 16);
		me.words[4] = size;
		me.words[5] = me.words[6] = me.words[7] = me.words[8] = 0;
		std::memcpy(&me.words[5], sb->name, size);
		words = 5 + uint32_t((size + 7) / 8);
	}
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, self().named("vfs"), tag, kaos_meta(words, 0),
		                   service::now(*me.support) + 4 * kSecond, 0);
	return r.status == KAOS_OK ? r.r1 : uint64_t{KAOS_FS_NOT_READY};
}

bool g_stop_asked;

// The library answers STOP itself, with a sync; this only sees it go by, so that the loop
// knows to mark the volume clean when the answer was not a refusal.
bool orders(void* /*self*/, service::Ask& ask)
{
	g_stop_asked = g_stop_asked ||
	               (ask.tag == KAOS_FS_STOP && !ask.kernel && ask.badge == KAOS_FS_BADGE_MASTER);
#if defined(KAOS_KFS_TEST_ORDERS)
	// Only in a test's build (tests/h3): a walk to `die!` ends the server as a fault would, and
	// with `hang!` it answers nobody for 15 s, which is less than the vfs waits.
	if (ask.tag == KAOS_FS_WALK && !ask.kernel) {
		const uint32_t words = ask.count - ask.caps;
		const uint64_t size = words > 5 ? ask.words[4] : 0;
		if (size == 4 && std::memcmp(&ask.words[5], "die!", 4) == 0) {
			(void)kcall(KAOS_SYS_DOMAIN_KILL, self().startup.slot(KAOS_SLOT_DOMAIN), 9);
		}
		if (size == 5 && std::memcmp(&ask.words[5], "hang!", 5) == 0) {
			service::sleep_until(service::now(*self().support) + 15 * kSecond);
		}
	}
#endif
	return false;
}

// §4.7: the faults of mappings. Each is answered before the next is read.
void page_faults(const Caller& me, kaos_handle_t pager, kfs::Served& volume)
{
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, pager, 1, 0, 0, 0);
		if (r.status != KAOS_OK) {
			return;
		}
		service::Ask ask(me.words, r, 1); // any tag but RESUME: a bus error
		if (ask.kernel && ask.tag == KAOS_KMSG_PAGE && volume.fault(ask.badge, ask.words[1])) {
			ask.answer(KAOS_PAGE_RESUME);
		}
	}
}

} // namespace

int kaos::service::service_main()
{
	const Caller me = service::me();
	const service::Self& s = self();
	const char* const order = s.startup.header().argc > 1 ? s.startup.argument(1) : "";
	const bool probing = std::strcmp(order, "--probe") == 0;
	const auto number =
	    uint32_t(std::strncmp(order, "volume=", 7) == 0 ? std::strtoul(order + 7, nullptr, 10) : 0);

	static devices::Disk disk(s.named("block"));
	kaos_block_info info{};
	if (disk.info(me, info) != KAOS_DEV_DONE ||
	    disk.open(me, KAOS_BLOCK_DEPTH, probing ? uint64_t{KAOS_BLOCK_POOL_MIN} : kPool) !=
	        KAOS_DEV_DONE) {
		if (probing) {
			(void)report(me, KAOS_VFS_PROBED, nullptr);
		}
		return 20;
	}
	static RingDisk device(disk, info);
	const kaos_handle_t pager = kcall(KAOS_SYS_ENDPOINT_CREATE).r1;
	static KernelPages kernel(pager);
	static WallClock clock;
	clock.support = me.support;
	static log::Writer log(s.startup.slot(KAOS_SLOT_SYSLOG));
	const uint64_t up = service::now(*me.support);
	static kfs::Served volume({.device = &device,
	                           .kernel = &kernel,
	                           .clock = &clock,
	                           .wait = [] { return device.wait(); },
	                           .log =
	                               [](const std::string& text) {
		                               (void)log.write(service::me(),
									                   3U << KAOS_LOG_FACILITY_SHIFT | 3U,
									                   {text.data(), text.size()});
	                               }},
	                          {.budget = kBudget,
	                           .windows = 4096,
	                           .files_kept = 16384,
	                           .generation = uint32_t(up >> 16) | 1});
	kfs::Superblock sb{};
	const bool mine = pager != 0 && kernel.ready() && volume.probe(sb);
	if (probing) {
		(void)report(me, KAOS_VFS_PROBED, mine ? &sb : nullptr);
		return 0;
	}
	service::Mapped state;
	if (!mine || number == 0 || s.endpoint == 0) {
		return !mine ? 20 : number == 0 ? 21 : 22;
	}
	if (!state.map(s.named("state"), fsserver::kStateBytes,
	               uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)) {
		return 23;
	}
	if (!volume.mount((info.flags & KAOS_BLOCK_READ_ONLY) != 0)) {
		return 24;
	}
	static fsserver::Core core(
	    volume, {reinterpret_cast<uint8_t*>(state.at), fsserver::kStateBytes}, number);
	core.adopt();
	static fsserver::Service files(core, volume, s.endpoint, me);
	files.other = orders;
	const kaos_handle_t set = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	if (set == 0 || !files.watch(set, kFilesCookie) ||
	    kcall(KAOS_SYS_WAITSET_WATCH, set, pager, KAOS_WS_READABLE, kPagerCookie).status !=
	        KAOS_OK) {
		return 25;
	}
	if (report(me, KAOS_VFS_SERVING, &sb) != KAOS_FS_DONE) {
		return 3;
	}
	bool more = true;
	for (;;) {
		// Until the next commit or the scrub's next step is due; at once if something waits in
		// the background.
		const kfs::i64 wall = clock.now(), due = volume.next_tend();
		// And until a notice that waits for its time is due (LLD-06.6 §4.1).
		const uint64_t notice = files.tend();
		uint64_t until =
		    more ? 1 : service::now(*me.support) + uint64_t(due > wall ? due - wall : 0) + 1;
		until = notice != 0 && notice < until ? notice : until;
		kaos_wait_event e[4]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, set, reinterpret_cast<uint64_t>(e), 4, until);
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
			if (e[i].cookie == kPagerCookie) {
				page_faults(me, pager, volume);
			} else {
				g_stop_asked = false;
				files.fired(e[i].cookie);
				if (g_stop_asked && core.stopped()) {
					return volume.unmount() ? 0 : 26;
				}
			}
		}
		more = volume.tend(false, r.status != KAOS_OK || r.r1 == 0);
		if (volume.failed()) {
			return 30; // the vfs starts another, which finds what was committed
		}
	}
}
