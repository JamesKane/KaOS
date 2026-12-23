// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/rights.h>
#include <kaos/driver/run.hpp>

namespace kaos::driver {

using service::kcall;

namespace {

constexpr uint64_t kAgain = 100'000'000;

template <class T> const T* array(const std::byte*& at, uint32_t n, std::span<const T>& to)
{
	to = {reinterpret_cast<const T*>(at), n};
	at += sizeof(T) * n;
	return to.data();
}
// A sealed Memory of this program's, whole.
std::span<const uint8_t> map(kaos_handle_t memory)
{
	kaos_cap_info i{};
	if (kcall(KAOS_SYS_CAP_INFO, memory, reinterpret_cast<uint64_t>(&i)).status != KAOS_OK) {
		return {};
	}
	const uint64_t at = kcall(KAOS_SYS_VM_MAP, service::self().startup.slot(KAOS_SLOT_DOMAIN),
	                          memory, 0, i.aux0, 0, KAOS_PROT_READ)
	                        .r1;
	return {reinterpret_cast<const uint8_t*>(at), at != 0 ? i.aux0 * kPageBytes : 0};
}

} // namespace

// ---- Part ----

Status Part::open()
{
	const service::Self& self = service::self();
	manager_ = self.named("manager");
	log_ = log::Writer(self.startup.slot(KAOS_SLOT_SYSLOG));
	const std::span<const uint8_t> block = map(self.named("device")),
	                               tree = map(self.named("devicetree"));
	block_ = reinterpret_cast<const kaos_device_header*>(block.data());
	if (block.empty() || block_->magic != KAOS_DEVICE_BLOCK_MAGIC ||
	    block_->version != KAOS_DEVICE_BLOCK_VERSION || block_->total > block.size() ||
	    fdt::Blob::open(tree, tree_) != fdt::Error::Ok || tree_.validate() != fdt::Error::Ok) {
		return Status::BadTree;
	}
	const auto* at = reinterpret_cast<const std::byte*>(block.data()) + block_->header_size;
	array(at, block_->instances, instances_);
	array(at, block_->ranges, ranges_);
	array(at, block_->lines, lines_);
	array(at, block_->streams, streams_);
	array(at, block_->feeds, feeds_);
	array(at, block_->inputs, inputs_);
	for (uint32_t f = 0; f < feeds_.size(); f++) {
		if (const Status s = peer(f, peers_[f]); s != Status::Ok) {
			return s;
		}
	}
	return Status::Ok;
}

// A badge on a feed's provider, once it runs.
Status Part::peer(uint32_t feed, kaos_handle_t& badge)
{
	const Caller me = service::me();
	for (;;) {
		me.words[0] = feed;
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, manager_, KAOS_DEVICES_PEER,
		                                         kaos_meta(1, 0), 0, 0);
		if (r.status != KAOS_OK) {
			return status_of(r.status);
		}
		if (r.r1 != KAOS_DEV_NOT_READY) {
			badge = kaos_meta_recv_caps(r.r2) != 0 ? me.words[kaos_meta_words(r.r2) - 1] : 0;
			return static_cast<Status>(r.r1);
		}
#ifndef KAOS_DRIVER_FLAW_WAITS
		if (serving) {
			return Status::NotReady;
		}
#endif
		service::sleep_until(SysPlatform::now() + kAgain);
	}
}
// The one after `dead`, unless another thread has it already.
Status Part::renew(uint32_t feed, kaos_handle_t dead, kaos_handle_t& badge)
{
	{
		const service::Hold hold(lock_);
		if (peers_[feed] != dead) {
			badge = peers_[feed];
			return Status::Ok;
		}
	}
	kaos_handle_t fresh = 0;
	if (const Status s = peer(feed, fresh); s != Status::Ok) {
		return s;
	}
	const service::Hold hold(lock_);
	if (peers_[feed] == dead) {
		peers_[feed] = fresh;
		service::close(dead);
	} else {
		service::close(fresh);
	}
	badge = peers_[feed];
	return Status::Ok;
}

