// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `init`'s start, and its supervisor thread (LLD-03.2 §4.1, §4.3, §4.8).
#include "init.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/version.h>
#include <kaos/fdt/fdt.hpp>

namespace kaos::init {

namespace {

constexpr uint64_t kPage = KAOS_PAGE_SIZE;
constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;
constexpr uint8_t kPriority = 184;     // LLD-03.6 §4.3
constexpr uint8_t kFirstPriority = 37; // BeOS 10, TIMESHARE (LLD-03.6 §3.1)
constexpr uint32_t kServerStack = 64 * 1024;
constexpr uint32_t kQueue = 256, kKeptQueue = 1024; // calls that wait at an endpoint
constexpr kstd::StrView kTable = "system/boot/services";

constexpr uint32_t kPass = uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT;
// Its size is told only to who may inspect it.
constexpr uint32_t kRead = uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_INSPECT | KAOS_RIGHT_GRANT;

// The Wait_Set's cookies: what, and which service.
enum What : uint64_t { kPosted, kEnded, kStandIn };
constexpr uint64_t cookie(What what, uint32_t i)
{
	return static_cast<uint64_t>(what) << 32 | i;
}

// NOLINTNEXTLINE(bugprone-throwing-static-initialization): constinit: nothing runs
constinit Init g_init;
alignas(16) constinit char g_server_stack[kServerStack]{};

// The kernel's panic says the rest (LLD-02.7 §4.8).
[[noreturn]] void end(const char* why, const char* more = "")
{
	Line() << why << more;
	for (;;) {
		(void)kcall(KAOS_SYS_DOMAIN_KILL, g_init.own_domain(), 1);
		(void)kcall(KAOS_SYS_THREAD_EXIT, 1);
	}
}

uint64_t map(kaos_handle_t domain, kaos_handle_t memory, uint64_t pages, uint32_t prot)
{
	return kcall(KAOS_SYS_VM_MAP, domain, memory, 0, pages, 0, prot).r1;
}

uint64_t pages_of(kaos_handle_t memory)
{
	kaos_cap_info i{};
	(void)kcall(KAOS_SYS_CAP_INFO, memory, reinterpret_cast<uint64_t>(&i));
	return i.aux0;
}

void server_main(uint64_t /*a0*/, uint64_t /*a1*/)
{
	g_init.serve();
}

bool word_in(kstd::StrView line, kstd::StrView word)
{
	for (size_t at = 0; at < line.size();) {
		const size_t space = line.find(' ', at);
		const size_t end = space == kstd::StrView::npos ? line.size() : space;
		if (line.substr(at, end - at) == word) {
			return true;
		}
		at = end + 1;
	}
	return false;
}

} // namespace

uint32_t authorities_of(uint32_t table)
{
	constexpr struct {
		uint32_t table, abi;
	} kWords[] = {
	    {servicetable::kLog, KAOS_AUTH_LOG},
	    {servicetable::kHardware, KAOS_AUTH_HARDWARE},
	    {servicetable::kMintExec, KAOS_AUTH_MINT_EXEC},
	    {servicetable::kRealtime, KAOS_AUTH_REALTIME},
	    // kFixedHigh has no bit until P2.budgets (D-124): today every domain may.
	};
	uint32_t all = 0;
	for (const auto& w : kWords) {
		all |= (table & w.table) != 0 ? w.abi : 0;
	}
	return all;
}

void Init::run(const kaos_start_info* start, const kaos_support_page* support)
{
	start_ = start;
	support_ = support;
	set_up();
	set_stack_guard(boot_id_[0] ^ boot_id_[1]);
	supervisor_.begin(table_, count_, safe_);
	make_server_thread(); // it asks the supervisor
	Line() << count_ << " services, " << (safe_ ? "safe" : "normal") << " profile";
	supervise();
}

void Init::set_up()
{
	kaos_sched_config c{};
	c.kind = KAOS_SCHED_FIXED;
	c.priority = kPriority;
	(void)kcall(KAOS_SYS_SCHED, KAOS_SCHED_OP_CONFIGURE, start_->sched,
	            reinterpret_cast<uint64_t>(&c));

	uint8_t seed[32]{};
	auto* const entropy =
	    reinterpret_cast<kaos_entropy_page*>(map(start_->domain, start_->entropy, 1, kReadWrite));
	if (entropy == nullptr) {
		end("no entropy page");
	}
	__builtin_memcpy(seed, entropy->seed, sizeof seed);
	for (uint8_t& b : entropy->seed) { // nobody else can compute what comes from it
		*const_cast<volatile uint8_t*>(&b) = 0;
	}
	(void)kcall(KAOS_SYS_VM_UNMAP, start_->domain, reinterpret_cast<uint64_t>(entropy), 1);

	const uint64_t pages = pages_of(start_->bootfs);
	uint64_t at = start_->bootfs_address;
	at = at != 0 ? at : map(start_->domain, start_->bootfs, pages, KAOS_PROT_READ);
	if (at == 0 || !images_.open(start_->bootfs,
	                             {reinterpret_cast<const uint8_t*>(at), pages * kPage}, support_)) {
		end("the boot image is damaged");
	}
	loader::Image runtime_loader;
	loader::ErrorDetail detail;
	if (const uint32_t e = images_.load("system/runtime_loader", 0, runtime_loader, detail);
	    e != 0) {
		end("system/runtime_loader: ", loader::error_text(e));
	}
	launcher_.open(support_, start_->domain, runtime_loader, seed);
	uint8_t key[32];
	startup_key(seed, RandomUse::Entropy, key);
	ChaCha20 random;
	random.seed(key);
	boot_id_[0] = random.word();
	boot_id_[1] = random.word();

	read_command_line();
	open_reset();

	const auto file = images_.files().find(kTable);
	servicetable::Error error{0, "it is not in the boot image"};
	bool good = file.has_value() && images_.files().digest_ok(*file);
	if (good) {
		const bootfs::Bytes text = images_.files().data(*file);
		good = parse({reinterpret_cast<const char*>(text.data()), text.size()},
		             servicetable::Origin::Boot, table_, count_, error);
	}
	if (!good) {
		Line() << kTable << ", line " << error.line << ": " << error.text;
		end("there is no service table");
	}
	boot_count_ = count_;
	loader_ = find("loader");
	syslog_ = find("syslog_daemon");
	vfs_ = find("vfs");
	debug_ = find("debug_server");
	registrar_ = find("registrar");

	endpoint_ = kcall(KAOS_SYS_ENDPOINT_CREATE, kQueue).r1;
	wait_set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	posted_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	if (endpoint_ == 0 || wait_set_ == 0 || posted_ == 0 ||
	    kcall(KAOS_SYS_WAITSET_WATCH, wait_set_, posted_, 1, cookie(kPosted, 0)).status !=
	        KAOS_OK) {
		end("not enough memory");
	}
	for (uint32_t i = 0; i < count_; i++) {
		services_[i].kept = table_[i].endpoint == servicetable::Endpoint::Keep;
		if (services_[i].kept && !new_endpoint(i)) {
			end("not enough memory");
		}
	}
}

void Init::read_command_line()
{
	const uint64_t pages = start_->devicetree != 0 ? pages_of(start_->devicetree) : 0;
	const uint64_t at =
	    pages != 0 ? map(start_->domain, start_->devicetree, pages, KAOS_PROT_READ) : 0;
	fdt::Blob blob;
	uint32_t chosen = 0;
	fdt::Prop args;
	if (at != 0 && fdt::Blob::open({reinterpret_cast<const uint8_t*>(at), pages * kPage}, blob) ==
	                   fdt::Error::Ok) {
		if (blob.by_path("/chosen", chosen) == fdt::Error::Ok &&
		    blob.prop(chosen, "bootargs", args) == fdt::Error::Ok && args.len != 0) {
			const kstd::StrView line{reinterpret_cast<const char*>(args.data), args.len - 1};
			safe_ = word_in(line, "kaos.safe=1");
			panic_reset_ = word_in(line, "kaos.panic.reset=1");
#ifndef KAOS_INIT_FLAW_OFF_WORD
			off_is_reset_ = word_in(line, "kaos.off=reset");
#endif
		}
	}
	if (at != 0) {
		(void)kcall(KAOS_SYS_VM_UNMAP, start_->domain, at, pages);
	}
}

// §4.8: a Trap of its own, so that no other server is needed to turn the machine off.
void Init::open_reset()
{
	const kaos_handle_t root = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_ROOT).r1;
	trap_ = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP, root,
	              1u << KAOS_TRAP_FN_PROBE | 1u << KAOS_TRAP_FN_SYSTEM_RESET |
	                  1u << KAOS_TRAP_FN_SYSTEM_OFF)
	            .r1;
	const auto offered = [&](uint32_t function) {
#ifdef KAOS_INIT_FLAW_NO_PROBE
		return true;
#endif
		const kaos_sysret r =
		    kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP_CALL, trap_, KAOS_TRAP_FN_PROBE, function);
		return r.status == KAOS_OK && r.r1 == 1;
	};
	can_reset_ = offered(KAOS_TRAP_FN_SYSTEM_RESET);
	can_turn_off_ = offered(KAOS_TRAP_FN_SYSTEM_OFF);
}

