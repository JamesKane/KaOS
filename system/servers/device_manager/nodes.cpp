// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the main thread answers (LLD-05.1 §3.2 to §3.4, §4.8, §4.9).
#include "manager.hpp"

#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <string.h>

namespace kaos::devices {

namespace {

constexpr uint32_t kAll = ~uint32_t{0};

// §3.3: who may open what.
uint32_t classes_of(kstd::StrView service)
{
	constexpr struct {
		kstd::StrView name;
		uint32_t classes = 0;
	} kTable[] = {{"vfs", kAll},
	              {"net_server", 1 << KAOS_DEVICE_NETWORK},
	              {"input_server", 1 << KAOS_DEVICE_INPUT},
	              {"app_server", 1 << KAOS_DEVICE_DISPLAY},
	              {"media_server", 1 << KAOS_DEVICE_AUDIO}};
	for (const auto& t : kTable) {
		if (t.name == service) {
			return t.classes;
		}
	}
	return 0;
}
constexpr const char* kDirectories[KAOS_DEVICE_CLASSES] = {
    "",      "disk",    "net",  "ports/serial", "random", "input",
    "audio", "display", "gpio", "sensor",       "power"};

bool good_leaf(kstd::StrView s)
{
	for (const char c : s) {
		if ((c < 'a' || c > 'z') && (c < '0' || c > '9') && c != '-' && c != '_') {
			return false;
		}
	}
	return true;
}

} // namespace

void Manager::answer(Ask& ask)
{
	const Hold hold(lock_);
	if (ask.kernel) {
		if (ask.tag == KAOS_KMSG_BADGE_GONE) {
			if (Session* const s = sessions_.find(ask.badge); s != nullptr) {
				service::close(s->bell);
				sessions_.remove(s);
			}
		}
		(void)ask.take_token();
		return;
	}
	if (ask.tag == KAOS_DEVICES_PROBE) {
		ask.words[0] = KAOS_DEVICES_VERSION;
		return ask.answer(KAOS_DEV_DONE, 1);
	}
	if ((ask.badge & KAOS_BADGE_INIT) == 0 && ask.badge >> 56 == KAOS_DEVICES_BADGE_DRIVER) {
		const auto part = static_cast<uint32_t>(ask.badge >> 32 & 0xFFFF);
		if (part >= graph_.parts() ||
		    drivers_[part].start_number != static_cast<uint32_t>(ask.badge)) {
			return ask.answer(KAOS_DEV_GONE);
		}
		return from_driver(ask, part);
	}
	from_client(ask);
}

// ---- Drivers ----

void Manager::from_driver(Ask& ask, uint32_t part)
{
	switch (ask.tag) {
	case KAOS_DEVICES_ATTACHED:
		return attached(ask, part);
	case KAOS_DEVICES_FAILED:
		if (ask.count != 2 || ask.words[0] == 0 || ask.words[0] > KAOS_WHY_BAD_TREE) {
			return;
		}
		drivers_[part].why = static_cast<uint8_t>(ask.words[0]);
		drivers_[part].detail = static_cast<uint32_t>(ask.words[1]);
		return ask.answer(KAOS_DEV_DONE);
	case KAOS_DEVICES_PUBLISH:
		return publish(ask, part);
	case KAOS_DEVICES_WITHDRAW:
		return withdraw(ask, part);
	case KAOS_DEVICES_PEER:
		return peer(ask, part);
	default:
		return ask.answer(KAOS_DEV_UNSUPPORTED);
	}
}

void Manager::attached(Ask& ask, uint32_t part)
{
	Driver& d = drivers_[part];
	const State s = graph_.part(part).state;
	if (ask.caps != 1 || d.endpoint != 0 || (s != State::Starting && s != State::Stopping)) {
		return;
	}
	d.badge = kcall(KAOS_SYS_BADGE_MINT, ask.got[0], badge_of(KAOS_DEVICE_MANAGER, 1)).r1;
	if (d.badge == 0) { // no endpoint of its own, or no budget
		d.why = KAOS_WHY_NO_MEMORY;
		return ask.answer(KAOS_DEV_LIMIT);
	}
	d.endpoint = ask.got[0];
	ask.got[0] = 0;
	d.attach_by = 0;
	ask.answer(KAOS_DEV_DONE);
	if (s == State::Stopping) {
		return;
	}
	bool fed = false;
	for (uint32_t i = 0; i < graph_.parts(); i++) {
		const Part& p = graph_.part(i);
		for (uint32_t f = 0; f < p.feeds.size(); f++) {
			fed = fed || (p.providers[f] == part && (drivers_[i].fed >> f & 1) != 0);
		}
	}
	const Part& p = graph_.part(part);
	graph_.set(part, fed ? State::Adopting : State::Running);
	service::TextOf<64> t;
	t << "runs, start " << d.start_number;
	say(part, t.view());
	if (fed) {
		ask_for(part, Job::Adopt);
	} else if ((table_.driver(p.driver).provides & KAOS_PROVIDES_TIME) != 0 && !d.timed) {
		d.timed = true;
		ask_for(part, Job::Time);
	}
	changed(); // its nodes can be opened now
}

// §4.8: the manager makes the name.
void Manager::publish(Ask& ask, uint32_t part)
{
	const Part& p = graph_.part(part);
	const kaos_driver_record& driver = table_.driver(p.driver);
	uint32_t length[4]{}, sum = 0;
	for (uint32_t i = 0; i < 4 && ask.count >= 4; i++) {
		length[i] = static_cast<uint8_t>(ask.words[3] >> (8 * i));
		sum += length[i];
	}
	const uint64_t device_class = ask.words[0], index = ask.words[1] & 0xFF,
	               instance = ask.words[1] >> 8;
	if (ask.count != 4 + (sum + 7) / 8 || ask.caps != 0 || device_class == 0 ||
	    device_class >= KAOS_DEVICE_CLASSES || instance >= p.instances.size() ||
	    (ask.words[2] & ~uint64_t{KAOS_ACCESS_ALL}) != 0 || length[1] > KAOS_DEVICES_VENDOR_MAX ||
	    length[2] > KAOS_DEVICES_MODEL_MAX || length[3] > KAOS_DEVICES_SERIAL_MAX) {
		return;
	}
	if ((driver.classes >> device_class & 1) == 0) {
		return ask.answer(KAOS_DEV_NOT_ALLOWED);
	}
	const auto* const text = reinterpret_cast<const char*>(&ask.words[4]);
	const kstd::StrView leaf{text, length[0]};
	Node* place = nullptr;
	for (Node& n : nodes_) {
		if (n.id != 0 && n.part == part && n.index == index) {
			return ask.answer(KAOS_DEV_EXISTS);
		}
		place = place == nullptr && n.id == 0 ? &n : place;
	}
	if (place == nullptr) {
		return ask.answer(KAOS_DEV_LIMIT);
	}
#ifdef KAOS_DEVICES_FLAW_NAMES
	static constinit uint32_t s_number = 0;
	const uint32_t number = s_number++; // whoever comes first
#else
	const uint32_t number = p.instances[instance].number;
#endif
	service::TextOf<KAOS_DEVICES_NAME_MAX> name;
	name << kDirectories[device_class];
	if (device_class != KAOS_DEVICE_SERIAL) {
		name << "/" << table_.name(p.driver);
	}
	name << "/" << number;
	if (device_class == KAOS_DEVICE_BLOCK || !leaf.empty()) {
		name << "/" << (leaf.empty() ? kstd::StrView("raw") : leaf);
	}
	if (name.full() || !good_leaf(leaf)) {
		return;
	}
	*place = Node{.id = ++last_id_,
	              .part = part,
	              .access = static_cast<uint32_t>(ask.words[2]),
	              .device_class = static_cast<uint16_t>(device_class),
	              .index = static_cast<uint8_t>(index)};
	uint32_t used = static_cast<uint32_t>(name.size());
	place->length[0] = static_cast<uint8_t>(used);
	memcpy(place->text, name.data(), used);
	uint32_t from = length[0];
	for (uint32_t i = 1; i < 4; i++) { // the serial is cut first
		const uint32_t n = length[i] < sizeof place->text - used
		                       ? length[i]
		                       : static_cast<uint32_t>(sizeof place->text) - used;
		memcpy(place->text + used, text + from, n);
		place->length[i] = static_cast<uint8_t>(n);
		used += n;
		from += length[i];
	}
	ask.words[0] = place->id;
	ask.words[1] = number;
	ask.answer(KAOS_DEV_DONE, 2);
	changed();
}

void Manager::withdraw(Ask& ask, uint32_t part)
{
	if (ask.count != 1) {
		return;
	}
	for (Node& n : nodes_) {
		if (n.id != 0 && n.part == part && n.index == ask.words[0]) {
			n = {};
			ask.words[0] = drivers_[part].last_serial;
			ask.answer(KAOS_DEV_DONE, 1);
			return changed();
		}
	}
	ask.answer(KAOS_DEV_NOT_FOUND);
}

void Manager::peer(Ask& ask, uint32_t part)
{
	const Part& p = graph_.part(part);
	if (ask.count != 1 || ask.words[0] >= p.feeds.size()) {
		return;
	}
	const auto f = static_cast<uint32_t>(ask.words[0]);
	const uint32_t from = p.providers[f];
	const State s = graph_.part(from).state;
	if (s == State::Failed || s == State::Stuck) {
#ifndef KAOS_DEVICES_FLAW_GONE_NOT_READY
		return ask.answer(KAOS_DEV_GONE);
#endif
	}
	if (s != State::Running) {
		return ask.answer(KAOS_DEV_NOT_READY);
	}
	const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, drivers_[from].endpoint,
	                            badge_of(KAOS_DEVICE_PEER, p.first_feed + f + 1));
	if (r.status == KAOS_REVOKED) {
		return ask.answer(KAOS_DEV_NOT_READY);
	}
	if (r.status != KAOS_OK) {
		return ask.answer(KAOS_DEV_LIMIT);
	}
	ask.give(KAOS_DEV_DONE, r.r1, 0);
}