Status Part::call(uint32_t feed, uint64_t tag, const uint64_t* words, uint32_t n,
                  kaos_handle_t give, uint32_t* reply_words)
{
	const Caller me = service::me();
	kaos_handle_t badge = 0;
	{
		const service::Hold hold(lock_);
		badge = peers_[feed];
	}
	for (uint32_t tries = 0;;) {
		for (uint32_t i = 0; i < n; i++) {
			me.words[i] = words[i];
		}
		if (give != 0) {
			me.words[n] = give;
		}
		const uint32_t caps = give != 0 ? 1 : 0;
		const kaos_sysret r =
		    kaos_syscall_short(KAOS_SYS_IPC_CALL, badge, tag, kaos_meta(n + caps, caps), 0, 0);
		if (r.status == KAOS_OK) {
			if (r.r1 == KAOS_DEV_NOT_READY && !serving) { // one further down starts again
				service::sleep_until(SysPlatform::now() + kAgain);
				continue;
			}
			if (reply_words != nullptr) {
				*reply_words = kaos_meta_words(r.r2);
			}
			return static_cast<Status>(r.r1);
		}
		if (r.status != KAOS_REVOKED && r.status != KAOS_CANCELED && r.status != KAOS_DEAD) {
			return status_of(r.status);
		}
#ifdef KAOS_DRIVER_FLAW_NO_SECOND_TRY
		return Status::Gone;
#endif
		// It ended. All calls give the same when they are repeated.
		if (++tries == 2) {
			return Status::IoError;
		}
		if (const Status s = renew(feed, badge, badge); s != Status::Ok) {
			return s;
		}
	}
}

void Part::log(uint32_t level, kstd::StrView text)
{
	const service::Hold hold(log_lock_);
	(void)log_.write(service::me(), 3U << KAOS_LOG_FACILITY_SHIFT | level, text); // LOG_DAEMON
}

Expected<uint32_t> Part::publish(const Node& n)
{
	const Caller me = service::me();
	const kstd::StrView texts[] = {n.leaf, n.vendor, n.model, n.serial};
	uint64_t lengths = 0;
	auto* const to = reinterpret_cast<char*>(me.words + 4);
	size_t used = 0;
	for (uint32_t i = 0; i < 4; i++) {
		if (used + texts[i].size() > KAOS_DEVICES_TEXT_MAX) {
			return {Status::BadRequest, 0};
		}
		lengths |= uint64_t{texts[i].size()} << (8 * i);
		for (const char c : texts[i]) {
			to[used++] = c;
		}
	}
	me.words[0] = n.device_class;
	me.words[1] = n.index | uint64_t{n.instance} << 8;
	me.words[2] = n.access;
	me.words[3] = lengths;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, manager_, KAOS_DEVICES_PUBLISH,
		                   kaos_meta(4 + static_cast<uint32_t>((used + 7) / 8), 0), 0, 0);
	const Status s = r.status == KAOS_OK ? static_cast<Status>(r.r1) : status_of(r.status);
	return {s, s == Status::Ok ? static_cast<uint32_t>(me.words[1]) : 0};
}
Expected<uint64_t> Part::withdraw(uint32_t index)
{
	const Caller me = service::me();
	me.words[0] = index;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, manager_, KAOS_DEVICES_WITHDRAW,
	                                         kaos_meta(1, 0), 0, 0);
	const Status s = r.status == KAOS_OK ? static_cast<Status>(r.r1) : status_of(r.status);
	return {s, s == Status::Ok ? me.words[0] : 0};
}

// ---- Inputs by name ----

