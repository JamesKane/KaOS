// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What `init` answers (LLD-03.2 §3.3, §4.4, §4.7): its own operations, the loader's protocol before
// the loader runs, the faults of the teams that files depend on, and for a server that is down.
#include "init.hpp"

#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/version.h>
#include <kaos/debugclient/protocol.h>
#include <kaos/logclient/protocol.h>

namespace kaos::init {

namespace {
constexpr uint32_t kServiceDomain = uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_INSPECT |
                                    KAOS_RIGHT_DEBUG | KAOS_RIGHT_KILL | KAOS_RIGHT_GRANT;
constexpr uint32_t kDrain = 64; // calls that the supervisor takes at a time for a server
} // namespace

// The words are the receiving thread's page: a request in, its answer out.
struct Init::Ask {
	Ask(uint64_t* page, const kaos_sysret& r)
	    : words(page), tag(r.r1), badge(r.r3), token(r.r4), count(kaos_meta_words(r.r2)),
	      caps(kaos_meta_recv_caps(r.r2)), kernel(kaos_meta_from_kernel(r.r2) != 0)
	{
		for (uint32_t i = 0; i < caps; i++) {
			got[i] = words[count - caps + i];
		}
	}
	~Ask()
	{
		if (token != 0) {
			(void)kcall(KAOS_SYS_IPC_REPLY, token, reply, kaos_meta(reply_words, reply_caps));
		}
		for (kaos_handle_t& h : mine) {
			service::close(h);
		}
		for (kaos_handle_t& h : got) {
			service::close(h);
		}
	}
	Ask(const Ask&) = delete;
	Ask& operator=(const Ask&) = delete;

	bool no_words() const { return count == 0; }
	void answer(uint32_t with, uint32_t n = 0)
	{
		reply = with;
		reply_words = n;
	}
	// A copy of `h` goes behind `n` words. `h` is closed then, if it is this request's own.
	void give(kaos_handle_t h, uint32_t n, bool own)
	{
		mine[0] = own ? h : 0;
		if (h == 0) {
			answer(KAOS_INIT_NO_MEMORY);
			return;
		}
		words[n] = h;
		reply = KAOS_INIT_DONE;
		reply_words = n + 1;
		reply_caps = 1;
	}
	// Bytes from word `at` on, after a length at `at - 1`, that reach to the message's end.
	bool string(uint32_t at, kstd::StrView& out) const
	{
		const uint64_t length = count >= at ? words[at - 1] : ~uint64_t{0};
		if (length > KAOS_INIT_STRING_MAX || at + (length + 7) / 8 != count - caps) {
			return false;
		}
		out = {reinterpret_cast<const char*>(&words[at]), length};
		return true;
	}

	uint64_t* words;
	uint64_t tag, badge, token;
	uint32_t count, caps;
	bool kernel;
	kaos_handle_t got[KAOS_META_CAPS_MASK]{};
	kaos_handle_t mine[3]{};
	uint64_t reply = KAOS_INIT_BAD_REQUEST;
	uint32_t reply_words = 0, reply_caps = 0;
};

void Init::serve()
{
	auto* const words = reinterpret_cast<uint64_t*>(server_words_);
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint_, 0, 0, 0, 0);
		if (r.status != KAOS_OK) {
			Kernel::kill(start_->domain, 2); // the endpoint is `init`'s own: it cannot be gone
			continue;
		}
		Ask ask(words, r);
		const auto kind = static_cast<uint32_t>(ask.badge >> KAOS_BADGE_INIT_KIND_SHIFT &
		                                        KAOS_BADGE_INIT_KIND_MASK);
		const uint64_t holder = ask.badge & KAOS_BADGE_INIT_HOLDER;
		if (ask.kernel && ask.tag != KAOS_KMSG_FAULT) { // BADGE_GONE: its records are swept
			ask.token = 0;
			continue;
		}
		switch (kind) {
		case KAOS_BADGE_INIT_SERVICE:
			operation(ask, static_cast<uint32_t>(holder));
			break;
		case KAOS_BADGE_INIT_LOADER:
			loader_request(ask);
			break;
		case KAOS_BADGE_INIT_FAULTS:
			faults_request(ask, static_cast<uint32_t>(holder));
			break;
		case KAOS_BADGE_INIT_FACTORY:
			if (ask.tag == KAOS_INIT_PROBE) {
				ask.words[0] = KAOS_INIT_VERSION;
				ask.answer(KAOS_INIT_DONE, 1);
			} else if (ask.tag == KAOS_INIT_CREATE_DOMAIN) {
				create_domain(ask, registrar_, holder);
			} else {
				ask.answer(KAOS_INIT_NOT_ALLOWED);
			}
			break;
		default:
			break;
		}
	}
}

