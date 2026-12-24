// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/deviceclient/network.hpp>

namespace kaos::devices {

using ring::there;
using service::kcall;

namespace {

constexpr uint64_t kPage = 4096, kSignalCookie = 1, kBellCookie = 2;
constexpr uint64_t kFrames = 1, kLink = 2; // bits of the signal

uint32_t call(kaos_handle_t to, uint64_t tag, uint32_t words, uint32_t caps, kaos_sysret& r)
{
	r = kaos_syscall_short(KAOS_SYS_IPC_CALL, to, tag, kaos_meta(words, caps), 0, 0);
	return r.status == KAOS_OK                                     ? static_cast<uint32_t>(r.r1)
	       : r.status == KAOS_REVOKED || r.status == KAOS_CANCELED ? uint32_t{KAOS_DEV_NOT_READY}
	                                                               : uint32_t{KAOS_DEV_BAD_REQUEST};
}
// `words` of an answer, or IO_ERROR for one that is not of that kind.
uint32_t answered(uint32_t tag, const kaos_sysret& r, uint32_t words)
{
	return tag != KAOS_DEV_DONE || kaos_meta_words(r.r2) == words ? tag
	                                                              : uint32_t{KAOS_DEV_IO_ERROR};
}

} // namespace

void Network::close()
{
	end();
	service::close(badge_);
}

uint32_t Network::info(const Caller& me, kaos_net_info& out) const
{
	kaos_sysret r{};
	const uint32_t tag = answered(call(badge_, KAOS_DEV_INFO, 0, 0, r), r, 4 + sizeof out / 8);
	if (tag == KAOS_DEV_DONE) {
		__builtin_memcpy(&out, &me.words[4], sizeof out);
	}
	return tag;
}
uint32_t Network::link(const Caller& me, Link& out) const
{
	kaos_sysret r{};
	const uint32_t tag = answered(call(badge_, KAOS_NET_LINK, 0, 0, r), r, 3);
	if (tag == KAOS_DEV_DONE) {
		out = {.up = (me.words[0] & KAOS_NET_UP) != 0,
		       .flags = static_cast<uint32_t>(me.words[0]),
		       .speed = static_cast<uint32_t>(me.words[1]),
		       .changes = me.words[2]};
	}
	return tag;
}
uint32_t Network::counters(const Caller& me, kaos_net_counters& out) const
{
	kaos_sysret r{};
	const uint32_t tag = answered(call(badge_, KAOS_NET_COUNTERS, 0, 0, r), r, sizeof out / 8);
	if (tag == KAOS_DEV_DONE) {
		__builtin_memcpy(&out, me.words, sizeof out);
	}
	return tag;
}
uint32_t Network::filter(const Caller& me, uint32_t flags,
                         std::span<const uint64_t> addresses) const
{
	for (;;) {
		const size_t n =
		    addresses.size() < KAOS_NET_FILTER_WORDS ? addresses.size() : KAOS_NET_FILTER_WORDS;
		const bool more = n != addresses.size();
		me.words[0] = flags | (more ? uint32_t{KAOS_NET_FILTER_MORE} : 0U);
		me.words[1] = n;
		for (size_t i = 0; i < n; i++) {
			me.words[2 + i] = addresses[i];
		}
		kaos_sysret r{};
		const uint32_t tag = call(badge_, KAOS_NET_FILTER, static_cast<uint32_t>(2 + n), 0, r);
		if (tag != KAOS_DEV_DONE || !more) {
			return tag;
		}
		addresses = addresses.subspan(n);
	}
}
uint32_t Network::address(const Caller& me, uint64_t address) const
{
	me.words[0] = address;
	kaos_sysret r{};
	return call(badge_, KAOS_NET_ADDRESS, 1, 0, r);
}

void Network::end()
{
	send_.reset();
	free_.reset();
	sent_.reset();
	received_.reset();
	mine_.drop();
	theirs_.drop();
	pool_.drop();
	service::close(ringer_);
	service::close(bells_[0]);
	service::close(bells_[1]);
	service::close(set_);
	service::close(signal_);
	slots_ = buffers_ = offloads_ = 0;
	send_filled_ = free_filled_ = sending_ = given_ = unused_ = 0;
	broken_ = must_ring_ = gone_ = link_ = false;
}

uint32_t Network::open(const Caller& me, uint32_t offloads, uint32_t slots, uint32_t buffers)
{
	if (slots < KAOS_NET_SLOTS_MIN || slots > KAOS_NET_SLOTS_MAX || (slots & (slots - 1)) != 0) {
		return KAOS_DEV_BAD_REQUEST;
	}
	end();
	const uint64_t frames = kaos_net_frames_bytes(slots), done = kaos_net_done_bytes(slots),
	               size = kaos_net_region_bytes(slots);
	signal_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	kaos_handle_t ringers[2]{};
	bool good =
	    signal_ != 0 && set_ != 0 &&
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, kFrames | kLink, kSignalCookie).status ==
	        KAOS_OK;
	for (uint32_t i = 0; i < 2; i++) {
		const kaos_sysret bell =
		    kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal_, i == 0 ? kFrames : kLink);
		bells_[i] = bell.r1;
		ringers[i] = bell.r2;
		good = good && bell.status == KAOS_OK;
	}
	good = good &&
	       kcall(KAOS_SYS_WAITSET_WATCH, set_, bells_[0], KAOS_WS_PEER_GONE, kBellCookie).status ==
	           KAOS_OK &&
	       mine_.make(size) &&
	       Out::format(mine_.at, frames, sizeof(kaos_net_frame), slots, KAOS_NET_FRAMES) &&
	       Out::format(mine_.at + frames, done, sizeof(kaos_net_done), slots, KAOS_NET_DONE) &&
	       In::format(mine_.at + frames + done, kPage) &&
	       In::format(mine_.at + frames + done + kPage, kPage) && mine_.seal();
	kaos_handle_t view = good ? service::copy_for(mine_.memory, false) : 0;
	uint32_t tag = KAOS_DEV_NO_MEMORY;
	kaos_sysret r{};
	if (view != 0) {
		const uint64_t words[] = {KAOS_NET_VERSION, slots,     buffers, offloads, 0, view,
		                          ringers[0],       ringers[1]};
		__builtin_memcpy(me.words, words, sizeof words);
		tag = call(badge_, KAOS_NET_SESSION, 8, 3, r);
	}
	service::close(view);
	service::close(ringers[0]); // else the driver's end would not show
	service::close(ringers[1]);
	if (tag != KAOS_DEV_DONE) {
		end();
		return tag;
	}
	const uint64_t given = me.words[1], offers = me.words[2];
	const uint32_t words = kaos_meta_words(r.r2), caps = kaos_meta_recv_caps(r.r2);
	kaos_handle_t got[KAOS_META_CAPS_MASK]{};
	for (uint32_t i = 0; i < caps; i++) {
		got[i] = me.words[words - caps + i];
	}
	bool right =
	    words == 7 && caps == 3 && me.words[0] == slots && me.words[3] == size &&
	    given >= KAOS_NET_BUFFERS_MIN && given <= KAOS_NET_BUFFERS_MAX && given % 2 == 0 &&
	    (offers & ~uint64_t{offloads}) == 0 && theirs_.take(got[0], size, KAOS_PROT_READ) &&
	    pool_.take(got[2], given * KAOS_NET_BUFFER, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE);
	if (right) {
		const std::byte* const theirs = theirs_.at;
		send_ = Out::attach(mine_.at, frames, theirs + frames + done, kPage, sizeof(kaos_net_frame),
		                    KAOS_NET_FRAMES);
		free_ = Out::attach(mine_.at + frames, done, theirs + frames + done + kPage, kPage,
		                    sizeof(kaos_net_done), KAOS_NET_DONE);
		sent_ = In::attach(mine_.at + frames + done, kPage, theirs + frames, done,
		                   sizeof(kaos_net_done), KAOS_NET_DONE);
		received_ = In::attach(mine_.at + frames + done + kPage, kPage, theirs, frames,
		                       sizeof(kaos_net_frame), KAOS_NET_FRAMES);
		right = send_ && free_ && sent_ && received_ && sent_->slot_count() == slots &&
		        received_->slot_count() == slots;
		ringer_ = std::exchange(got[1], 0);
	}
	for (kaos_handle_t& h : got) {
		service::close(h);
	}
	if (!right) {
		end();
		return KAOS_DEV_IO_ERROR; // it does not hold to the protocol
	}
	slots_ = slots;
	buffers_ = static_cast<uint32_t>(given);
	offloads_ = static_cast<uint32_t>(offers);
	for (uint32_t i = 0; i < buffers_; i++) {
		driver_has_[i] = false;
		put(buffers_ - 1 - i);
	}
	return tag;
}

