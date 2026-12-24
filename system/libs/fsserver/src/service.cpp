// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "internal.hpp"

#include <kaos/abi/rights.h>
#include <kaos/fsserver/service.hpp>

namespace kaos::fsserver {

using service::Ask;
using service::kcall;

namespace {

constexpr size_t kPage = 4096;
constexpr uint32_t kAsksInARow = 16, kRounds = 4;
constexpr uint64_t kAgain = uint64_t{1} << 63; // of the signal: there is more in a ring

// Calls whose word 4 is a place.
constexpr bool has_text(uint64_t tag)
{
	switch (tag) {
	case KAOS_FS_WALK:
	case KAOS_FS_SYMLINK:
	case KAOS_FS_LINK:
	case KAOS_FS_RENAME_CALL:
	case KAOS_FS_REMOVE:
	case KAOS_FS_EXPORT_CALL:
	case KAOS_FS_ATTR_INFO:
	case KAOS_FS_ATTR_READ:
	case KAOS_FS_ATTR_WRITE:
	case KAOS_FS_ATTR_REMOVE:
	case KAOS_FS_ATTR_RENAME:
	case KAOS_FS_INDEX_CREATE:
	case KAOS_FS_INDEX_REMOVE:
	case KAOS_FS_QUERY_CALL:
		return true;
	default:
		return false;
	}
}
constexpr uint64_t bell_bit(uint64_t session, uint32_t pair)
{
	return uint64_t{1} << ((session * KAOS_FS_PAIRS + pair) % 63);
}

} // namespace

Service::Service(Core& core, Volume& volume, kaos_handle_t endpoint, const Caller& me)
    : core_(core), volume_(volume), me_(me), endpoint_(endpoint),
      signal_(kcall(KAOS_SYS_SIGNAL_CREATE).r1)
{
	kaos_cap_info i{};
	if (kcall(KAOS_SYS_CAP_INFO, endpoint, reinterpret_cast<uint64_t>(&i)).status == KAOS_OK) {
		koid_ = i.koid;
	}
	// The tokens of queries are this server's alone, and new with each start (LLD-06.5 §3.2).
	core_.set_secret(service::self().startup.header().random);
}

Service::~Service()
{
	for (auto& [at, r] : rings_) {
		for (Pair& p : r->pairs) {
			end(p);
		}
	}
	for (auto& [at, n] : notes_) {
		end(*n);
	}
	service::close(signal_);
	service::close(own_set_);
}

bool Service::watch(kaos_handle_t set, uint64_t cookie)
{
	cookie_ = cookie;
	return signal_ != 0 && koid_ != 0 &&
	       kcall(KAOS_SYS_WAITSET_WATCH, set, endpoint_, KAOS_WS_READABLE, cookie).status ==
	           KAOS_OK &&
	       kcall(KAOS_SYS_WAITSET_WATCH, set, signal_, ~uint64_t{0}, cookie + 1).status == KAOS_OK;
}

kaos_handle_t Service::mint(uint64_t value) const
{
	return kcall(KAOS_SYS_BADGE_MINT, endpoint_, value).r1;
}

void Service::run()
{
	own_set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	if (own_set_ == 0 || !watch(own_set_, 1)) {
		return;
	}
	while (!over_) {
		if (more_) {
			receive();
		}
		const uint64_t next = tend();
		kaos_wait_event e[4]{};
		const kaos_sysret r = kcall(KAOS_SYS_WAITSET_WAIT, own_set_, reinterpret_cast<uint64_t>(e),
		                            4, more_ ? 1 : next);
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1 && !over_; i++) {
			fired(e[i].cookie);
		}
	}
}

void Service::fired(uint64_t cookie)
{
	if (cookie == cookie_) {
		receive();
	} else if (cookie == cookie_ + 1) {
		const kaos_sysret r = kaos_syscall(KAOS_SYS_SIGNAL_WAIT, signal_, ~uint64_t{0}, 1, 0, 0, 0);
		if (r.status == KAOS_OK) {
			bells();
		}
	}
	(void)tend(); // what the calls and requests had to tell
}