uint32_t Init::find(const char* name) const
{
	for (uint32_t i = 0; i < count_; i++) {
		if (table_[i].name == name) {
			return i;
		}
	}
	return kNone;
}

void Init::make_server_thread()
{
	const kaos_handle_t page = kcall(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_EAGER).r1;
	server_words_ = map(start_->domain, page, 1, kReadWrite);
	kaos_thread_args a{};
	a.sched = start_->sched;
	a.pc = reinterpret_cast<uint64_t>(server_main);
	a.sp = reinterpret_cast<uint64_t>(g_server_stack) + sizeof g_server_stack;
	a.msg_memory = page;
	__builtin_memcpy(a.name, "init.server", 12);
	const kaos_sysret t =
	    kcall(KAOS_SYS_THREAD_CREATE, start_->domain, reinterpret_cast<uint64_t>(&a));
	if (server_words_ == 0 || t.status != KAOS_OK ||
	    kcall(KAOS_SYS_THREAD_START, t.r1).status != KAOS_OK) {
		end("no server thread");
	}
	Kernel::close(page);
	Kernel::close(t.r1);
}

void Init::supervise()
{
	for (;;) {
		for (uint32_t i = 0; i < count_; i++) {
			// Before what comes first: a service is made before it is ready.
			const uint32_t start =
			    __atomic_exchange_n(&services_[i].ready_start, 0, __ATOMIC_ACQ_REL);
			look_at_starts(i);
			if (start != 0 && start == supervisor_.starts(i)) {
				supervisor_.ready(i);
				if (i == registrar_) {
					raise_start(); // the one before it may have left some
				}
			}
		}
		begin_extension();
		end_extension();
		if (const uint32_t s = __atomic_exchange_n(&shutdown_, 0, __ATOMIC_ACQ_REL);
		    s != 0 && supervisor_.phase() != Phase::Down && supervisor_.phase() != Phase::Over) {
			const bool off = s - 1 != KAOS_INIT_REBOOT;
			reset_ = !off || off_is_reset_;
			Line() << (!reset_ ? "the system turns off"
			           : off   ? "the system restarts: kaos.off=reset"
			                   : "the system restarts");
			supervisor_.shutdown(reset_);
		}
		supervisor_.run();
		for (uint32_t i = 0; i < count_; i++) { // §4.4
			Service& s = services_[i];
#ifndef KAOS_INIT_FLAW_NO_STAND_IN
			const bool want = s.kept && !supervisor_.running(i);
#else
			const bool want = false;
#endif
			if (want != s.stand_in) {
				s.stand_in = want;
				(void)kcall(KAOS_SYS_WAITSET_WATCH, wait_set_, s.endpoint,
				            want ? KAOS_WS_READABLE : 0, cookie(kStandIn, i));
			}
		}
		const uint64_t until = supervisor_.deadline();
		kaos_wait_event events[8];
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, wait_set_, reinterpret_cast<uint64_t>(events), 8,
			      until == kNever ? 0 : (until > 1 ? until : 2));
		for (uint64_t n = 0; r.status == KAOS_OK && n < r.r1; n++) {
			const auto i = static_cast<uint32_t>(events[n].cookie);
			switch (events[n].cookie >> 32) {
			case kPosted:
				(void)kcall(KAOS_SYS_SIGNAL_WAIT, posted_, 1, 1); // takes it
				break;
			case kEnded:
				ended(i);
				break;
			case kStandIn:
				if (!supervisor_.running(i)) {
					stand_in(i);
				}
				break;
			default:
				break;
			}
		}
	}
}