void Init::operation(Ask& ask, uint32_t who)
{
	const bool registrar = who == registrar_;
	switch (ask.tag) {
	case KAOS_INIT_PROBE:
		ask.words[0] = KAOS_INIT_VERSION;
		ask.words[1] = supervisor_.safe() ? KAOS_INIT_PROFILE_SAFE : KAOS_INIT_PROFILE_NORMAL;
		ask.words[2] = boot_id_[0];
		ask.words[3] = boot_id_[1];
		return ask.answer(KAOS_INIT_DONE, 4);
	case KAOS_INIT_READY:
		__atomic_store_n(&services_[who].ready_start, supervisor_.starts(who), __ATOMIC_RELEASE);
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
		return ask.answer(KAOS_INIT_DONE);
	case KAOS_INIT_LOOKUP:
		return lookup(ask, who);
	case KAOS_INIT_CREATE_DOMAIN:
		return create_domain(ask, who, 0);
	case KAOS_INIT_CLAIM_DOMAIN:
		return claim_domain(ask, who);
	case KAOS_INIT_SHUTDOWN:
		if (!registrar) {
			return ask.answer(KAOS_INIT_NOT_ALLOWED);
		}
		if (ask.count != 1 || ask.words[0] > KAOS_INIT_REBOOT) {
			return ask.answer(KAOS_INIT_BAD_REQUEST);
		}
		__atomic_store_n(&shutdown_, 1 + static_cast<uint32_t>(ask.words[0]), __ATOMIC_RELEASE);
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
		return ask.answer(KAOS_INIT_DONE);
	case KAOS_INIT_SERVICE:
		return service_words(ask, false);
	case KAOS_INIT_SERVICE_DOMAIN:
		return who == debug_ ? service_words(ask, true) : ask.answer(KAOS_INIT_NOT_ALLOWED);
	case KAOS_INIT_LIST_DOMAINS:
		return registrar ? list_domains(ask, who) : ask.answer(KAOS_INIT_NOT_ALLOWED);
	case KAOS_INIT_FACTORY_BADGE:
		if (!registrar) {
			return ask.answer(KAOS_INIT_NOT_ALLOWED);
		}
		if (ask.count == 1 && ask.words[0] != 0 && ask.words[0] <= KAOS_BADGE_INIT_HOLDER) {
			ask.give(mint_own(KAOS_BADGE_INIT_FACTORY, ask.words[0]), 0, true);
		}
		return;
	case KAOS_INIT_EXTEND:
		return registrar ? extend(ask) : ask.answer(KAOS_INIT_NOT_ALLOWED);
	case KAOS_INIT_TAKE_START:
		return registrar ? take_start(ask) : ask.answer(KAOS_INIT_NOT_ALLOWED);
	case KAOS_INIT_START_FAILED:
		return registrar ? start_failed(ask) : ask.answer(KAOS_INIT_NOT_ALLOWED);
	default:
		return;
	}
}

void Init::lookup(Ask& ask, uint32_t who)
{
	kstd::StrView signature;
	if (!ask.string(1, signature)) {
		return ask.answer(KAOS_INIT_BAD_REQUEST);
	}
	const Hold hold(lock_); // a volume's table may take the place of another
	uint32_t i = 0;
	while (i < count_ && (table_[i].name.size() == 0 || !(table_[i].signature == signature))) {
		i++;
	}
	if (i == count_ || table_[i].endpoint == servicetable::Endpoint::None) {
		return ask.answer(KAOS_INIT_NOT_FOUND);
	}
	if (who != registrar_ && ((table_[who].needs | table_[who].uses) >> i & 1) == 0) {
		return ask.answer(KAOS_INIT_NOT_ALLOWED);
	}
	if (supervisor_.state(i) != State::Ready) {
		return ask.answer(KAOS_INIT_NOT_READY);
	}
	ask.words[0] = supervisor_.starts(i);
	const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, services_[i].endpoint, KAOS_BADGE_INIT | who);
	if (r.status == KAOS_REVOKED) { // it has ended, and the supervisor does not know yet
		return ask.answer(KAOS_INIT_NOT_READY);
	}
	ask.give(r.r1, 1, true);
}