void Service::receive()
{
	const Caller& me = me_;
	more_ = true;
	for (uint32_t i = 0; i < kAsksInARow && !over_; i++) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint_, 1, 0, 0, 0);
		if (r.status != KAOS_OK) {
			more_ = r.status == KAOS_NO_MEMORY;
			return;
		}
		Ask ask(me.words, r, KAOS_FS_BAD_REQUEST);
		if (ask.kernel) {
			(void)ask.take_token();
			if (ask.tag == KAOS_KMSG_BADGE_GONE) {
				drop(ask.badge);
			}
			continue;
		}
		serve(ask);
	}
	retry_locks();
}

Answer Service::ask_core(const Request& r)
{
	for (;;) {
		Answer a = core_.call(r);
		if (!a.miss) {
			return a;
		}
		volume_.pump();
	}
}

void Service::serve(Ask& ask)
{
	if (other != nullptr && other(other_self, ask)) {
		return;
	}
	if (ask.tag == KAOS_FS_RINGS) {
		return rings(ask);
	}
	if (ask.tag == KAOS_FS_NOTICES) {
		return notices(ask);
	}
	core_.tick(service::now(*me_.support));
	const uint32_t words = ask.count - ask.caps;
	uint64_t copy[8]{};
	for (uint32_t i = 0; i < words && i < 8; i++) {
		copy[i] = ask.words[i];
	}
	Request r{
	    .badge = ask.badge, .tag = ask.tag, .words = {copy, words < 8 ? words : 8}, .text = {}};
	const Pair* zero = nullptr;
	if (const auto it = rings_.find(ask.badge & 0xFFFF);
	    it != rings_.end() && it->second->badge == ask.badge && it->second->pairs[0].in) {
		zero = &it->second->pairs[0];
	}
	if (has_text(ask.tag) && words > 4) {
		// The text is copied once, and the copy is what is checked (§3.2).
		const uint64_t place = copy[4], length = place & 0xFFFFFFFF,
		               offset = place >> 32 & 0x7FFFFFFF;
		r.words = {copy, 4};
		if ((place & KAOS_FS_PLACE_IN_AREA) != 0) {
			if (zero == nullptr || offset > zero->client_bytes ||
			    length > zero->client_bytes - offset || length > KAOS_FS_AREA_MAX) {
				return ask.answer(KAOS_FS_BAD_REQUEST);
			}
			text_.assign(zero->from().begin() + ptrdiff_t(offset),
			             zero->from().begin() + ptrdiff_t(offset + length));
		} else {
			if (length > KAOS_FS_INLINE || 5 + (length + 7) / 8 > words) {
				return ask.answer(KAOS_FS_BAD_REQUEST);
			}
			const auto* bytes = reinterpret_cast<const uint8_t*>(&ask.words[5]);
			text_.assign(bytes, bytes + length);
		}
		r.text = text_;
	}
	if (ask.caps != 0) {
		kaos_cap_info i{};
		if (kcall(KAOS_SYS_CAP_INFO, ask.got[0], reinterpret_cast<uint64_t>(&i)).status ==
		        KAOS_OK &&
		    i.kind == KAOS_KIND_BADGE) {
			r.own_badge = i.aux0 == koid_; // a stranger's badge may have any value
			r.given = i.aux1;
		}
	}
	Answer a = ask_core(r);
	if (a.wait) {
		waiting_.push_back(
		    {.token = ask.take_token(), .badge = ask.badge, .words = {copy[0], copy[1]}});
		return;
	}
	// Where what is too long for the reply may go: WALK's text, QUERY_NEXT's records.
	send(ask, a, zero,
	     ask.tag == KAOS_FS_WALK         ? copy[3]
	     : ask.tag == KAOS_FS_QUERY_NEXT ? copy[1]
	                                     : 0);
}

