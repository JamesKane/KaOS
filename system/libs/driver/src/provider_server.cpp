// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/devices/block.h>
#include <kaos/driver/provider_server.hpp>

namespace kaos::driver {

namespace {

// The order in which the things of a feed go on; 0: nothing to turn on.
uint32_t group_of(const Item& i)
{
	switch (i.kind) {
	case KAOS_INPUT_REGULATOR:
		return 1;
	case KAOS_INPUT_GPIO:
		return (i.cells[2] & KAOS_GPIO_SUPPLY) != 0 ? 1 : 0;
	case KAOS_INPUT_DOMAIN:
		return 2;
	case KAOS_INPUT_PINS:
		return (i.cells[1] & KAOS_PINS_WITH_FEED) != 0 ? 3 : 0;
	case KAOS_INPUT_CLOCK:
		return 4;
	case KAOS_INPUT_RESET:
#ifdef KAOS_PROVIDER_FLAW_RESET_FIRST
		return 1;
#else
		return 5;
#endif
	default:
		return 0;
	}
}

Item item_of(uint64_t w0, uint64_t w1)
{
	return {.kind = static_cast<uint8_t>(w0 >> KAOS_ITEM_KIND_SHIFT),
	        .instance = static_cast<uint8_t>(w0 >> KAOS_ITEM_INSTANCE_SHIFT),
	        .count = static_cast<uint8_t>(w0 >> KAOS_ITEM_CELLS_SHIFT & 15),
	        .cells = {static_cast<uint32_t>(w0), static_cast<uint32_t>(w1),
	                  static_cast<uint32_t>(w1 >> 32)}};
}

} // namespace

uint32_t ProviderServer::users(const Item& i) const
{
	uint32_t n = 0;
	for (const Feed& f : feeds_) {
		for (uint32_t k = 0; f.serial != 0 && k < f.items; k++) {
			n += (f.on >> k & 1) != 0 && f.item[k].kind == i.kind && device_.same(f.item[k], i) ? 1
			                                                                                    : 0;
		}
	}
	return n;
}

ProviderServer::Feed* ProviderServer::find(uint64_t serial)
{
	for (Feed& f : feeds_) {
		if (f.serial == serial && serial != 0) {
			return &f;
		}
	}
	return nullptr;
}

Status ProviderServer::turn_on(Feed& f, uint32_t i)
{
	if ((f.on >> i & 1) != 0) {
		return Status::Ok;
	}
	const Status s = users(f.item[i]) == 0 ? device_.on(f.item[i]) : Status::Ok;
	f.on |= s == Status::Ok ? uint32_t{1} << i : 0;
	return s;
}
Status ProviderServer::turn_off(Feed& f, uint32_t i)
{
	if ((f.on >> i & 1) == 0) {
		return Status::Ok;
	}
#ifndef KAOS_PROVIDER_FLAW_FIRST_OFF
	if (users(f.item[i]) > 1) {
		f.on &= ~(uint32_t{1} << i);
		return Status::Ok;
	}
#endif
	const Status s = device_.off(f.item[i]);
	f.on &= s == Status::Ok ? ~(uint32_t{1} << i) : ~uint32_t{0};
	return s;
}

// §3.2, §4.2. Everything here may be said twice.
Answer ProviderServer::feed(Request& r)
{
	const uint64_t serial = r.words[0], flags = r.words[1];
	if (r.count < 2 || r.count % 2 != 0 || serial == 0 || r.count > 2 + 2 * KAOS_FEED_ITEMS) {
		return {Status::BadRequest, 0};
	}
	Feed* f = find(serial);
	if (f == nullptr) {
		for (Feed& free : feeds_) {
			if (free.serial == 0) {
				f = &free;
				*f = Feed{};
				f->serial = serial;
				break;
			}
		}
		if (f == nullptr) {
			return {Status::Limit, 0};
		}
	}
	const bool again = f->whole; // the same items, from the first message on
	uint32_t at = again ? 0 : f->items;
	for (uint32_t w = 2; w < r.count; w += 2, at++) {
		const Item i = item_of(r.words[w], r.words[w + 1]);
		if (again) {
			continue;
		}
		Status s = at == KAOS_FEED_ITEMS_MAX ? Status::Limit : device_.check(i);
		for (const Feed& o : feeds_) { // a line has one user
			for (uint32_t k = 0; s == Status::Ok && i.kind == KAOS_INPUT_GPIO && k < o.items; k++) {
				s = o.serial != 0 && &o != f && o.item[k].kind == i.kind &&
				            device_.same(o.item[k], i)
				        ? Status::Busy
				        : s;
			}
		}
		if (s != Status::Ok) {
			*f = Feed{};
			r.words[0] = at;
			return {s, 1};
		}
		f->item[at] = i;
		f->items = static_cast<uint8_t>(at + 1);
	}
	if ((flags & KAOS_FEED_MORE) != 0) {
		return {Status::Ok, 0};
	}
	f->whole = true;
	if ((flags & KAOS_FEED_ADOPT) != 0) {
		// The hardware's word is taken, and nothing is written.
		for (uint32_t i = 0; i < f->items; i++) {
			f->on |= group_of(f->item[i]) != 0 && device_.is_on(f->item[i]) ? uint32_t{1} << i : 0;
		}
		return {Status::Ok, 0};
	}
	for (uint32_t group = 1; group <= 5; group++) {
		bool first = true;
		for (uint32_t i = 0; i < f->items; i++) {
			if (group_of(f->item[i]) != group) {
				continue;
			}
			if (group == 5 && first) {
				device_.settle();
			}
			first = false;
			if (const Status s = turn_on(*f, i); s != Status::Ok) {
				r.words[0] = i;
				return {s, 1};
			}
		}
	}
	return {Status::Ok, 0};
}

Answer ProviderServer::from_peer(Feed& f, Request& r)
{
	const uint64_t n = r.count != 0 ? r.words[0] : ~uint64_t{0};
	if (n >= f.items || !f.whole) {
		return {Status::NotFound, 0};
	}
	const auto at = static_cast<uint32_t>(n);
	const Item& i = f.item[at];
	const auto word = [&](uint32_t w) { return w < r.count ? r.words[w] : 0; };
	const auto told = [&](Status s, uint64_t value) {
		r.words[0] = value;
		return Answer{s, 1};
	};
	const bool mine = (f.on >> at & 1) != 0;
	const auto only = [&] { return users(i) == (mine ? 1U : 0U); };
	switch (r.tag) {
	case KAOS_PROVIDER_RATE: {
		if (i.kind != KAOS_INPUT_CLOCK) {
			break;
		}
		if (word(2) != 0 && !mine) { // it leaves the clock on
			if (const Status s = turn_on(f, at); s != Status::Ok) {
				return {s, 0};
			}
		}
		const Expected<uint64_t> e = device_.rate(i, word(1), word(2), users(i) <= 1);
		return told(e.status, e.value);
	}
	case KAOS_PROVIDER_VOLTAGE: {
		if (i.kind != KAOS_INPUT_REGULATOR) {
			break;
		}
		const Expected<uint64_t> e = device_.voltage(i, word(1), word(2), only());
		return told(e.status, e.value);
	}
	case KAOS_PROVIDER_SWITCH:
		if (group_of(i) == 0 || i.kind == KAOS_INPUT_PINS || word(1) > 1) {
			break;
		}
		if (word(1) == 0 && i.kind == KAOS_INPUT_RESET && !only()) {
			return {Status::Busy, 0};
		}
		return {word(1) != 0 ? turn_on(f, at) : turn_off(f, at), 0};
	case KAOS_PROVIDER_PINS:
		if (i.kind != KAOS_INPUT_PINS) {
			break;
		}
		return {device_.pins(i), 0};
	case KAOS_PROVIDER_FIELD: {
		if (i.kind != KAOS_INPUT_FIELD || (word(1) != 0 && word(1) != 4)) {
			break;
		}
		const Expected<uint32_t> e =
		    device_.field(i, static_cast<uint32_t>(word(1)), static_cast<uint32_t>(word(2)),
			              static_cast<uint32_t>(word(3)));
		return told(e.status, e.value);
	}
	case KAOS_PROVIDER_UNLOCK:
		if (i.kind != KAOS_INPUT_FIELD) {
			break;
		}
		return {device_.unlock(i), 0};
	case KAOS_PROVIDER_GPIO: {
		if (i.kind != KAOS_INPUT_GPIO || word(1) > KAOS_GPIO_EVENTS) {
			break;
		}
		if (word(1) == KAOS_GPIO_EVENTS) {
			if (r.cap == 0) {
				break;
			}
			const Status s = device_.events(i, static_cast<uint32_t>(word(2)), r.cap);
			r.cap = s == Status::Ok ? 0 : r.cap;
			return {s, 0};
		}
		const Expected<uint32_t> e =
		    device_.gpio(i, static_cast<uint32_t>(word(1)), static_cast<uint32_t>(word(2)));
		return told(e.status, e.value);
	}
	case KAOS_PROVIDER_TRANSFER: {
		const uint64_t out = word(1), in = word(2);
		if (i.kind != KAOS_INPUT_I2C || out > 200 || in > kTransferMax ||
		    r.count < 3 + (out + 7) / 8) {
			break;
		}
		uint64_t bytes[kTransferMax / 8]{}, why = 0;
		const Status s = device_.transfer(i, r.words + 3, static_cast<uint32_t>(out), bytes,
		                                  static_cast<uint32_t>(in), why);
		if (s != Status::Ok) {
			return told(s, why);
		}
		for (uint32_t w = 0; w < (in + 7) / 8; w++) {
			r.words[w] = bytes[w];
		}
		return {s, static_cast<uint32_t>((in + 7) / 8)};
	}
	default:
		return {Status::Unsupported, 0};
	}
	return {Status::BadRequest, 0};
}

Answer ProviderServer::serve(bool manager, uint64_t serial, Request& r)
{
	if (manager) {
		switch (r.tag) {
		case KAOS_PROVIDER_FEED:
			return feed(r);
		case KAOS_PROVIDER_POWER:
			return {r.count == 1 ? device_.power(static_cast<uint32_t>(r.words[0]))
			                     : Status::BadRequest,
			        0};
		case KAOS_PROVIDER_TIME: {
			const Expected<uint64_t> e = r.count == 2 ? device_.time(r.words[0] != 0, r.words[1])
			                                          : Expected<uint64_t>{Status::BadRequest, 0};
			r.words[0] = e.value;
			return {e.status, 1};
		}
		default:
			return {Status::Unsupported, 0};
		}
	}
	Feed* const f = find(serial);
	return f != nullptr ? from_peer(*f, r) : Answer{Status::NotAllowed, 0};
}

} // namespace kaos::driver