void Manager::drop_nodes(uint32_t part)
{
	bool any = false;
	for (Node& n : nodes_) {
		if (n.id != 0 && n.part == part) {
			n = {};
			any = true;
		}
	}
	if (any) {
		changed();
	}
}

void Manager::changed()
{
	generation_++;
	for (uint32_t i = 0; i < sessions_.places(); i++) {
		if (const Session* const s = sessions_.place(i); s != nullptr && s->bell != 0) {
			(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, s->bell);
		}
	}
}

// ---- Clients ----

bool Manager::rights_of(uint64_t badge, Session& out)
{
	if (const Session* const s = sessions_.find(badge); s != nullptr) {
		out = *s;
		return true;
	}
	const uint64_t service = badge & KAOS_BADGE_INIT_HOLDER;
	if ((badge & KAOS_BADGE_INIT) == 0 || service >= kServicesMax) {
		return false;
	}
	Rights& r = services_[service];
	if (!r.known) { // `init` calls nobody, so it answers
		uint64_t* const w = service::me().words;
		uint64_t kept[8];
		memcpy(kept, w, sizeof kept);
		w[0] = service;
		const kaos_sysret s = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().init,
		                                         KAOS_INIT_SERVICE, kaos_meta(1, 0), 0, 0);
		if (s.status == KAOS_OK && s.r1 == KAOS_INIT_DONE && kaos_meta_words(s.r2) > 6 &&
		    w[5] <= uint64_t{kaos_meta_words(s.r2) - 6} * 8) {
			r.known = true;
			r.classes = classes_of({reinterpret_cast<const char*>(&w[6]), w[5]});
		}
		memcpy(w, kept, sizeof kept);
	}
	out = {.key = badge, .classes = r.classes, .access = r.classes != 0 ? KAOS_ACCESS_ALL : 0u};