// The place of `name` in the node's list `names`; an empty name: 0; none: ~0.
uint32_t Part::named(uint32_t instance, kstd::StrView names, kstd::StrView name)
{
	if (name.empty()) {
		return 0;
	}
	fdt::Prop p;
	if (tree_.prop(instances_[instance].tree_offset, names, p) != fdt::Error::Ok) {
		return ~uint32_t{0};
	}
	kstd::StrView s;
	uint32_t i = 0;
	for (uint32_t at = 0; fdt::next_string(p, at, s); i++) {
		if (s == name) {
			return i;
		}
	}
	return ~uint32_t{0};
}
// In the node itself, else in one below it, which no other node of the part's is.
const kaos_device_input* Part::find(uint32_t instance, uint8_t kind, uint8_t kind2,
                                    kstd::StrView property, uint32_t index)
{
	const uint32_t node = instances_[instance].tree_offset;
	const kaos_device_input* below = nullptr;
	for (const kaos_device_input& i : inputs_) {
		kstd::StrView name;
		if ((i.kind != kind && i.kind != kind2) || i.index != index ||
		    (!property.empty() &&
		     (tree_.name_at(i.property, name) != fdt::Error::Ok || !(name == property)))) {
			continue;
		}
		if (i.node == node) {
			return &i;
		}
		uint32_t of = 0; // the last node of the part's that is not after it
		for (uint32_t k = 0; k < instances_.size(); k++) {
			of = instances_[k].tree_offset < i.node ? k : of;
		}
		below = below == nullptr && of == instance ? &i : below;
	}
	return below;
}

namespace {
struct Joined : service::TextOf<64> {
	Joined(kstd::StrView a, const char* b) { *this << a << b; }
};
} // namespace

Clock Part::clock(kstd::StrView name, uint32_t instance)
{
	const uint32_t i = named(instance, "clock-names", name);
	return {*this, find(instance, KAOS_INPUT_CLOCK, KAOS_INPUT_CLOCK, "clocks", i)};
}
Reset Part::reset(kstd::StrView name, uint32_t instance)
{
	const uint32_t i = named(instance, "reset-names", name);
	return {*this, find(instance, KAOS_INPUT_RESET, KAOS_INPUT_RESET, "resets", i)};
}
Regulator Part::regulator(kstd::StrView name, uint32_t instance)
{
	const Joined property(name, "-supply");
	return {*this, find(instance, KAOS_INPUT_REGULATOR, KAOS_INPUT_GPIO, property.view(), 0)};
}
Gpio Part::gpio(kstd::StrView name, uint32_t instance)
{
	const Joined property(name, name.empty() ? "gpios" : "-gpios");
	return {*this, find(instance, KAOS_INPUT_GPIO, KAOS_INPUT_GPIO, property.view(), 0)};
}
Field Part::field(kstd::StrView property, uint32_t instance)
{
	return {*this, find(instance, KAOS_INPUT_FIELD, KAOS_INPUT_FIELD, property, 0)};
}
I2c Part::i2c(uint32_t instance)
{
	return {*this, find(instance, KAOS_INPUT_I2C, KAOS_INPUT_I2C, {}, 0)};
}
Pins Part::pins(kstd::StrView state, uint32_t instance)
{
	const uint32_t i = named(instance, "pinctrl-names", state);
	service::TextOf<32> property;
	property << "pinctrl-" << i;
	const kaos_device_input* const in =
	    i != ~uint32_t{0} ? find(instance, KAOS_INPUT_PINS, KAOS_INPUT_PINS, property.view(), 0)
		                  : nullptr;
	return in != nullptr ? Pins(*this, static_cast<uint32_t>(in - inputs_.data())) : Pins();
}

// ---- Calls to providers ----

Status Input::call(uint64_t tag, const uint64_t* words, uint32_t n, kaos_handle_t give) const
{
	if (in_ == nullptr) {
		return Status::NotFound;
	}
	uint64_t w[8] = {in_->item};
	for (uint32_t i = 0; i < n; i++) {
		w[i + 1] = words[i];
	}
	return part_->call(in_->feed, tag, w, n + 1, give);
}
Expected<uint64_t> Input::value(uint64_t tag, const uint64_t* words, uint32_t n) const
{
	const Status s = call(tag, words, n);
	return {s, s == Status::Ok ? service::me().words[0] : 0};
}