// The answer into the receiving thread's words. What does not fit beside them goes to the place
// that the client named in the server's area, and without one the answer is LIMIT.
void Service::send(Ask& ask, Answer& a, const Pair* zero, uint64_t place)
{
	const size_t room = (KAOS_FS_INLINE + 40) - size_t{a.count} * 8 - (a.mint != 0 ? 8 : 0);
	size_t inline_bytes = a.bytes.size();
	if (a.bytes.size() > room) {
		// A WALK's node info stays in the reply; its text moves.
		const size_t keep = a.tag == KAOS_FS_DONE && ask.tag == KAOS_FS_WALK &&
		                            low(a.words[0]) == KAOS_FS_WALKED_DONE
		                        ? sizeof(kaos_node_info)
		                        : 0;
		const uint64_t offset = place >> 32 & 0x7FFFFFFF, length = place & 0xFFFFFFFF;
		const size_t rest = a.bytes.size() - keep;
		if (zero == nullptr || (place & KAOS_FS_PLACE_IN_AREA) == 0 ||
		    offset > zero->server_bytes || length > zero->server_bytes - offset || rest > length) {
			if (a.mint != 0) {
				core_.badge_gone(a.mint);
			}
			return ask.answer(KAOS_FS_LIMIT);
		}
		std::memcpy(zero->to().data() + offset, a.bytes.data() + keep, rest);
		inline_bytes = keep;
		// It is in the area.
		a.words[1] |=
		    ask.tag == KAOS_FS_WALK || ask.tag == KAOS_FS_QUERY_NEXT ? uint64_t{1} << 63 : 0;
	}
	for (uint32_t i = 0; i < a.count; i++) {
		ask.words[i] = a.words[i];
	}
	const uint32_t more = uint32_t((inline_bytes + 7) / 8);
	if (more != 0) {
		ask.words[a.count + more - 1] = 0;
		std::memcpy(&ask.words[a.count], a.bytes.data(), inline_bytes);
	}
	if (a.give != 0) { // MAP's memory
		return ask.give(a.tag, a.give, a.count + more);
	}
	if (a.mint == 0) {
		return ask.answer(a.tag, a.count + more);
	}
	const kaos_handle_t badge = mint(a.mint);
	if (badge == 0) {
		core_.badge_gone(a.mint);
		return ask.answer(KAOS_FS_NO_MEMORY);
	}
	ask.give(a.tag, badge, a.count + more); // if it does not arrive, BADGE_GONE comes
}

// A lock was let go: those that wait ask again, the oldest first.
void Service::retry_locks()
{
	while (seen_unlocks_ != core_.unlocks() && !waiting_.empty()) {
		seen_unlocks_ = core_.unlocks();
		for (size_t i = 0; i < waiting_.size();) {
			const Waiting w = waiting_[i];
			const Answer a =
			    core_.call({.badge = w.badge, .tag = KAOS_FS_LOCK, .words = w.words, .text = {}});
			if (a.wait) {
				i++;
				continue;
			}
			waiting_.erase(waiting_.begin() + ptrdiff_t(i));
			me_.words[0] = a.words[0];
			const kaos_sysret r = kcall(KAOS_SYS_IPC_REPLY, w.token, a.tag, kaos_meta(a.count, 0));
			if (r.status != KAOS_OK && a.tag == KAOS_FS_DONE) {
				// The client is gone: the lock is not its (§4.9).
				const uint64_t undo[2] = {w.words[0] & 0xFFFFFFFF, 0};
				(void)core_.call(
				    {.badge = w.badge, .tag = KAOS_FS_LOCK, .words = undo, .text = {}});
			}
		}
	}
	seen_unlocks_ = core_.unlocks();
}

// ---- Rings ----

