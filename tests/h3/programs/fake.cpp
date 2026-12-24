// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A driver over libdriver for a device that the test plays (devices_boot.hpp). The words of the
// property `fake` in its devicetree node say how it behaves:
//
//   class=<n>       it publishes a node of that class; `access=<n>` with that access
//   nodes=<n>       so many of them, with the leaves n0, n1, ...
//   dies=<n>        its first n starts end once it is attached
//   slow=<ms>       it needs that long to attach, from its second start on; slow-first: always
//   stops-in=<ms>   it needs that long to stop
//   deaf            it does not hear STOP
//   hangs=<n>       in the first n starts, the first thing it is to turn on never ends
//   ends-in=<n>     in the first n starts, it ends in the first call of a peer
//   hangs-rate=<n>  in the first n starts, a RATE that a peer asks for never ends
//   uses            to turn a thing on, or for a RATE, it asks for its own clock's RATE first
//   card            it watches the line `cd-gpios`
//   fails=<n>       attach() fails with that status
//   runs            it lets the device run as it attaches
//   every-call      its n-th start ends n system calls after it has its registers, 40 s later:
//                   two ends in a minute are no failure. It lets the device run as it attaches
//   generic         calls 3 to 8 are for a stream that gives back what was written to it
//   sized           for a disk of eight sectors, which all start as their numbers
#include "fake.hpp"

#include <cstring>
#include <kaos/driver/generic_server.hpp>
#include <kaos/driver/run.hpp>

using namespace kaos::driver;

namespace {

struct IdWord : Reg<fake::kIdAt, uint32_t> {};
struct RunWord : Reg<fake::kRunAt, uint32_t> {};
struct AddressLow : WriteOnly<fake::kAddressAt, uint32_t> {};
struct AddressHigh : WriteOnly<fake::kAddressAt + 4, uint32_t> {};
struct LengthWord : WriteOnly<fake::kLengthAt, uint32_t> {};
struct CauseWord : Reg<fake::kCauseAt, uint32_t> {};
struct NoteWord : WriteOnly<fake::kNoteAt, uint32_t> {};
struct LifeWord : Reg<fake::kLifeAt, uint32_t, Access::ReadClears> {};
struct StateWord : Reg<fake::kStateAt, uint32_t, Access::ReadWrite, 4, 16> {};

[[noreturn]] void die(int64_t code)
{
	(void)kaos::service::kcall(KAOS_SYS_DOMAIN_KILL,
	                           kaos::service::self().startup.slot(KAOS_SLOT_DOMAIN),
	                           static_cast<uint64_t>(code));
	__builtin_trap();
}
[[noreturn]] void hang()
{
	for (;;) {
		kaos::service::sleep_until(SysPlatform::now() + 1'000'000'000'000);
	}
}

// Of the words `generic` and `sized`. One client writes and another reads.
class Pipe final : public GenericDevice
{
  public:
	Info info() override { return {.device_class = KAOS_DEVICE_INPUT, .flags = 5}; }
	Expected<uint32_t> read(const Client&, uint64_t, std::span<std::byte> to) override
	{
		if (size_ == 0) {
			return {Status::WouldBlock, 0};
		}
		uint32_t n = 0;
		for (; n < to.size() && size_ != 0; n++, size_--) {
			to[n] = data_[first_++ % kSize];
		}
		return {Status::Ok, n};
	}
	Expected<uint32_t> write(const Client&, uint64_t, std::span<const std::byte> from) override
	{
		if (sum(from) != sum(from)) { // nobody may change it under a driver's eyes
			return {Status::IoError, 0};
		}
		if (size_ == kSize) {
			return {Status::WouldBlock, 0};
		}
		uint32_t n = 0;
		for (; n < from.size() && size_ != kSize; n++, size_++) {
			data_[(first_ + size_) % kSize] = from[n];
		}
		return {Status::Ok, n};
	}
	// 1: the bytes backwards, for anybody. 2: nothing, for CONTROL. 3: it blocks while there are
	// any.
	Expected<uint32_t> control(const Client&, uint32_t op, std::span<const std::byte> in,
	                           std::span<std::byte> out) override
	{
		if (op == 1) {
			for (size_t i = 0; i < in.size(); i++) {
				out[i] = in[in.size() - 1 - i];
			}
			return {Status::Ok, static_cast<uint32_t>(in.size())};
		}
		return {op == 2                 ? Status::Ok
		        : op == 3 && size_ != 0 ? Status::WouldBlock
		        : op == 3               ? Status::Ok
		                                : Status::Unsupported,
		        0};
	}
	uint8_t access(uint32_t op) override { return op == 1 ? 0 : KAOS_ACCESS_CONTROL; }
	bool empty() const { return size_ == 0; }
	bool full() const { return size_ == kSize; }