Expected<uint64_t> Clock::set_rate(uint64_t lowest, uint64_t highest) const
{
	const uint64_t w[] = {lowest, highest};
	return value(KAOS_PROVIDER_RATE, w, 2);
}
Status Clock::enable(bool on) const
{
	const uint64_t w = on ? 1 : 0;
	return call(KAOS_PROVIDER_SWITCH, &w, 1);
}
Status Reset::hold() const
{
	const uint64_t w = 0;
	return call(KAOS_PROVIDER_SWITCH, &w, 1);
}
Status Reset::release() const
{
	const uint64_t w = 1;
	return call(KAOS_PROVIDER_SWITCH, &w, 1);
}
Expected<uint64_t> Regulator::set_voltage(uint64_t lowest_uv, uint64_t highest_uv) const
{
	if (in_ != nullptr && in_->kind == KAOS_INPUT_GPIO) {
		return {Status::Unsupported, 0};
	}
	const uint64_t w[] = {lowest_uv, highest_uv};
	return value(KAOS_PROVIDER_VOLTAGE, w, 2);
}
Status Regulator::enable(bool on) const
{
	const uint64_t w = on ? 1 : 0;
	return call(KAOS_PROVIDER_SWITCH, &w, 1);
}
Status Pins::apply() const
{
	if (part_ == nullptr) {
		return Status::NotFound;
	}
	const kaos_device_input& first = part_->inputs_[property_];
	for (const kaos_device_input& i : part_->inputs_) {
		if (i.kind == KAOS_INPUT_PINS && i.node == first.node && i.property == first.property) {
			const uint64_t w = i.item;
			if (const Status s = part_->call(i.feed, KAOS_PROVIDER_PINS, &w, 1); s != Status::Ok) {
				return s;
			}
		}
	}
	return Status::Ok;
}
Expected<uint64_t> Gpio::get() const
{
	const uint64_t w[] = {KAOS_GPIO_GET, 0};
	return value(KAOS_PROVIDER_GPIO, w, 2);
}
Status Gpio::set(bool active) const
{
	const uint64_t w[] = {KAOS_GPIO_SET, active ? 1U : 0U};
	return call(KAOS_PROVIDER_GPIO, w, 2);
}
Status Gpio::input() const
{
	const uint64_t w[] = {KAOS_GPIO_INPUT, 0};
	return call(KAOS_PROVIDER_GPIO, w, 2);
}
Status Gpio::output(bool active) const
{
	const uint64_t w[] = {KAOS_GPIO_OUTPUT, active ? 1U : 0U};
	return call(KAOS_PROVIDER_GPIO, w, 2);
}

namespace {

constexpr uint64_t kEdge = 1;

// One line's events, for good. Its bell dies with the provider, and a new one takes its place.
struct Watched {
	Gpio line;
	Loop* loop = nullptr;
	uint32_t edges = 0;
	kaos_handle_t signal = 0, bell = 0;
	Call<> f;

	Status ask()
	{
		const kaos_sysret r = kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal, kEdge);
		if (r.status != KAOS_OK) {
			return status_of(r.status);
		}
		kaos_handle_t ringer = r.r2;
		const kaos_device_input& in = *line.specifier();
		const uint64_t w[] = {in.item, KAOS_GPIO_EVENTS, edges};
		const Status s = part->call(in.feed, KAOS_PROVIDER_GPIO, w, 3, ringer);
		service::close(ringer); // else its end would not show
		if (s != Status::Ok) {
			kaos_handle_t dead = r.r1;
			service::close(dead);
			return s;
		}
		bell = r.r1;
		return loop->on_source(bell, KAOS_WS_PEER_GONE, [this](uint64_t) {
			loop->off(bell);
			service::close(bell);
#ifndef KAOS_DRIVER_FLAW_EVENTS_LOST
			if (ask() == Status::Ok) {
				f(); // an edge may have come in between
			}
#endif
		});
	}
	Part* part = nullptr;
};
constexpr uint32_t kWatchedMax = 16;
constinit Watched g_watched[kWatchedMax];

} // namespace