// RINGS: 0: version; 1: pair; 2: depth; 3: the client's area; 4: the server's area, bytes. The
// client's region and a ringer. The answer: 0: depth; 1, 2: the areas; the server's region and
// a ringer.
void Service::rings(Ask& ask)
{
	const uint64_t pair = ask.words[1], depth = ask.words[2];
	const uint64_t client = ask.words[3], server = ask.words[4];
	const auto area_ok = [](uint64_t bytes) {
		return bytes >= kPage && bytes <= KAOS_FS_AREA_MAX && (bytes & (bytes - 1)) == 0;
	};
	if (ask.count != 7 || ask.caps != 2 || pair >= KAOS_FS_PAIRS || depth < 16 || depth > 256 ||
	    (depth & (depth - 1)) != 0 || !area_ok(client) || !area_ok(server)) {
		return ask.answer(KAOS_FS_BAD_REQUEST);
	}
	if (ask.words[0] != KAOS_FS_VERSION) {
		return ask.answer(KAOS_FS_UNSUPPORTED);
	}
	// Only a session has rings: PROBE on its badge says whether it is one.
	const uint64_t probe[1] = {0};
	if ((ask.badge & kSessionBadge) == 0 ||
	    core_.call({.badge = ask.badge, .tag = KAOS_FS_CLOSE, .words = probe, .text = {}}).tag !=
	        KAOS_FS_DONE) {
		return ask.answer(KAOS_FS_NOT_ALLOWED);
	}
	std::unique_ptr<Rings>& mine = rings_[ask.badge & 0xFFFF];
	if (mine == nullptr || mine->badge != ask.badge) {
		mine = std::make_unique<Rings>(); // the place had another session before
		mine->badge = ask.badge;
	}
	Pair& p = mine->pairs[pair];
	end(p); // again after PEER_GONE, or with other sizes
	const uint64_t requests = kaos_fs_ring_bytes(sizeof(kaos_fs_request), depth),
	               completions = kaos_fs_ring_bytes(sizeof(kaos_fs_completion), depth);
	if (!p.theirs.take(ask.got[0], requests + kPage + client, KAOS_PROT_READ)) {
		return ask.answer(KAOS_FS_BAD_REQUEST); // not sealed, not there, or another size (K.51)
	}
	const kaos_sysret bell = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal_,
	                               bell_bit(ask.badge & 0xFFFF, uint32_t(pair)));
	p.bell = bell.r1;
	kaos_handle_t ringer = bell.r2, view = 0;
	bool good = bell.status == KAOS_OK && p.mine.make(completions + kPage + server) &&
	            Out::format(p.mine.at, completions, sizeof(kaos_fs_completion), depth,
	                        KAOS_FS_RING_COMPLETIONS) &&
	            In::format(p.mine.at + completions, kPage) && p.mine.seal();
	if (good) {
		view = service::copy_for(p.mine.memory, false);
		good = view != 0;
	}
	if (good) {
		p.out = Out::attach(p.mine.at, completions, p.theirs.at + requests, kPage,
		                    sizeof(kaos_fs_completion), KAOS_FS_RING_COMPLETIONS);
		p.in = In::attach(p.mine.at + completions, kPage, p.theirs.at, requests,
		                  sizeof(kaos_fs_request), KAOS_FS_RING_REQUESTS);
	}
	const bool attached = p.in && p.out && p.in->slot_count() == depth;
	if (!good || !attached) {
		service::close(ringer);
		service::close(view);
		end(p);
		return ask.answer(good ? KAOS_FS_BAD_REQUEST : KAOS_FS_NO_MEMORY);
	}
	p.ringer = ask.got[1];
	ask.got[1] = 0;
	p.depth = uint32_t(depth);
	p.client_area = requests + kPage;
	p.client_bytes = client;
	p.server_area = completions + kPage;
	p.server_bytes = server;
	ask.words[0] = depth;
	ask.words[1] = client;
	ask.words[2] = server;
	ask.give(KAOS_FS_DONE, view, 3);
	ask.also(ringer);
	(void)drain(ask.badge, p); // sets the threshold
}

// NOTICES: 0: version; 1: slots. The client's page and a ringer. The answer: the server's region
// (LLD-06.6 §3.1). A session that has a ring gets a new one, and its watches are no more.
void Service::notices(Ask& ask)
{
	const uint64_t slots = ask.words[1];
	if (ask.count != 4 || ask.caps != 2 || slots < 16 || slots > KAOS_FS_NOTICE_SLOTS ||
	    (slots & (slots - 1)) != 0) {
		return ask.answer(KAOS_FS_BAD_REQUEST);
	}
	if (ask.words[0] != KAOS_FS_NOTICE_VERSION) {
		return ask.answer(KAOS_FS_UNSUPPORTED);
	}
	const uint64_t probe[1] = {0};
	if ((ask.badge & kSessionBadge) == 0 ||
	    core_.call({.badge = ask.badge, .tag = KAOS_FS_CLOSE, .words = probe, .text = {}}).tag !=
	        KAOS_FS_DONE) {
		return ask.answer(KAOS_FS_NOT_ALLOWED);
	}
	std::unique_ptr<Notes>& mine = notes_[ask.badge & 0xFFFF];
	if (mine != nullptr) {
		core_.notices_close(mine->badge);
		end(*mine);
	}
	mine = std::make_unique<Notes>();
	Notes& n = *mine;
	n.badge = ask.badge;
	const size_t bytes = (NoticeRing::bytes(slots) + kPage - 1) & ~(kPage - 1);
	if (!n.theirs.take(ask.got[0], kPage, KAOS_PROT_READ)) {
		notes_.erase(ask.badge & 0xFFFF);
		return ask.answer(KAOS_FS_BAD_REQUEST);
	}
	kaos_handle_t view = 0;
	bool good = n.mine.make(bytes) &&
	            core_.notices_open(ask.badge, n.mine.at, bytes, n.theirs.at, kPage, slots) &&
	            n.mine.seal();
	if (good) {
		view = service::copy_for(n.mine.memory, false);
		good = view != 0;
	}
	if (!good) {
		core_.notices_close(ask.badge);
		end(n);
		notes_.erase(ask.badge & 0xFFFF);
		return ask.answer(KAOS_FS_NO_MEMORY);
	}
	n.ringer = ask.got[1];
	ask.got[1] = 0;
	ask.words[0] = slots;
	ask.give(KAOS_FS_DONE, view, 1);
}