#ifdef KAOS_DEVICES_FLAW_CLASSES
	out.classes = kAll;
	out.access = KAOS_ACCESS_ALL;
#endif
	return true;
}

void Manager::from_client(Ask& ask)
{
	Session s;
	if (!rights_of(ask.badge, s)) {
		return ask.answer(KAOS_DEV_NOT_ALLOWED);
	}
	switch (ask.tag) {
	case KAOS_DEVICES_SESSION:
		return session(ask, s);
	case KAOS_DEVICES_LIST:
		return list(ask);
	case KAOS_DEVICES_OPEN:
		return open_node(ask, s);
	case KAOS_DEVICES_WATCH:
		return watch_nodes(ask, s);
	case KAOS_DEVICES_TRUSTED:
		return trusted(ask);
	case KAOS_DEVICES_DRIVERS:
		return drivers(ask);
	default:
		return ask.answer(KAOS_DEV_UNSUPPORTED);
	}
}

void Manager::session(Ask& ask, const Session& from)
{
	if (ask.count != 4 || ask.words[0] != 0) {
		return;
	}
	if ((ask.badge & KAOS_BADGE_INIT) == 0) {
		return ask.answer(KAOS_DEV_NOT_ALLOWED); // for services
	}
	const uint64_t key = badge_of(KAOS_DEVICES_BADGE_SESSION, ++last_serial_);
	Session* const s = sessions_.add(key);
	if (s == nullptr) {
		return ask.answer(KAOS_DEV_NO_MEMORY);
	}
	s->classes = from.classes & static_cast<uint32_t>(ask.words[2]);
	s->access = from.access & static_cast<uint32_t>(ask.words[3]);
	const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, service::self().endpoint, key);
	if (r.status != KAOS_OK) {
		sessions_.remove(s);
		return ask.answer(KAOS_DEV_NO_MEMORY);
	}
	ask.give(KAOS_DEV_DONE, r.r1, 0); // if it does not arrive, BADGE_GONE comes
}