// ---- The Supervisor's Host ---------------------------------------------------------------------

bool Init::new_endpoint(uint32_t i)
{
	Service& s = services_[i];
	s.endpoint = kcall(KAOS_SYS_ENDPOINT_CREATE, s.kept ? kKeptQueue : 0).r1;
	return s.endpoint != 0;
}

kaos_handle_t Init::mint(kaos_handle_t endpoint, uint64_t value)
{
	return endpoint != 0 ? kcall(KAOS_SYS_BADGE_MINT, endpoint, value).r1 : 0;
}
kaos_handle_t Init::mint_own(uint32_t kind, uint64_t holder)
{
	return mint(endpoint_, KAOS_BADGE_INIT | uint64_t{kind} << KAOS_BADGE_INIT_KIND_SHIFT | holder);
}

// ---- §4.5: services that the registrar launches ----

bool Init::renew(uint32_t i)
{
	Service& s = services_[i];
	service::close(s.control);
	s.control = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	bool good = s.control != 0;
	if (table_[i].endpoint == servicetable::Endpoint::New) {
		service::close(s.endpoint);
		good = new_endpoint(i) && good;
	}
	return good;
}

void Init::raise_start()
{
	bool some = false;
	{
		const Hold hold(lock_);
		for (uint32_t i = boot_count_; i < count_; i++) {
			some = some || services_[i].queued != 0;
		}
	}
	if (some && registrar_ != kNone && services_[registrar_].control != 0) {
		raise(registrar_, KAOS_CONTROL_START);
	}
}