void Init::create_domain(Ask& ask, uint32_t who, kaos_koid_t tool)
{
	if (tool == 0 && (table_[who].grants & servicetable::kDomainFactory) == 0) {
		return ask.answer(KAOS_INIT_NOT_ALLOWED);
	}
	if (ask.count != 7 || ask.words[1] > KAOS_CLASS_HELPER) {
		return ask.answer(KAOS_INIT_BAD_REQUEST);
	}
	if (ask.words[5] != 0) {
		return tool == 0 && who == registrar_ ? create_service(ask)
		                                      : ask.answer(KAOS_INIT_NOT_ALLOWED);
	}
	const uint64_t t = now();
	const Hold hold(lock_);
	if (!factory_.room(who == registrar_ && tool == 0, tool, t)) {
		return ask.answer(KAOS_INIT_NO_MEMORY);
	}
#ifdef KAOS_INIT_FLAW_AUTHORITIES
	const uint32_t may = ~0u;
#else
	const uint32_t may = tool != 0 ? 0 : authorities_of(table_[who].may_give);
#endif
	const kaos_sysret d = kcall(KAOS_SYS_DOMAIN_CREATE, static_cast<uint32_t>(ask.words[0]) & may);
	if (d.status != KAOS_OK) {
		return ask.answer(KAOS_INIT_NO_MEMORY);
	}
	Record r;
	r.koid = d.r2;
	r.domain = d.r1;
	r.since = t;
	r.tool = tool;
	r.maker = static_cast<uint8_t>(who);
	r.kind = tool != 0 ? uint8_t{KAOS_CLASS_TOOL} : static_cast<uint8_t>(ask.words[1]);
	(void)factory_.add(r);
	(void)kcall(KAOS_SYS_CAP_ATTENUATE, d.r1, kServiceDomain);
	ask.words[0] = d.r2;
	ask.give(d.r1, 1, false);
}

void Init::claim_domain(Ask& ask, uint32_t who)
{
	const Hold hold(lock_);
	const Record* const r = ask.count == 1 ? factory_.find(ask.words[0]) : nullptr;
	kaos_domain_info i{};
	if (r == nullptr || r->maker != who || r->tool != 0 || r->number != 0 ||
	    !Kernel::info(r->domain, i) || i.state == KAOS_DOMAIN_DEAD) {
		return ask.answer(ask.count == 1 ? KAOS_INIT_NOT_FOUND : KAOS_INIT_BAD_REQUEST);
	}
	ask.give(r->domain, 0, false);
}

void Init::list_domains(Ask& ask, uint32_t who)
{
	if (ask.count != 1) {
		return ask.answer(KAOS_INIT_BAD_REQUEST);
	}
	const uint64_t t = now();
	const Hold hold(lock_);
	uint32_t n = 0;
	for (kaos_koid_t k = ask.words[0]; n < KAOS_INIT_LIST_MAX; n++) {
		k = factory_.next(k, static_cast<uint8_t>(who), t);
		if (k == 0) {
			break;
		}
		ask.words[1 + n] = k;
	}
	ask.words[0] = n;
	ask.answer(KAOS_INIT_DONE, 1 + n);
}