// Word 1 is the place to go on from; a list that changed is read from the start.
void Manager::list(Ask& ask)
{
	if (ask.count != 2 || ask.words[1] >= KAOS_DEVICES_NODES_MAX) {
		return;
	}
	if (ask.words[1] != 0 && ask.words[0] != generation_) {
		ask.words[0] = generation_;
		return ask.answer(KAOS_DEV_NOT_READY, 1);
	}
	auto i = static_cast<uint32_t>(ask.words[1]);
	const auto skip = [&] {
		while (i < KAOS_DEVICES_NODES_MAX && nodes_[i].id == 0) {
			i++;
		}
	};
	skip();
	ask.words[0] = generation_;
	ask.words[1] = 0;
	if (i == KAOS_DEVICES_NODES_MAX) {
		return ask.answer(KAOS_DEV_DONE, 2); // it is empty
	}
	const Node& n = nodes_[i];
	kaos_device_node out{};
	out.id = n.id;
	out.device_class = n.device_class;
	out.flags = graph_.part(n.part).streams.empty() ? uint16_t{0} : uint16_t{KAOS_NODE_TRUSTED};
	out.start_number = drivers_[n.part].start_number;
	memcpy(out.length, n.length, sizeof out.length);
	memcpy(out.text, n.text, sizeof out.text);
	memcpy(&ask.words[2], &out, sizeof out);
	i++;
	skip();
	ask.words[1] = i < KAOS_DEVICES_NODES_MAX ? i : 0;
	ask.answer(KAOS_DEV_DONE, 2 + sizeof out / 8);
}

void Manager::open_node(Ask& ask, const Session& s)
{
	if (ask.count != 2) {
		return;
	}
	const uint64_t access = ask.words[1];
	for (const Node& n : nodes_) {
		if (n.id == 0 || n.id != ask.words[0]) {
			continue;
		}
		if ((s.classes >> n.device_class & 1) == 0 || access == 0 ||
		    (access & ~uint64_t{s.access & n.access}) != 0) {
			return ask.answer(KAOS_DEV_NOT_ALLOWED);
		}
		Driver& d = drivers_[n.part];
		const State state = graph_.part(n.part).state;
		if (d.endpoint == 0 || (state != State::Running && state != State::Adopting)) {
			return ask.answer(KAOS_DEV_NOT_READY);
		}
		const uint64_t serial = ++last_serial_;
		const kaos_sysret r = kcall(KAOS_SYS_BADGE_MINT, d.endpoint,
		                            serial | access << KAOS_DEVICE_BADGE_ACCESS_SHIFT |
		                                uint64_t{n.index} << KAOS_DEVICE_BADGE_INDEX_SHIFT);
		if (r.status != KAOS_OK) {
			return ask.answer(r.status == KAOS_REVOKED ? KAOS_DEV_NOT_READY : KAOS_DEV_LIMIT);
		}
		d.last_serial = serial;
		ask.words[0] = n.device_class;
		return ask.give(KAOS_DEV_DONE, r.r1, 1);
	}
	ask.answer(KAOS_DEV_NOT_FOUND);
}

void Manager::watch_nodes(Ask& ask, const Session& from)
{
	if (ask.count != 2 || ask.caps != 1) {
		return;
	}
	Session* s = sessions_.find(from.key);
	if (s == nullptr) { // one of `init`'s badges: it gets a record now
		s = sessions_.add(from.key);
		if (s == nullptr) {
			return ask.answer(KAOS_DEV_NO_MEMORY);
		}
		s->classes = from.classes;
		s->access = from.access;
	}
	service::close(s->bell);
	s->bell = ask.got[0];
	ask.got[0] = 0;
	ask.words[0] = generation_;
	ask.answer(KAOS_DEV_DONE, 1);
}