void Init::look_at_starts(uint32_t i)
{
	Service& s = services_[i];
	const uint32_t start = supervisor_.starts(i);
	const auto told = [&](uint32_t& word) {
		const uint32_t n = __atomic_exchange_n(&word, 0, __ATOMIC_ACQ_REL);
		return n != 0 && n == start;
	};
	if (told(s.told_taken)) {
		supervisor_.taken(i);
	}
	if (told(s.told_made)) {
		watch_team(i);
		supervisor_.created(i);
	}
	if (told(s.told_no)) {
		supervisor_.start_failed(i);
	}
}

void Init::watch_team(uint32_t i)
{
	if (kcall(KAOS_SYS_WAITSET_WATCH, wait_set_, services_[i].team.domain, KAOS_WS_ENDED,
	          cookie(kEnded, i))
	        .status != KAOS_OK) {
		Line() << table_[i].name << ": its end cannot be watched";
	}
}

bool Init::give_up(uint32_t i)
{
	Service& s = services_[i];
	{
		const Hold hold(lock_);
		s.queued = s.taken = 0;
		if (s.team.domain == 0) {
			return false;
		}
	}
	if (__atomic_exchange_n(&s.told_made, 0, __ATOMIC_ACQ_REL) != 0) {
		watch_team(i);
	}
	return true;
}

void Init::clear_slot(uint32_t i)
{
	table_[i] = {};
	table_[i].origin = servicetable::Origin::Volume;
	service::close(services_[i].endpoint);
	service::close(services_[i].control);
}

void Init::unmap(Text& text)
{
	if (text.at != 0) {
		(void)kcall(KAOS_SYS_VM_UNMAP, start_->domain, text.at, text.pages);
	}
	text = {};
}

void Init::forget_volume()
{
	const Hold hold(lock_);
	for (uint32_t i = boot_count_; i < count_; i++) {
		clear_slot(i);
	}
	unmap(text_);
	unmap(next_text_);
	extending_ = Extending::No;
}