void Init::service_words(Ask& ask, bool domain)
{
	if (ask.count != 1) {
		return ask.answer(KAOS_INIT_BAD_REQUEST);
	}
	const Hold hold(lock_);
	if (ask.words[0] >= count_ || table_[ask.words[0]].name.size() == 0) {
		return ask.answer(KAOS_INIT_NOT_FOUND);
	}
	const auto i = static_cast<uint32_t>(ask.words[0]);
	const kstd::StrView name = table_[i].name;
	uint64_t* w = ask.words;
	if (domain) {
		if (services_[i].team.domain == 0) {
			return ask.answer(KAOS_INIT_NOT_FOUND);
		}
	} else {
		*w++ = static_cast<uint64_t>(supervisor_.state(i));
		*w++ = static_cast<uint64_t>(table_[i].policy);
	}
	*w++ = services_[i].team.koid;
	if (!domain) {
		*w++ = supervisor_.starts(i);
		*w++ = static_cast<uint64_t>(supervisor_.last_code(i));
	}
	*w++ = name.size();
	const auto length = static_cast<uint32_t>((name.size() + 7) / 8);
	w[length - 1] = 0;
	__builtin_memcpy(w, name.data(), name.size());
	const auto n = static_cast<uint32_t>(w - ask.words) + length;
	if (!domain) {
		return ask.answer(KAOS_INIT_DONE, n);
	}
	ask.give(kcall(KAOS_SYS_CAP_COPY, services_[i].team.domain, kServiceDomain).r1, n, true);
}

// ---- §4.5: the volume's services ---------------------------------------------------------------

void Init::extend(Ask& ask)
{
	kaos_cap_info c{};
	if (ask.count != 2 || ask.caps != 1 ||
	    kcall(KAOS_SYS_CAP_INFO, ask.got[0], reinterpret_cast<uint64_t>(&c)).status != KAOS_OK ||
	    c.kind != KAOS_KIND_MEMORY || (c.aux1 & KAOS_MEM_SEALED) == 0 ||
	    ask.words[0] > servicetable::kTableMax || ask.words[0] > c.aux0 * KAOS_PAGE_SIZE) {
		return ask.answer(KAOS_INIT_BAD_REQUEST);
	}
	const Hold hold(lock_);
	if (extending_ != Extending::No) {
		return ask.answer(KAOS_INIT_NOT_READY); // the last one's services still end
	}
	Text text;
	text.pages = ask.words[0] / KAOS_PAGE_SIZE + 1;
	text.pages = text.pages < c.aux0 ? text.pages : c.aux0;
	text.at =
	    kcall(KAOS_SYS_VM_MAP, start_->domain, ask.got[0], 0, text.pages, 0, KAOS_PROT_READ).r1;
	if (text.at == 0) {
		return ask.answer(KAOS_INIT_NO_MEMORY);
	}
	for (uint32_t i = 0; i < boot_count_; i++) {
		next_[i] = table_[i];
	}
	next_count_ = boot_count_;
	servicetable::Error error;
	if (!parse({reinterpret_cast<const char*>(text.at), ask.words[0]}, servicetable::Origin::Volume,
	           next_, next_count_, error)) {
		Line() << "the volume's services, line " << error.line << ": " << error.text;
		unmap(text);
		return ask.answer(KAOS_INIT_BAD_TABLE);
	}
	next_text_ = text;
	extending_ = Extending::Asked;
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
	ask.answer(KAOS_INIT_DONE);
}