  private:
	static uint64_t sum(std::span<const std::byte> bytes)
	{
		uint64_t h = fake::kHashStart;
		for (const std::byte& b : bytes) {
			h = fake::hash(h, static_cast<uint8_t>(*const_cast<const volatile std::byte*>(&b)));
		}
		return h;
	}
	static constexpr uint32_t kSize = 1000;
	std::byte data_[kSize]{};
	uint32_t first_ = 0, size_ = 0;
};
class Sectors final : public GenericDevice
{
  public:
	Sectors()
	{
		for (uint32_t i = 0; i < kSize; i++) {
			data_[i] = static_cast<std::byte>(i / 512);
		}
	}
	Info info() override
	{
		return {.device_class = KAOS_DEVICE_RANDOM, .size = kSize, .unit = 512};
	}
	Expected<uint32_t> read(const Client&, uint64_t offset, std::span<std::byte> to) override
	{
		if (offset + to.size() > kSize) {
			return {Status::IoError, 0};
		}
		__builtin_memcpy(to.data(), data_ + offset, to.size());
		return {Status::Ok, static_cast<uint32_t>(to.size())};
	}
	Expected<uint32_t> write(const Client&, uint64_t offset,
	                         std::span<const std::byte> from) override
	{
		if (offset + from.size() > kSize) {
			return {Status::IoError, 0};
		}
		__builtin_memcpy(data_ + offset, from.data(), from.size());
		return {Status::Ok, static_cast<uint32_t>(from.size())};
	}

  private:
	static constexpr uint32_t kSize = 8 * 512;
	std::byte data_[kSize]{};
};

class Fake final : ProviderDevice
{
  public:
	Status stop_device(Device<SysPlatform>& d);
	Status attach(Device<SysPlatform>& d);
	void detach(Device<SysPlatform>&)
	{
		if (has("deaf")) {
			hang();
		}
		if (uint64_t n = 0; has("stops-in", &n)) {
			SysPlatform::sleep_until(SysPlatform::now() + n * 1'000'000);
		}
		r_.write<NoteWord>(uint32_t{fake::kNoteStop});
	}
	static uint8_t access(uint64_t tag)
	{
		return tag == fake::kDie || tag == fake::kSwitch ? KAOS_ACCESS_WRITE
		                                                 : GenericServer::access(tag);
	}
	void serve(kaos::service::Ask& ask, Client& c);
	void closed(Client& c) { generic_.closed(c); }
	GenericServer& generic() { return generic_; }
	ProviderServer& provider() { return server_; }

  private:
	// `name` or `name=<n>` in the property.
	bool has(kstd::StrView name, uint64_t* value = nullptr) const;
	bool in_first(kstd::StrView name) const // of its starts
	{
		uint64_t n = 0;
		return has(name, &n) && d_->header().start_number <= n;
	}