void Init::begin_extension()
{
	{
		const Hold hold(lock_);
		if (extending_ != Extending::Asked || supervisor_.phase() != Phase::Running) {
			return;
		}
		extending_ = Extending::Retiring; // next_ is this thread's from here on
	}
	extension_.plan(table_, boot_count_, next_, next_count_);
	for (uint32_t i = boot_count_; i < count_; i++) {
		if (table_[i].name.size() != 0 && !extension_.stays(table_, i, next_)) {
			supervisor_.retire(i);
		}
	}
}

void Init::end_extension()
{
	const Hold hold(lock_);
	if (extending_ != Extending::Retiring || supervisor_.phase() != Phase::Running) {
		return;
	}
	uint64_t stay = 0;
	for (uint32_t i = boot_count_; i < count_; i++) {
		if (table_[i].name.size() != 0 && extension_.stays(table_, i, next_)) {
			stay |= uint64_t{1} << i;
		} else if (table_[i].name.size() != 0 && supervisor_.state(i) != State::Done) {
			return; // its end comes
		}
	}
	for (uint32_t i = boot_count_; i < count_; i++) {
		if ((stay >> i & 1) == 0) {
			clear_slot(i);
		}
	}
	const uint32_t before = count_;
	count_ = boot_count_;
	for (uint32_t j = boot_count_; j < next_count_; j++) {
		const uint32_t i = extension_.slot(j);
		table_[i] = next_[j]; // of one that stays, the same words in the new text
		count_ = i >= count_ ? i + 1 : count_;
	}
	for (uint32_t i = count_; i < before; i++) {
		table_[i].origin = servicetable::Origin::Volume;
	}
	unmap(text_);
	text_ = next_text_;
	next_text_ = {};
	extending_ = Extending::No;
	supervisor_.extended(count_);
	Line() << next_count_ - boot_count_ << " services of the volume";
}

// What one launch needs for as long as it takes: strings, and handles to close after it.
struct Init::Launch {
	static constexpr uint32_t kGrantsMax = 4 + kServicesMax + servicetable::kGrantCount;

	explicit Launch(uint32_t service) : who(KAOS_BADGE_INIT | service) {}
	~Launch()
	{
		for (uint32_t i = 0; i < handle_count; i++) {
			service::close(handles[i]);
		}
	}
	Launch(const Launch&) = delete;
	Launch& operator=(const Launch&) = delete;

	const char* string(kstd::StrView a, kstd::StrView b = {})
	{
		const char* const s = text.data() + text.size();
		text << a << b;
		text.put(0);
		return s;
	}
	kaos_handle_t own(kaos_handle_t h) // closed at the end; 0 is an error
	{
		bad = bad || h == 0;
		if (h != 0) {
			handles[handle_count++] = h;
		}
		return h;
	}
	void grant(const char* name, kaos_handle_t h, uint32_t rights, uint8_t kind)
	{
		grants[grant_count++] = {name, h, rights, kind};
	}

	uint64_t who;
	service::TextOf<8192> text;
	kaos_handle_t handles[kServicesMax + 16]{};
	launch::Grant grants[kGrantsMax];
	const char* argv[servicetable::kArgsMax + 1]{};
	uint32_t handle_count = 0, grant_count = 0;
	bool bad = false;
};