bool Network::take(uint32_t& buffer)
{
	if (unused_ == 0) {
		return false;
	}
	buffer = stack_[--unused_];
	return true;
}

// Never more on the way than a ring has slots, so that what comes back always has a place.
bool Network::send(const kaos_net_frame& f)
{
	if (!send_ || broken_ || f.buffer >= buffers_ || driver_has_[f.buffer] || sending_ == slots_ ||
	    there(send_).space() <= send_filled_) {
		return false;
	}
	driver_has_[f.buffer] = true;
	sending_++;
	there(send_).put(send_filled_++, &f);
	return true;
}
uint32_t Network::give(uint32_t n)
{
	uint32_t gave = 0;
	while (gave < n && free_ && !broken_ && unused_ != 0 && given_ < slots_ &&
	       there(free_).space() > free_filled_) {
		const kaos_net_done f{.buffer = stack_[--unused_], .status = 0};
		driver_has_[f.buffer] = true;
		given_++;
		there(free_).put(free_filled_++, &f);
		gave++;
	}
	return gave;
}
void Network::ring()
{
	if (send_filled_ != 0) {
		must_ring_ = there(send_).publish(send_filled_) || must_ring_;
		send_filled_ = 0;
	}
	if (free_filled_ != 0) {
		must_ring_ = there(free_).publish(free_filled_) || must_ring_;
		free_filled_ = 0;
	}
	if (must_ring_) {
		(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, ringer_);
		must_ring_ = false;
	}
}