// ---- What may be looked at ----

void Manager::trusted(Ask& ask)
{
	static constinit kaos_unconfined list[128]{};
	if (ask.count != 1) {
		return;
	}
	const kaos_sysret r = kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_UNCONFINED, root_,
	                            reinterpret_cast<uint64_t>(list), 128);
	const uint64_t n = r.r1 < 128 ? r.r1 : 128, i = ask.words[0];
	if (r.status != KAOS_OK || i >= n) {
		return ask.answer(KAOS_DEV_NOT_FOUND);
	}
	const kaos_unconfined& u = list[i];
	const uint64_t next = i + 1 < n ? i + 1 : 0;
	uint32_t instance = 0;
	const uint32_t part = graph_.parts() != 0 ? graph_.find_stream(u.device_id, instance) : kNone;
	uint64_t low = 0, high = 0;
	kstd::StrView name;
	auto* const text = reinterpret_cast<char*>(&ask.words[6]);
	uint32_t name_size = 0, path_size = 0;
	if (part != kNone) {
		const Part& p = graph_.part(part);
		name = table_.name(p.driver);
		name_size = static_cast<uint32_t>(name.size());
		low = ~uint64_t{0};
		for (const kaos_dma_id& id : p.spec.dma) {
			if (id.count == 0 || u.device_id < id.first || u.device_id - id.first >= id.count) {
				continue;
			}
			for (uint32_t w = 0; w < id.nwin; w++) {
				low = id.win[w].phys_lo < low ? id.win[w].phys_lo : low;
				high = id.win[w].phys_hi > high ? id.win[w].phys_hi : high;
			}
		}
		memcpy(text, name.data(), name_size);
		service::Text path(text + name_size, 200 - name_size);
		graph_.path(p.instances[instance].tree_offset, path);
		path_size = static_cast<uint32_t>(path.size());
	}
	ask.words[0] = next;
	ask.words[1] =
	    (u.stream_koid != 0 ? 1U : 0U) | ((u.flags & KAOS_UNCONFINED_QUARANTINED) != 0 ? 2U : 0U);
	ask.words[2] = u.pages;
	ask.words[3] = low;
	ask.words[4] = high;
	ask.words[5] = name_size | uint64_t{path_size} << 8;
	ask.answer(KAOS_DEV_DONE, 6 + (name_size + path_size + 7) / 8);
}

// The parts, and behind them the nodes that no driver has.
void Manager::drivers(Ask& ask)
{
	if (ask.count != 1) {
		return;
	}
	const uint64_t at = ask.words[0];
	State state = State::Waiting;
	uint32_t offset = 0, part = kNone;
	uint64_t next = 0;
	const auto other = [&](uint32_t from, State& s) { return graph_.next_other(from, s); };
	const uint32_t parts = graph_.parts();
	if (parts == 0 && table_.count() == 0) {
		return ask.answer(KAOS_DEV_NOT_FOUND);
	}
	State unused = State::Waiting;
	if (at < parts) {
		part = static_cast<uint32_t>(at);
		state = graph_.part(part).state;
		offset = graph_.part(part).instances[0].tree_offset;
		const uint32_t o = other(0, unused);
		next = at + 1 < parts ? at + 1 : o != kNone ? uint64_t{parts} + o : 0;
	} else {
		const uint32_t i =
		    at - parts < kTreeNodesMax ? other(static_cast<uint32_t>(at) - parts, state) : kNone;
		if (i == kNone) {
			return ask.answer(KAOS_DEV_NOT_FOUND);
		}
		offset = graph_.offset(i);
		const uint32_t o = other(i + 1, unused);
		next = o != kNone ? uint64_t{parts} + o : 0;
	}
	auto* const text = reinterpret_cast<char*>(&ask.words[6]);
	service::Text path(text, 200);
	graph_.path(offset, path);
	ask.words[0] = next;
	ask.words[1] = static_cast<uint64_t>(state);
	ask.words[2] = part != kNone ? graph_.part(part).why : 0;
	ask.words[3] = part != kNone ? drivers_[part].failures : 0;
	ask.words[4] = part != kNone ? drivers_[part].start_number : 0;
	ask.words[5] = path.size();
	ask.answer(KAOS_DEV_DONE, 6 + static_cast<uint32_t>((path.size() + 7) / 8));
}

} // namespace kaos::devices
