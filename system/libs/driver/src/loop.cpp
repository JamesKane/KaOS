// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/driver/loop.hpp>

namespace kaos::driver {

using service::kcall;

Loop::Loop() : set_(kcall(KAOS_SYS_WAITSET_CREATE).r1)
{
}

Status Loop::add(Kind kind, kaos_handle_t source, uint64_t bits, Source*& out)
{
	for (Source& s : sources_) {
		if (s.kind != Kind::None) {
			continue;
		}
		const kaos_sysret r = kcall(KAOS_SYS_WAITSET_WATCH, set_, source, bits,
		                            static_cast<uint64_t>(&s - sources_) + 1);
		if (r.status != KAOS_OK) {
			return status_of(r.status);
		}
		s.kind = kind;
		s.handle = source;
		s.bits = bits;
		s.more = false;
		out = &s;
		return Status::Ok;
	}
	return Status::Limit;
}
Status Loop::on(const SysLine& line, Call<uint64_t, bool&> f)
{
	Source* s = nullptr;
	const Status r = add(Kind::Line, line.handle(), KAOS_WS_FIRED, s);
	if (s != nullptr) {
		s->line = f;
	}
	return r;
}
Status Loop::on_endpoint(kaos_handle_t endpoint, Call<service::Ask&> f)
{
	Source* s = nullptr;
	const Status r = add(Kind::Endpoint, endpoint, KAOS_WS_READABLE, s);
	if (s != nullptr) {
		s->ask = f;
		s->more = true; // what came before
	}
	return r;
}
Status Loop::on_signal(kaos_handle_t signal, uint64_t bits, Call<uint64_t> f)
{
	Source* s = nullptr;
	const Status r = add(Kind::Signal, signal, bits, s);
	if (s != nullptr) {
		s->call = f;
	}
	return r;
}
Status Loop::on_source(kaos_handle_t source, uint64_t bits, Call<uint64_t> f)
{
	Source* s = nullptr;
	const Status r = add(Kind::Source, source, bits, s);
	if (s != nullptr) {
		s->call = f;
	}
	return r;
}
void Loop::off(kaos_handle_t source)
{
	for (Source& s : sources_) {
		if (s.kind != Kind::None && s.handle == source) {
			(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, source, 0, 0);
			s.kind = Kind::None;
		}
	}
}
bool Loop::at(uint64_t deadline, Call<> f)
{
	for (Timer& t : timers_) {
		if (t.when == 0) {
			t.when = deadline != 0 ? deadline : 1;
			t.call = f;
			return true;
		}
	}
	return false;
}

// Those that are due; when the next one is, or 0.
uint64_t Loop::timers()
{
	const uint64_t now = SysPlatform::now();
	uint64_t next = 0;
	for (Timer& t : timers_) {
		if (t.when != 0 && t.when <= now && !over_) {
			t.when = 0;
			Call<> f = t.call; // it may ask for the next one
			f();
		}
	}
	for (const Timer& t : timers_) {
		next = t.when != 0 && (next == 0 || t.when < next) ? t.when : next;
	}
	return next;
}

void Loop::receive(Source& s)
{
	const Caller me = service::me();
	s.more = true;
	for (uint32_t i = 0; i < kAsksInARow && !over_; i++) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, s.handle, 1, 0, 0, 0);
		if (r.status != KAOS_OK) {
			// Without memory for the handles, what is there stays there, and nothing tells of it
			// again.
			s.more = r.status == KAOS_NO_MEMORY;
			starved_ = starved_ || s.more;
			return;
		}
		service::Ask ask(me.words, r, KAOS_DEV_UNSUPPORTED);
		if (ask.kernel) {
			(void)ask.take_token();
		}
		s.ask(ask);
	}
}

void Loop::handle(Source& s, const kaos_wait_event& e)
{
	switch (s.kind) {
	case Kind::Line: {
		bool cause = true;
		s.line(e.timestamp_ns, cause);
		s.idle = cause ? 0 : s.idle + 1;
		if (s.idle == kIdleMax) {
			slowed_++;
			SysLine(s.handle).moderate(1'000'000);
		}
		(void)kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_ACK, s.handle);
		return;
	}
	case Kind::Endpoint:
		return receive(s);
	case Kind::Signal: {
		const kaos_sysret r = kaos_syscall(KAOS_SYS_SIGNAL_WAIT, s.handle, s.bits, 1, 0, 0, 0);
		if (r.status == KAOS_OK) {
			s.call(r.r1);
		}
		return;
	}
	case Kind::Source:
		return s.call(e.bits);
	default:
		return;
	}
}

void Loop::run()
{
	while (!over_) {
		bool more = false;
		starved_ = false;
		for (Source& s : sources_) {
			if (s.kind == Kind::Endpoint && s.more && !over_) {
				receive(s);
				more = more || s.more;
			}
		}
		uint64_t next = timers();
		if (over_) {
			return;
		}
		if (starved_) {
			const uint64_t retry = SysPlatform::now() + kStarvedNs;
			next = next == 0 || retry < next ? retry : next;
		}
		kaos_wait_event e[8]{};
		const kaos_sysret r = kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 8,
		                            more && !starved_ ? 1 : next);
		for (uint64_t i = 0; r.status == KAOS_OK && i < r.r1 && !over_; i++) {
			handle(sources_[e[i].cookie - 1], e[i]);
		}
	}
}

} // namespace kaos::driver