bool Init::start(uint32_t i)
{
	const Entry& e = table_[i];
	Service& s = services_[i];
	Launch l(i);
	launch::Request r;

	if (e.origin == servicetable::Origin::Volume) {
		{
			const Hold hold(lock_);
			if (!renew(i)) {
				return false;
			}
			s.queued = supervisor_.starts(i);
		}
		raise_start();
		return true;
	}
	{ // Nobody looks this service up until it is ready, but the server thread reads the others.
		const Hold hold(lock_);
		l.bad = !renew(i);
		const auto badge = [&](uint32_t service) {
			return l.own(mint(services_[service].endpoint, l.who));
		};
		l.grant("init", l.own(mint_own(KAOS_BADGE_INIT_SERVICE, i)), kPass, KAOS_KIND_BADGE);
		l.grant("control", s.control, KAOS_RIGHT_WAIT, KAOS_KIND_SIGNAL);
		if (s.endpoint != 0) {
			l.grant("service", s.endpoint,
			        uint32_t{KAOS_RIGHT_REPLY} | KAOS_RIGHT_MANAGE | KAOS_RIGHT_GRANT,
			        KAOS_KIND_ENDPOINT);
		}
		// §4.3: the fixed slots, and a name of its own for every other one.
		r.loader = {needs(i, loader_) ? badge(loader_) : l.own(mint_own(KAOS_BADGE_INIT_LOADER, i)),
		            true};
		const bool reports =
		    e.faults == servicetable::Faults::DebugServer && debug_ != kNone && debug_ != i;
		r.debug = {reports ? badge(debug_) : l.own(mint_own(KAOS_BADGE_INIT_FAULTS, i)), true};
		for (uint32_t n = 0; n < count_; n++) {
			if (!needs(i, n) || services_[n].endpoint == 0 || n == loader_) {
				continue;
			}
			if (n == syslog_) {
				r.syslog = {badge(n), true};
			} else if (n == vfs_) {
				r.vfs = {badge(n), true};
			} else if (n == registrar_) {
				r.lookup = badge(n); // slot 1 is for a messenger: the service asks there for one
			} else {
				l.grant(l.string("service:", table_[n].name), badge(n), kPass, KAOS_KIND_BADGE);
			}
		}
	}
	const struct {
		uint32_t bit;
		kaos_handle_t handle;
		uint32_t rights;
		uint8_t kind;
	} system[] = {
	    {servicetable::kLogRing, start_->log_ring, kRead, KAOS_KIND_MEMORY},
	    {servicetable::kBootfs, start_->bootfs, kRead | KAOS_RIGHT_MAP_EXEC, KAOS_KIND_MEMORY},
	    {servicetable::kDevicetree, start_->devicetree, kRead, KAOS_KIND_MEMORY},
	    {servicetable::kPlatformReport, start_->platform_report, kRead, KAOS_KIND_MEMORY},
	    {servicetable::kPressure, start_->pressure, KAOS_RIGHT_WAIT, KAOS_KIND_SIGNAL},
	};
	for (const auto& g : system) {
		if ((e.grants & g.bit) != 0 && g.handle != 0) {
			l.grant(servicetable::grant_name(static_cast<uint32_t>(__builtin_ctz(g.bit))), g.handle,
			        g.rights, g.kind);
		}
	}
	if ((e.grants & servicetable::kDomainFactory) != 0) { // the same badge says who it is
		l.grant("domain-factory", l.grants[0].handle, kPass, KAOS_KIND_BADGE);
	}

	r.path = l.string("/", e.image);
	r.signature = l.string(e.signature);
	r.name = l.string(e.name);
	l.argv[0] = r.path;
	for (uint32_t n = 0; n < e.arg_count; n++) {
		l.argv[n + 1] = l.string(e.args[n]);
	}
	r.argv = l.argv;
	r.argc = 1 + uint32_t{e.arg_count};
	r.flags = uint32_t{KAOS_STARTUP_SERVICE} | KAOS_STARTUP_BOOT;
	r.authorities = authorities_of(e.authority);
	r.sched = l.own(kcall(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_TIMESHARE, kFirstPriority).r1);
	r.boot_image = start_->bootfs;
	r.grants = l.grants;
	r.grant_count = l.grant_count;

	loader::Image image;
	loader::ErrorDetail detail;
	if (const uint32_t error = images_.load(e.image, 0, image, detail); error != 0) {
		Line() << e.name << ": " << e.image << ": " << loader::error_text(error);
		return false;
	}
	launch::Prepared exe;
	exe.take(image);
	const Caller me{reinterpret_cast<uint64_t*>(start_->msg_page), support_};
	launch::Team team;
	const uint64_t status =
	    l.bad || l.text.full() ? uint64_t{KAOS_NO_MEMORY} : launcher_.start(r, me, exe, team);
	const Hold hold(lock_);
#ifdef KAOS_INIT_FLAW_KEEP
	const bool dies = true;
#else
	const bool dies = e.endpoint == servicetable::Endpoint::New;
#endif
	if (dies && s.endpoint != 0) { // it must die with the server
		(void)kcall(KAOS_SYS_CAP_ATTENUATE, s.endpoint,
		            uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_GRANT);
	}
	if (status != KAOS_OK) {
		Line() << e.name << ": the launch failed, status " << status;
		return false;
	}
	s.team = team;
	if (kcall(KAOS_SYS_WAITSET_WATCH, wait_set_, team.domain, KAOS_WS_ENDED, cookie(kEnded, i))
	        .status != KAOS_OK) {
		Line() << e.name << ": its end cannot be watched";
		Kernel::kill(team.domain, kKilled);
		close_team(i);
		return false;
	}
	return true;
}