Status Gpio::events(Loop& loop, uint32_t edges, Call<> f) const
{
	if (in_ == nullptr) {
		return Status::NotFound;
	}
	for (Watched& w : g_watched) {
		if (w.signal != 0) {
			continue;
		}
		w.signal = kcall(KAOS_SYS_SIGNAL_CREATE, 0, 0).r1;
		if (w.signal == 0) {
			return Status::NoMemory;
		}
		w.line = *this;
		w.part = part_;
		w.loop = &loop;
		w.edges = edges;
		w.f = f;
		const Status s = loop.on_signal(w.signal, kEdge, [&w](uint64_t) { w.f(); });
		return s == Status::Ok ? w.ask() : s;
	}
	return Status::Limit;
}

Expected<uint64_t> Field::change(uint32_t mask, uint32_t to, bool next) const
{
	const uint64_t w[] = {next ? 4U : 0U, mask, to};
	return value(KAOS_PROVIDER_FIELD, w, 3);
}
Status Field::unlock() const
{
	return call(KAOS_PROVIDER_UNLOCK, nullptr, 0);
}
Status I2c::transfer(std::span<const std::byte> write, std::span<std::byte> read) const
{
	if (in_ == nullptr) {
		return Status::NotFound;
	}
	if (write.size() > 200 || read.size() > kTransferMax) {
		return Status::BadRequest;
	}
	uint64_t w[3 + 25] = {in_->item, write.size(), read.size()};
	if (!write.empty()) {
		__builtin_memcpy(w + 3, write.data(), write.size());
	}
	const Status s = part_->call(in_->feed, KAOS_PROVIDER_TRANSFER, w,
	                             3 + static_cast<uint32_t>((write.size() + 7) / 8));
	if (s == Status::Ok && !read.empty()) {
		__builtin_memcpy(read.data(), service::me().words, read.size());
	}
	return s;
}

// ---- Life ----

bool Life::open()
{
	endpoint_ = kcall(KAOS_SYS_ENDPOINT_CREATE).r1;
	return endpoint_ != 0;
}
int Life::failed(Status s, uint32_t detail)
{
	const Caller me = service::me();
	me.words[0] = reason_of(s);
	me.words[1] = detail != 0 ? detail : static_cast<uint32_t>(s);
	(void)kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().named("manager"),
	                         KAOS_DEVICES_FAILED, kaos_meta(2, 0), 0, 0);
	return 1;
}
Status Life::attached()
{
	const Caller me = service::me();
	// To mint badges on it, and no more.
	const kaos_sysret half =
	    kcall(KAOS_SYS_CAP_COPY, endpoint_,
		      uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_GRANT | KAOS_RIGHT_INSPECT, 0);
	if (half.status != KAOS_OK) {
		return status_of(half.status);
	}
	me.words[0] = half.r1;
	const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_CALL, service::self().named("manager"),
	                                         KAOS_DEVICES_ATTACHED, kaos_meta(1, 1), 0, 0);
	kaos_handle_t h = half.r1;
	service::close(h);
	return r.status == KAOS_OK ? static_cast<Status>(r.r1) : status_of(r.status);
}
void Life::provider(ProviderServer& server, service::Ask& ask, bool manager)
{
	Request r{.tag = ask.tag, .words = ask.words, .count = ask.count - ask.caps, .cap = ask.got[0]};
	const uint64_t kept = ask.got[0];
	part_.serving = true;
	const Answer a = server.serve(manager, ask.badge & KAOS_DEVICE_BADGE_SERIAL, r);
	part_.serving = false;
	if (r.cap == 0 && kept != 0) {
		ask.got[0] = 0; // the device has it now
	}
	ask.answer(static_cast<uint64_t>(a.status), a.words);
}
void Life::drain()
{
	const Caller me = service::me();
	for (;;) {
		const kaos_sysret r = kaos_syscall_short(KAOS_SYS_IPC_RECV, endpoint_, 1, 0, 0, 0);
		if (r.status != KAOS_OK) {
			break;
		}
		service::Ask ask(me.words, r, KAOS_DEV_GONE);
		if (ask.kernel) {
			(void)ask.take_token();
		}
	}
	(void)kcall(KAOS_SYS_CAP_CLOSE, endpoint_, KAOS_CAP_CLOSE_DESTROY);
}

} // namespace kaos::driver
