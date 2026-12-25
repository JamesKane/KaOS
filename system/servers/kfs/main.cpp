// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The KFS server (LLD-06.4, LLD-06.8): one volume on the range of a disk that the vfs gave it.
// With `--probe` it says whether the range has a KFS volume and ends; with `volume=<number>` it
// mounts it and serves the file protocol until it is told to stop. One thread, and nothing in it
// waits for the disk (LLD-06.4 §7): the endpoint's calls, the sessions' rings, the page faults of
// mappings and the commit take turns, and what misses is asked again when the disk has answered.
#include "ringdisk.hpp"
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
#include <vector>

using namespace kaos;
using service::kcall;
using service::self;

namespace {

constexpr uint64_t kSecond = 1'000'000'000;
constexpr uint64_t kFilesCookie = 1, kPagerCookie = 3, kDiskCookie = 4, kDriverCookie = 5;
// Numbers of faults for the volume, apart from those of the files' calls.
constexpr uint64_t kFaultCalls = uint64_t{1} << 63;
// Pages of the cache until the vfs says how many (LLD-06.8 §2). A test's build has little, and
// keeps to it, so that pages go.
#if defined(KAOS_KFS_TEST_ORDERS)
constexpr uint64_t kBudget = 256;
constexpr bool kBudgetFixed = true;
#else
constexpr uint64_t kBudget = 16384;
constexpr bool kBudgetFixed = false;
#endif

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
// length, and the name. `share`: how many pages the vfs lets the cache have.
uint64_t report(const Caller& me, uint64_t tag, const kfs::Superblock* sb,
                uint64_t* share = nullptr)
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
	if (share != nullptr && r.status == KAOS_OK && kaos_meta_words(r.r2) >= 1) {
		*share = me.words[0];
	}
	return r.status == KAOS_OK ? r.r1 : uint64_t{KAOS_FS_NOT_READY};
}

void say(uint32_t level, const std::string& text)
{
	static log::Writer log(self().startup.slot(KAOS_SLOT_SYSLOG));
	(void)log.write(service::me(), 3U << KAOS_LOG_FACILITY_SHIFT | level,
	                {text.data(), text.size()});
}

bool orders(void* /*self*/, service::Ask& ask)
{
	(void)ask;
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

// §4.7: the faults of mappings. One whose page has to be read waits in a list, without a limit of
// this server's: how many threads there are is the kernel's to limit.
struct Faults {
	struct Open {
		uint64_t call, token, badge, page;
	};
	std::vector<Open> open;
	uint64_t calls = kFaultCalls;

	// False: it misses still.
	bool serve(kfs::Served& volume, const Open& f)
	{
		(void)volume.begin(f.call);
		const kfs::Served::Fault r = volume.fault(f.badge, f.page);
		volume.end(f.call, r != kfs::Served::Fault::Later);
		if (r == kfs::Served::Fault::Later) {
			return false;
		}
		// Any tag but RESUME: a bus error.
		(void)kcall(KAOS_SYS_IPC_REPLY, f.token,
		            r == kfs::Served::Fault::Done ? uint64_t{KAOS_PAGE_RESUME} : 1, 0);
		return true;
	}
	void receive(const Caller& me, kaos_handle_t pager, kfs::Served& volume)
	{
		for (;;) {
			const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, pager, 1, 0, 0, 0);
			if (r.status != KAOS_OK) {
				return;
			}
			service::Ask ask(me.words, r, 1);
			if (!ask.kernel || ask.tag != KAOS_KMSG_PAGE) {
				continue;
			}
			const uint64_t page = ask.words[1];
			const Open f{
			    .call = ++calls, .token = ask.take_token(), .badge = ask.badge, .page = page};
			if (!serve(volume, f)) {
				open.push_back(f);
			}
		}
	}
	void resume(kfs::Served& volume)
	{
		std::erase_if(open, [&](const Open& f) { return serve(volume, f); });
	}
};

} // namespace

int kaos::service::service_main()
{
	const Caller me = service::me();
	const service::Self& s = self();
	const char* const order = s.startup.header().argc > 1 ? s.startup.argument(1) : "";
	const bool probing = std::strcmp(order, "--probe") == 0;
	const auto number =
	    uint32_t(std::strncmp(order, "volume=", 7) == 0 ? std::strtoul(order + 7, nullptr, 10) : 0);

	static kfs::RingDisk device(s.named("block"), probing ? 0 : s.named("vfs"));
	if (!device.open(me)) {
		if (probing) {
			(void)report(me, KAOS_VFS_PROBED, nullptr);
		}
		return 20;
	}
	const kaos_block_info& info = device.driver();
	const kaos_handle_t pager = kcall(KAOS_SYS_ENDPOINT_CREATE).r1;
	static KernelPages kernel(pager);
	static WallClock clock;
	clock.support = me.support;
	const uint64_t up = service::now(*me.support);
	static kfs::Served volume({.device = &device,
	                           .kernel = &kernel,
	                           .clock = &clock,
	                           .wait = [] { return device.wait(service::me()); },
	                           .log = [](const std::string& text) { say(3, text); },
	                           .note = [](const std::string& text) { say(5, text); }},
	                          {.budget = kBudget,
	                           .fixed = kBudgetFixed,
	                           .windows = 4096,
	                           .files_kept = 16384,
	                           .generation = uint32_t(up >> 16) | 1});
	kfs::Superblock sb{};
	const bool mine = pager != 0 && kernel.ready() && volume.probe(sb);
	if (probing) {
		(void)report(me, KAOS_VFS_PROBED, mine ? &sb : nullptr);
		return 0;
	}
	device.expect(sb.uuid);
	device.log = [](const std::string& text) { say(5, text); };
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
	device.watch(set, kDiskCookie);
	static Faults faults;
	uint64_t share = 0;
	if (report(me, KAOS_VFS_SERVING, &sb, &share) != KAOS_FS_DONE) {
		return 3;
	}
	if (share != 0) {
		volume.memory_share(share);
		say(5, "kfs: a cache of " + std::to_string(volume.cache().budget() / 256) + " MiB");
	}
	bool idle = false;
	for (;;) {
		if (volume.arrived()) {
			faults.resume(volume);
			files.resume();
		}
		const bool nobody = files.parked() == 0 && faults.open.empty();
		bool more = volume.turn(idle && nobody);
		if (volume.failed()) {
			return 30; // the vfs starts another, which finds what was committed
		}
		if (core.stopped()) {
			return volume.unmount() ? 0 : 26;
		}
		// Until the next commit or the scrub's next step is due; at once if something waits in
		// the background.
		const kfs::i64 wall = clock.now(), due = volume.next_tend(nobody);
		// And until a notice that waits for its time is due (LLD-06.6 §4.1).
		const uint64_t notice = files.tend();
		bool dead = false;
		more = !device.sleep(me, dead) || more;
		if (dead) {
			return 30;
		}
		uint64_t until =
		    more ? 1 : service::now(*me.support) + uint64_t(due > wall ? due - wall : 0) + 1;
		until = notice != 0 && notice < until ? notice : until;
		kaos_wait_event e[4]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, set, reinterpret_cast<uint64_t>(e), 4, until);
		idle = true;
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1; i++) {
			if (e[i].cookie == kPagerCookie) {
				faults.receive(me, pager, volume);
				idle = false;
			} else if (e[i].cookie != kDiskCookie && e[i].cookie != kDriverCookie) {
				files.fired(e[i].cookie);
				idle = false;
			}
		}
	}
}