// Its number is not of a use any more: the lock is held.
void Init::close_team(uint32_t i)
{
	launch::Launcher::close(services_[i].team);
	services_[i].team = {};
}

void Init::ended(uint32_t i)
{
	Service& s = services_[i];
	kaos_domain_info d{};
	if (s.team.domain == 0 || !Kernel::info(s.team.domain, d) || d.state != KAOS_DOMAIN_DEAD) {
		return;
	}
	launch::Failure why;
	if (s.team.status != 0 && launcher_.read_failure(s.team, why)) { // else the registrar has it
		Line line;
		line << table_[i].name << ": it did not start: ";
		line.escaped(why.text);
	}
	(void)kcall(KAOS_SYS_WAITSET_WATCH, wait_set_, s.team.domain, 0, 0);
	{
		const Hold hold(lock_);
		close_team(i);
	}
	supervisor_.ended(i, d.exit_code);
}

void Init::raise(uint32_t i, uint32_t bits)
{
	if ((bits & KAOS_CONTROL_STOP) != 0 && supervisor_.phase() == Phase::Down &&
	    table_[i].name == "device_manager" && !(reset_ ? can_reset_ : can_turn_off_)) {
		bits |= reset_ ? KAOS_CONTROL_RESET : KAOS_CONTROL_POWER_OFF;
	}
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, services_[i].control, bits);
}

void Init::kill(uint32_t i)
{
	Kernel::kill(services_[i].team.domain, kKilled);
}

bool Init::cleared()
{
	const Hold hold(lock_);
	return factory_.kill_all();
}

void Init::note(uint32_t i, Note note, uint64_t value)
{
	Line line;
	line << table_[i].name;
	switch (note) {
	case Note::Ready:
		line << " is ready after " << value << " ms";
		return;
	case Note::Ended:
		line << " ended";
		if (value > KAOS_EXIT_SIGNALED && value < KAOS_EXIT_SIGNALED + 64) {
			line << " by signal " << uint64_t{value - KAOS_EXIT_SIGNALED};
		} else if (value == KAOS_EXIT_FAULT) { // the kernel's own word: nobody answered for it
			line << " by a fault";
		} else {
			line << " with code " << static_cast<int64_t>(value);
		}
		return;
	case Note::NotStarted:
		line << " was not started";
		return;
	case Note::Late:
		line << " was not ready after " << value << " s: killed";
		return;
	case Note::StopLate:
		line << " did not stop in time: killed";
		return;
	case Note::BackOff:
		line << " starts again in " << value << " s";
		return;
	case Note::SafeProfile:
		line << " failed three times: the safe profile begins";
		return;
	case Note::Cannot:
		line << " failed three times in the safe profile";
		return;
	}
}

void Init::over(Over how, uint32_t i)
{
	if (how == Over::CannotStart) {
		Line() << "KaOS cannot start: " << table_[i].name << ": it ended with code "
		       << supervisor_.last_code(i);
	}
	const bool reset = how == Over::Reset || (how == Over::CannotStart && panic_reset_);
	if (reset && can_reset_) {
		(void)kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP_CALL, trap_, KAOS_TRAP_FN_SYSTEM_RESET,
		            KAOS_RESET_COLD);
	} else if (how == Over::PowerOff && can_turn_off_) {
		(void)kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_TRAP_CALL, trap_, KAOS_TRAP_FN_SYSTEM_OFF);
	}
	if (how != Over::CannotStart) {
		Line() << "It is now safe to turn off the machine.";
	}
}

void init_main(const kaos_start_info* start, const kaos_support_page* support)
{
	g_init.run(start, support);
}

} // namespace kaos::init