	// ---- What it provides: words that stay when it ends.
	Status check(const Item& i) override
	{
		return i.cells[i.kind == KAOS_INPUT_GPIO ? 1 : 0] < 16 ? Status::Ok : Status::NotFound;
	}
	Status first_mine() { return has("uses") ? d_->clock().rate().status : Status::Ok; }
	Status on(const Item& i) override
	{
		if (in_first("hangs")) {
			hang();
		}
		const Status s = first_mine();
		if (s == Status::Ok) {
			r_.write<StateWord>(1U, i.cells[0]);
		}
		return s;
	}
	Status off(const Item& i) override
	{
		r_.write<StateWord>(0U, i.cells[0]);
		return Status::Ok;
	}
	bool is_on(const Item& i) override { return r_.read<StateWord>(i.cells[0]).word != 0; }
	Expected<uint64_t> rate(const Item& i, uint64_t, uint64_t, bool) override
	{
		if (in_first("ends-in")) {
			die(6);
		}
		if (in_first("hangs-rate")) {
			hang();
		}
		const Status s = first_mine();
		return {s, 1'000'000 * (uint64_t{i.cells[0]} + 1)};
	}
	// A GPIO's cells are the bank, the line and the flags.
	Expected<uint32_t> gpio(const Item& i, uint32_t op, uint32_t) override
	{
		return op == KAOS_GPIO_GET
		           ? Expected<uint32_t>{Status::Ok, r_.read<StateWord>(i.cells[1]).word}
				   : Expected<uint32_t>{Status::Unsupported, 0};
	}
	Status events(const Item&, uint32_t, uint64_t bell) override
	{
		kaos::service::close(bell_);
		bell_ = bell;
		return Status::Ok;
	}
	Status power(uint32_t what) override
	{
		r_.write<NoteWord>(what == KAOS_POWER_OFF ? uint32_t{fake::kNoteOff}
		                                          : uint32_t{fake::kNoteReset});
		return Status::Ok;
	}
	Expected<uint64_t> time(bool, uint64_t) override { return {Status::Ok, 1'800'000'000}; }

	void fill(const DmaRegion& m) const // the device, again and again
	{
		const uint64_t at = m.device(0);
		r_.write<AddressLow>(static_cast<uint32_t>(at));
		r_.write<AddressHigh>(static_cast<uint32_t>(at >> 32));
		r_.write<LengthWord>(4096U);
		r_.write<RunWord>(1U);
	}

	Device<SysPlatform>* d_ = nullptr;
	Mmio<SysPlatform, 0x100> r_;
	ProviderServer server_{*this};
	uint64_t bell_ = 0;
	uint32_t events_ = 0, level_ = 0;
	GenericServer generic_;
	Pipe pipe_;
	Sectors sectors_;
};

bool Fake::has(kstd::StrView name, uint64_t* value) const
{
	kaos::fdt::Prop p;
	if (d_->tree().prop(d_->instances()[0].tree_offset, "fake", p) != kaos::fdt::Error::Ok) {
		return false;
	}
	kstd::StrView s;
	for (uint32_t at = 0; kaos::fdt::next_string(p, at, s);) {
		if (s == name) {
			return true;
		}
		if (s.size() > name.size() && s.starts_with(name) && s[name.size()] == '=') {
			uint64_t n = 0;
			for (const char c : s.substr(name.size() + 1)) {
				n = n * 10 + static_cast<uint64_t>(c - '0');
			}
			if (value != nullptr) {
				*value = n;
			}
			return true;
		}
	}
	return false;
}

} // namespace

#if defined(KAOS_KCALL_HOOK)
static constinit uint32_t g_left = 0; // system calls until the end; 0: no end
bool kaos_kcall_fails(uint64_t number)
{
	if (g_left != 0 && number != KAOS_SYS_DOMAIN_KILL) {
		g_left--;
		if (g_left == 0) {
			die(7);
		}
	}
	return false;
}
#endif

namespace {

Status Fake::stop_device(Device<SysPlatform>& d)
{
	if (d_ == nullptr) {
		d_ = &d;
		if (const Status s = d.map(r_); s != Status::Ok) {
			return s;
		}
		if (r_.read<IdWord>().word != fake::kId) {
			return Status::NotFound;
		}
#if defined(KAOS_KCALL_HOOK)
		if (has("every-call")) {
			SysPlatform::sleep_until(SysPlatform::now() + 40'000'000'000);
			g_left = r_.read<LifeWord>().word;
		}
#endif
	}
	r_.write<RunWord>(0U);
	return poll_until<SysPlatform>([&] { return r_.read<RunWord>().word == 0; },
	                               SysPlatform::now() + 50'000'000)
	           ? Status::Ok
			   : Status::TimedOut;
}

Status Fake::attach(Device<SysPlatform>& d)
{
	const uint32_t start = d.header().start_number;
	uint64_t n = 0;
	if (has("sized")) {
		generic_.add(0, sectors_);
	} else {
		generic_.add(0, pipe_);
	}
	r_.write<NoteWord>(uint32_t{fake::kNoteStart});
	if ((has("slow", &n) && start > 1) || has("slow-first", &n)) {
		SysPlatform::sleep_until(SysPlatform::now() + n * 1'000'000);
	}
	if (has("fails", &n)) {
		return static_cast<Status>(n);
	}
	if (has("class", &n)) {
		uint64_t nodes = 1, access = KAOS_ACCESS_ALL;
		(void)has("nodes", &nodes);
		(void)has("access", &access);
		for (uint32_t i = 0; i < nodes; i++) {
			const char leaf[] = {'n', static_cast<char>('0' + i), 0};
			const Expected<uint32_t> p =
			    d.publish({.device_class = static_cast<uint32_t>(n),
				           .index = i,
				           .access = static_cast<uint32_t>(access),
				           .leaf = nodes > 1 ? kstd::StrView(leaf) : kstd::StrView(),
				           .vendor = "KaOS",
				           .model = "Fake",
				           .serial = "0001"});
			if (!p) {
				return p.status;
			}
		}
	}
	if (has("card")) {
		const Status s = d.gpio("cd").events(d.loop, 3, [this] {
			events_++;
			level_ = static_cast<uint32_t>(d_->gpio("cd").get().value);
		});
		if (s != Status::Ok) {
			return s;
		}
	}
	if (!d.lines().empty()) { // of a provider: the line says that a level has changed
		const Expected<SysLine> line = d.line();
		if (!line) {
			return line.status;
		}
		const Status s = d.loop.on(line.value, [this](uint64_t, bool& cause) {
			cause = r_.read<CauseWord>().word != 0;
			r_.write<CauseWord>(1U);
			if (bell_ != 0) {
				(void)kaos::service::kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, bell_);
			}
		});
		if (s != Status::Ok) {
			return s;
		}
	}
	if (has("every-call") || has("runs")) {
		const Expected<DmaRegion> m = d.dma(DmaKind::Buffer, 4096);
		if (!m) {
			return m.status;
		}
		fill(m.value);
	}
	if (has("dies", &n) && start <= n) {
		(void)d.loop.at(SysPlatform::now() + 1'000'000, [] { die(5); });
	}
	return Status::Ok;
}

void Fake::serve(kaos::service::Ask& ask, Client& c)
{
	if ((has("generic") || has("sized")) && generic_.serve(ask, c)) {
		if (!pipe_.empty()) {
			generic_.readable(0);
		}
		if (!pipe_.full()) {
			generic_.writable(0);
		}
		return;
	}
	uint64_t* const w = ask.words;
	const uint64_t a = w[0], b = w[1];
	const auto answer = [&](Status s, uint64_t w1 = 0, uint64_t w2 = 0) {
		w[0] = static_cast<uint64_t>(s);
		w[1] = w1;
		w[2] = w2;
		ask.answer(KAOS_DEV_DONE, 3);
	};
	const auto clock = [&] { return Clock(*d_, &d_->inputs()[a]); };
	switch (ask.tag) {
	case fake::kDie:
		die(8);
	case fake::kSwitch:
		return a < d_->inputs().size() ? answer(clock().enable(b != 0)) : answer(Status::NotFound);
	case fake::kRate: {
		if (a >= d_->inputs().size()) {
			return answer(Status::NotFound);
		}
		const Expected<uint64_t> e = clock().rate();
		return answer(e.status, e.value);
	}
	case fake::kState:
		return answer(Status::Ok, r_.read<StateWord>(static_cast<uint32_t>(a)).word);
	case fake::kSetState:
		r_.write<StateWord>(static_cast<uint32_t>(b), static_cast<uint32_t>(a));
		return answer(Status::Ok);
	case fake::kPublish: {
		uint64_t n = 0;
		(void)has("class", &n);
		const Expected<uint32_t> e = d_->publish({.device_class = static_cast<uint32_t>(n),
		                                          .index = static_cast<uint32_t>(a),
		                                          .access = KAOS_ACCESS_ALL,
		                                          .leaf = "again",
		                                          .vendor = "KaOS",
		                                          .model = "Fake",
		                                          .serial = "0002"});
		return answer(e.status, e.value);
	}
	case fake::kWithdraw:
		return answer(d_->withdraw(static_cast<uint8_t>(a), [](Client&) {}));
	case fake::kMemory:
	case fake::kRun: {
		const Expected<DmaRegion> m =
		    d_->dma(a != 0 ? DmaKind::Shared : DmaKind::Buffer, size_t{3} * 4096);
		if (!m) {
			return answer(m.status);
		}
		if (ask.tag == fake::kRun) {
			fill(m.value);
		}
		kaos_cap_info i{};
		(void)kaos::service::kcall(KAOS_SYS_CAP_INFO, m.value.memory,
		                           reinterpret_cast<uint64_t>(&i));
		return answer(Status::Ok, i.aux1, static_cast<uint64_t>(m.value.upkeep));
	}
	case fake::kHang:
		hang();
	case fake::kWho:
		return answer(Status::Ok, d_->header().start_number, c.index);
	case fake::kCard:
		return answer(Status::Ok, events_, level_);
	default:
		return;
	}
}

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<Fake>();
}