void Init::take_start(Ask& ask)
{
	const Hold hold(lock_);
	uint32_t i = kNone, more = 0;
	for (uint32_t n = boot_count_; n < count_; n++) {
		if (services_[n].queued != 0) {
			more = i != kNone ? 1 : 0;
			i = i == kNone ? n : i;
		}
	}
	if (i == kNone) {
		return ask.answer(KAOS_INIT_NOT_FOUND);
	}
	Service& s = services_[i];
	uint32_t n = 0;
	if (s.endpoint != 0) {
		ask.mine[n++] = kcall(KAOS_SYS_CAP_COPY, s.endpoint,
		                      uint32_t{KAOS_RIGHT_REPLY} | KAOS_RIGHT_MANAGE | KAOS_RIGHT_GRANT)
		                    .r1;
	}
	ask.mine[n++] =
	    kcall(KAOS_SYS_CAP_COPY, s.control, uint32_t{KAOS_RIGHT_WAIT} | KAOS_RIGHT_GRANT).r1;
	ask.mine[n++] = mint_own(KAOS_BADGE_INIT_SERVICE, i);
	for (uint32_t k = 0; k < n; k++) {
		if (ask.mine[k] == 0) {
			return ask.answer(KAOS_INIT_NO_MEMORY); // it stays in the queue
		}
		ask.words[4 + k] = ask.mine[k];
	}
	if (s.endpoint != 0) { // it must die with the server
		(void)kcall(KAOS_SYS_CAP_ATTENUATE, s.endpoint,
		            uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_GRANT);
	}
	ask.words[0] = i;
	ask.words[1] = s.queued;
	ask.words[2] = more;
	ask.words[3] = supervisor_.plain(i) ? 1 : 0;
	s.taken = s.queued;
	s.queued = 0;
	__atomic_store_n(&s.told_taken, s.taken, __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
	ask.reply = KAOS_INIT_DONE;
	ask.reply_words = 4 + n;
	ask.reply_caps = n;
}

// Only for the start that is in the registrar's hands: a slow launch starts no service twice.
void Init::create_service(Ask& ask)
{
	const uint64_t i = ask.words[5] - 1;
	const Hold hold(lock_);
#ifdef KAOS_INIT_FLAW_ANY_ATTEMPT
	const bool now = i < count_ && services_[i].team.domain == 0;
#else
	const bool now = i < count_ && services_[i].taken != 0 && services_[i].taken == ask.words[6];
#endif
	if (!now) {
		return ask.answer(KAOS_INIT_NOT_FOUND);
	}
	Service& s = services_[i];
	const uint32_t may =
	    authorities_of(table_[registrar_].may_give) & authorities_of(table_[i].authority);
	const kaos_sysret d = kcall(KAOS_SYS_DOMAIN_CREATE, static_cast<uint32_t>(ask.words[0]) & may);
	if (d.status != KAOS_OK) {
		return ask.answer(KAOS_INIT_NO_MEMORY);
	}
	(void)kcall(KAOS_SYS_CAP_ATTENUATE, d.r1, kServiceDomain);
	s.team.domain = d.r1;
	s.team.koid = d.r2;
	s.taken = 0;
	__atomic_store_n(&s.told_made, static_cast<uint32_t>(ask.words[6]), __ATOMIC_RELEASE);
	(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
	ask.words[0] = d.r2;
	ask.give(d.r1, 1, false);
}

void Init::start_failed(Ask& ask)
{
	if (ask.count != 3) {
		return ask.answer(KAOS_INIT_BAD_REQUEST);
	}
	const uint64_t i = ask.words[0];
	const Hold hold(lock_);
	if (i < boot_count_ || i >= count_ || ask.words[2] != supervisor_.starts(uint32_t(i))) {
		return ask.answer(KAOS_INIT_NOT_FOUND);
	}
	Service& s = services_[i];
	Line() << table_[i].name << ": the launch failed, status " << ask.words[1];
	if (s.team.domain != 0) {
		Kernel::kill(s.team.domain, kKilled); // the supervisor sees it end
	} else if (s.taken != 0) {
		__atomic_store_n(&s.told_no, s.taken, __ATOMIC_RELEASE);
		s.taken = 0;
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, posted_, 1);
	}
	ask.answer(KAOS_INIT_DONE);
}

// LLD-03.3 §4.7: boot files alone. The session that the badge is ends with the team.
void Init::loader_request(Ask& ask)
{
	switch (ask.tag) {
	case KAOS_LOADER_PROBE:
		ask.words[0] = KAOS_LOADER_VERSION;
		return ask.answer(0, 1);
	case KAOS_LOADER_LOAD_BOOT: {
		uint64_t meta = 0;
		loader::Image image;
		const uint64_t tag = images_.serve(ask.words, kaos_meta(ask.count, 0), meta, image);
		(void)kcall(KAOS_SYS_IPC_REPLY, ask.token, tag, meta);
		ask.token = 0;
		return loader::BootImages::close(image);
	}
	case KAOS_LOADER_RELEASE:
		return ask.answer(0);
	case KAOS_LOADER_SESSION:
	case KAOS_LOADER_LOAD:
		return ask.answer(KAOS_LOADER_NO_RIGHTS);
	default:
		return ask.answer(KAOS_LOADER_BAD_REQUEST);
	}
}

// LLD-03.7 §3.1, §4.1: what `init` speaks of debug_server's protocol.
void Init::faults_request(Ask& ask, uint32_t number)
{
	if (ask.kernel) {
		const Hold hold(lock_);
		Record* const r = number >= kServicesMax ? factory_.numbered(number) : nullptr;
		answer_fault(ask.token, ask.words, number, r, r != nullptr ? r->koid : 0);
		ask.token = 0;
		return;
	}
	if (ask.tag == KAOS_DEBUG_PROBE) {
		ask.words[0] = KAOS_DEBUG_VERSION;
		return ask.answer(KAOS_REPLY_DONE, 1);
	}
	kaos_cap_info i{};
	if (ask.tag != KAOS_DEBUG_SESSION || ask.count != KAOS_DEBUG_SESSION_WORDS || ask.caps != 1 ||
	    kcall(KAOS_SYS_CAP_INFO, ask.got[0], reinterpret_cast<uint64_t>(&i)).status != KAOS_OK ||
	    i.kind != KAOS_KIND_DOMAIN || i.koid != ask.words[1]) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	const uint64_t t = now();
	const Hold hold(lock_);
	if (!factory_.room(true, 0, t)) {
		return ask.answer(KAOS_REPLY_LIMIT);
	}
	Record r;
	r.koid = i.koid;
	r.domain = ask.got[0];
	r.since = t;
	r.number = next_number_++;
	r.kind = KAOS_CLASS_HELPER;
	(void)factory_.add(r);
	ask.got[0] = 0; // the record's now
	ask.give(mint_own(KAOS_BADGE_INIT_FAULTS, r.number), 0, true);
}

// ---- §4.4: for a kept server that does not run ------------------------------------------------

void Init::stand_in(uint32_t i)
{
	auto* const words = reinterpret_cast<uint64_t*>(start_->msg_page);
	for (uint32_t n = 0; n < kDrain; n++) {
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_RECV, services_[i].endpoint, 1, 0, 0, 0);
		if (r.status != KAOS_OK) {
			return; // nothing is there
		}
		Ask ask(words, r);
		ask.answer(KAOS_REPLY_NOT_READY);
		if (ask.kernel && ask.tag != KAOS_KMSG_FAULT) {
			ask.token = 0;
		} else if (ask.kernel) {
			const Hold hold(lock_);
			const bool service = (ask.badge & KAOS_BADGE_INIT) != 0;
			const uint64_t koid = ask.badge & ~KAOS_BADGE_DEBUG_CLIENT;
			answer_fault(ask.token, ask.words,
			             service ? static_cast<uint32_t>(ask.badge & KAOS_BADGE_INIT_HOLDER)
			                     : kNone,
			             service ? nullptr : factory_.find(koid), service ? 0 : koid);
			ask.token = 0;
		} else if (ask.tag == 2 && (i == syslog_ || i == debug_)) { // SESSION is 2 at both
			stand_in_session(ask, i);
		}
	}
}

// As the server would check it (LLD-03.7 §3.1, §3.4), and with the same badge.
void Init::stand_in_session(Ask& ask, uint32_t i)
{
	static_assert(uint32_t{KAOS_LOG_SESSION} == KAOS_DEBUG_SESSION &&
	              uint32_t{KAOS_LOG_RECORD_ONLY} == KAOS_DEBUG_RECORD_ONLY);
	kaos_cap_info c{};
	if (ask.count < 3 || ask.caps != 1 ||
	    kcall(KAOS_SYS_CAP_INFO, ask.got[0], reinterpret_cast<uint64_t>(&c)).status != KAOS_OK ||
	    c.kind != KAOS_KIND_DOMAIN || c.koid != ask.words[1]) {
		return ask.answer(KAOS_REPLY_BAD_REQUEST);
	}
	if ((ask.words[0] & KAOS_LOG_RECORD_ONLY) != 0) {
		return ask.answer(KAOS_REPLY_DONE);
	}
	const bool client = i == debug_ && (ask.words[0] & KAOS_DEBUG_CLIENT) != 0;
	ask.give(mint(services_[i].endpoint, c.koid | (client ? KAOS_BADGE_DEBUG_CLIENT : 0)), 0, true);
}

} // namespace kaos::init