void Service::end(Notes& n)
{
	n.mine.drop();
	n.theirs.drop();
	service::close(n.ringer);
	n = {};
}

uint64_t Service::tend()
{
	core_.tick(service::now(*me_.support));
	for (const uint64_t badge : core_.take_bells()) {
		if (const auto it = notes_.find(badge & 0xFFFF);
		    it != notes_.end() && it->second->badge == badge) {
			(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, it->second->ringer);
		}
	}
	return core_.next_tick();
}

void Service::end(Pair& p)
{
	p.in.reset();
	p.out.reset();
	p.mine.drop();
	p.theirs.drop();
	service::close(p.bell);
	service::close(p.ringer);
	p = {};
}

void Service::drop(uint64_t badge)
{
	if ((badge & kSessionBadge) != 0) {
		if (const auto it = rings_.find(badge & 0xFFFF);
		    it != rings_.end() && it->second->badge == badge) {
			for (Pair& p : it->second->pairs) {
				end(p);
			}
			rings_.erase(it);
		}
		std::erase_if(waiting_, [badge](const Waiting& w) { return w.badge == badge; });
		if (const auto it = notes_.find(badge & 0xFFFF);
		    it != notes_.end() && it->second->badge == badge) {
			core_.notices_close(badge); // before its memory goes
			end(*it->second);
			notes_.erase(it);
		}
	}
	core_.badge_gone(badge);
}

// Takes what is there and answers it. False: there is more already, and nothing will ring.
bool Service::drain(uint64_t badge, Pair& p)
{
	In& in = ring::there(p.in);
	Out& out = ring::there(p.out);
	const uint64_t ready = in.ready(), room = out.space();
	uint64_t took = 0;
	// A request is taken only if its completion has a place.
	while (took < ready && p.filled < room) {
		kaos_fs_request q{};
#if defined(KAOS_FS_FLAW_SLOT_TWICE)
		in.get(took, &q); // the control: looked at, and then read again for the work
		kaos_fs_request again{};
		for (int spin = 0; spin < 2000; spin++) {
			ring::UserWorld::fence(ring::Order::seq_cst);
		}
		in.get(took++, &again);
		if (std::memcmp(&q, &again, sizeof q) != 0) {
			__builtin_trap(); // what was checked is not what is done
		}
#else
		in.get(took++, &q); // once
#endif
		Done d;
		do {
			d = core_.ring(badge, q, p.from(), p.to());
			if (d.miss) {
				volume_.pump();
			}
		} while (d.miss);
		out.put(p.filled++, &d.completion);
	}
	if (took != 0) {
		p.must_ring = in.release(took) || p.must_ring;
	}
	if (p.filled != 0) {
		p.must_ring = out.publish(p.filled) || p.must_ring;
		p.filled = 0;
	}
	if (p.must_ring) {
		(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, p.ringer);
		p.must_ring = false;
	}
	return (out.space() != 0 ? in.prepare_wait(1) : out.prepare_wait(1)) == ring::Wait::sleep;
}

// A bell rang, or there was more than one round took: every pair is looked at. A session has few,
// and a look costs two loads.
void Service::bells()
{
	bool more = true;
	for (uint32_t round = 0; more && round < kRounds; round++) {
		more = false;
		for (auto& [at, r] : rings_) {
			for (Pair& p : r->pairs) {
				if (!p.in) {
					continue;
				}
				more = !drain(r->badge, p) || more;
				if (ring::there(p.in).broken() || ring::there(p.out).broken()) {
					end(p); // for good; its other pairs and its fids live on (§4.8)
				}
			}
		}
	}
	if (more) {
		(void)kcall(KAOS_SYS_SIGNAL_RAISE, signal_, kAgain);
	}
	retry_locks();
}

} // namespace kaos::fsserver