bool Network::came(uint32_t buffer)
{
	if (buffer >= buffers_ || !driver_has_[buffer]) {
		broken_ = true;
		return false;
	}
	driver_has_[buffer] = false;
	return true;
}
bool Network::next_sent(kaos_net_done& out)
{
	if (!sent_ || broken_ || there(sent_).ready() == 0) {
		broken_ = broken_ || (sent_ && there(sent_).broken());
		return false;
	}
	there(sent_).get(0, &out);
	must_ring_ = there(sent_).release(1) || must_ring_;
	if (sending_ == 0 || !came(out.buffer)) {
		broken_ = true;
		return false;
	}
	sending_--;
	return true;
}
bool Network::next_received(kaos_net_frame& out)
{
	if (!received_ || broken_ || there(received_).ready() == 0) {
		broken_ = broken_ || (received_ && there(received_).broken());
		return false;
	}
	there(received_).get(0, &out);
	must_ring_ = there(received_).release(1) || must_ring_;
	if (given_ == 0 || uint32_t{out.offset} + out.length > KAOS_NET_BUFFER || !came(out.buffer)) {
		broken_ = true;
		return false;
	}
	given_--;
	return true;
}

bool Network::link_changed()
{
	return std::exchange(link_, false);
}

uint32_t Network::wait(uint64_t until, uint32_t sent)
{
	if (!received_) {
		return KAOS_DEV_NOT_READY;
	}
	ring();
	sent = sent < sending_ ? sent : sending_;
	for (;;) {
		if (broken_ || there(received_).broken() || there(sent_).broken() ||
		    there(send_).broken() || there(free_).broken()) {
			broken_ = true;
			return KAOS_DEV_NOT_READY;
		}
		const bool some = there(received_).prepare_wait(1) == ring::Wait::go,
		           back = sent != 0 && there(sent_).prepare_wait(sent) == ring::Wait::go;
		if (some || back || link_) {
			return KAOS_DEV_DONE;
		}
		if (gone_) { // and all that it had to say is read
			return KAOS_DEV_NOT_READY;
		}
		// The bell is taken before the wait, and the rings looked at after it.
		if (const kaos_sysret r = kcall(KAOS_SYS_SIGNAL_WAIT, signal_, kFrames | kLink, 1);
		    r.status == KAOS_OK) {
			link_ = link_ || (r.r1 & kLink) != 0;
			continue;
		}
		(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, kFrames | kLink, kSignalCookie);
		kaos_wait_event e[2]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 2, until);
		if (r.status != KAOS_OK) {
			return r.status == KAOS_TIMED_OUT ? uint32_t{KAOS_DEV_WOULD_BLOCK}
			                                  : uint32_t{KAOS_DEV_BAD_REQUEST};
		}
		for (uint64_t i = 0; i < r.r1; i++) {
			gone_ = gone_ || e[i].cookie == kBellCookie; // it is told once
		}
	}
}

} // namespace kaos::devices
