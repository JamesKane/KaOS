// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Serial ports of the ns16550 family: a PC's, and those of the SpacemiT K1, whose block comes from
// Intel's XScale (LLD-05.4 §4.3). All the ports in one page. The port that is the machine's console
// has the system log written to it too (§4.5): from where the kernel stopped when this driver took
// its registers.
//
// All of it is in the loop's one thread, so the buffers have no lock.
#include <kaos/devicegraph/stdout.hpp>
#include <kaos/devices/serial.h>
#include <kaos/driver/generic_server.hpp>
#include <kaos/driver/run.hpp>
#include <kaos/logclient/records.hpp>

using namespace kaos::driver;
using kaos::log::Records;

namespace {

using P = SysPlatform;

constexpr uint32_t kIn = 16 * 1024, kOut = 4 * 1024, kPorts = 10; // a page of the K1 has nine
constexpr uint64_t kMs = 1'000'000;

enum Register : uint32_t { // each `reg-shift` further apart
	kData = 0,             // read: received; written: to send. With DLAB the divisor's low half
	kEnable = 1,           // interrupts. With DLAB the high half
	kCause = 2,            // read
	kFifo = 2,             // written
	kFormat = 3,
	kModem = 4,
	kStatus = 5,
	kSignals = 6,
};
enum : uint32_t {
	kEnableReceive = 1 << 0,
	kEnableSend = 1 << 1,
	kEnableErrors = 1 << 2,
	kEnableTimeout = 1 << 4, // K1: a FIFO that stays below its mark
	kEnableUnit = 1 << 6,    // K1: the port itself

	kFifoOn = 1 << 0,
	kFifoEmpty = 1 << 1, // what was received
	kFifoHalf = 2 << 6,

	kFormatTwoStops = 1 << 2,
	kFormatParity = 1 << 3,
	kFormatEven = 1 << 4,
	kFormatBreak = 1 << 6,
	kFormatDivisor = 1 << 7,

	kModemDtr = 1 << 0,
	kModemRts = 1 << 1,
	kModemOut2 = 1 << 3, // on a PC, and the K1, the interrupt goes through it
	kModemAuto = 1 << 5, // RTS and CTS by themselves

	kStatusData = 1 << 0,
	kStatusOverrun = 1 << 1,
	kStatusParity = 1 << 2,
	kStatusFraming = 1 << 3,
	kStatusBreak = 1 << 4,
	kStatusRoom = 1 << 5,                                        // for Chip::load bytes
	kStatusEmpty = 1 << 6,                                       // and the wire quiet
	kStatusByte = kStatusParity | kStatusFraming | kStatusBreak, // of the next byte
};

struct Chip {
	const char* compatible;
	uint8_t load;            // bytes that there is room for when it asks for more
	uint8_t always, receive; // of kEnable
	bool words;              // 32-bit registers, 4 bytes apart, whatever the tree says
	bool all_formats, flow;
	const char* clock; // its input, if the tree has no `clock-frequency`
	const char* model;
};
constexpr Chip kChips[] = {
    {.compatible = "spacemit,k1-uart",
	 .load = 32, // of 64: it asks when half of them are out
#ifdef KAOS_UART_FLAW_NO_UNIT
	 .always = 0,
#else
	 .always = kEnableUnit,
#endif
	 .receive = kEnableReceive | kEnableErrors | kEnableTimeout,
	 .words = true,
	 .all_formats = false,
	 .flow = true,
	 .clock = "core",
	 .model = "K1 UART"},
    {.compatible = "ns16550a",
	 .load = 16,
	 .always = 0,
	 .receive = kEnableReceive | kEnableErrors,
	 .words = false,
	 .all_formats = true,
	 .flow = false,
	 .clock = "",
	 .model = "16550A"},
};

template <uint32_t N> class Bytes
{
  public:
	uint32_t size() const { return size_; }
	uint32_t room() const { return N - size_; }
	void put(uint8_t b)
	{
		data_[(first_ + size_) % N] = b;
		size_++;
	}
	uint8_t take()
	{
		const uint8_t b = data_[first_];
		first_ = (first_ + 1) % N;
		size_--;
		return b;
	}
	void clear() { size_ = 0; }

  private:
	uint8_t data_[N]{};
	uint32_t first_ = 0, size_ = 0;
};

// The system log as the console shows it, a record at a time.
class Console
{
  public:
	bool open(kaos_handle_t ring)
	{
		const uint64_t at =
		    kaos::service::kcall(KAOS_SYS_VM_MAP,
			                     kaos::service::self().startup.slot(KAOS_SLOT_DOMAIN), ring, 0,
			                     KAOS_LOG_PAGES, 0, KAOS_PROT_READ)
		        .r1;
		const void* const pages = reinterpret_cast<const void*>(at);
		if (at == 0 || !records_.open(pages)) {
			return false;
		}
#ifndef KAOS_UART_FLAW_FROM_START
		if (const uint64_t from = records_.console(); from != 0) {
			(void)records_.open(pages, from);
		}
#endif
		on_ = true;
		return true;
	}
	explicit operator bool() const { return on_; }

	// Its next byte, or -1. `open`: what a client wrote last did not end its line.
	int next(bool& open)
	{
		if (at_ == end_ && !(on_ && fill(open))) {
			return -1;
		}
		return static_cast<uint8_t>(text_[at_++]);
	}
	// In the middle of a line whose rest should come soon: a line can take several records.
	bool inside() const { return at_ != end_ || (part_ && P::now() < until_); }
	// A client's bytes are next: true if a line of the log has to be ended first, by next().
	bool ends_line()
	{
		if (!part_) {
			return false;
		}
		part_ = false;
		at_ = end_ = 0;
		put('\r');
		put('\n');
		return true;
	}

  private:
	void put(char c) { text_[end_++] = c; }
	bool fill(bool& open)
	{
		at_ = end_ = 0;
		kaos_log_slot s{};
		uint64_t lost = 0;
		switch (records_.next(records_.end(), s, lost)) {
		case Records::Got::Nothing:
			return false;
		case Records::Got::Lost: {
			kaos::service::TextOf<80> t;
			t << (part_ || open ? "\r\n" : "") << "-- console: " << lost
			  << " pieces of the log were lost --\r\n";
			for (const char c : t.view()) {
				put(c);
			}
			part_ = open = false;
			return true;
		}
		case Records::Got::Record:
			break;
		}
		if (s.kind != KAOS_LOG_KIND_TEXT || s.len == 0) {
			return fill(open);
		}
		if (open) {
			put('\r');
			put('\n');
			open = false;
		}
		for (uint32_t i = 0; i < s.len; i++) {
			if (s.text[i] == '\n') {
				put('\r');
			}
			put(s.text[i]);
		}
		part_ = s.text[s.len - 1] != '\n';
		until_ = P::now() + 100 * kMs;
		return true;
	}

	Records records_;
	bool on_ = false, part_ = false;
	uint64_t until_ = 0;
	uint32_t at_ = 0, end_ = 0;
	char text_[2 * KAOS_LOG_TEXT_MAX + 2]{};
};

class Port final : public GenericDevice
{
  public:
	Status open(Device<P>& d, uint32_t instance, GenericServer& server);
	Status start(kaos_handle_t log); // the line and the first interrupts
	void finish();                   // what is still to go out, for a while
	Status quiet() const;            // no interrupts, and the wire is quiet

	Info info() override { return {.device_class = KAOS_DEVICE_SERIAL}; }
	Expected<uint32_t> read(const Client& c, uint64_t, std::span<std::byte> to) override;
	Expected<uint32_t> write(const Client&, uint64_t, std::span<const std::byte> from) override;
	Expected<uint32_t> control(const Client&, uint32_t op, std::span<const std::byte> in,
	                           std::span<std::byte> out) override;
	uint8_t access(uint32_t op) override
	{
		return op == KAOS_SERIAL_GET_LINE || op == KAOS_SERIAL_GET_SIGNALS ||
		               op == KAOS_SERIAL_ERRORS
		           ? 0
			   : op == KAOS_SERIAL_DRAIN ? KAOS_ACCESS_WRITE
				                         : KAOS_ACCESS_CONTROL;
	}
	void left(const Client& c) override { reader_ = reader_ == c.badge ? 0 : reader_; }

	void fired(bool& cause);
	const char* model() const { return chip_->model; }

  private:
	uint32_t get(Register r) const
	{
		const uint32_t at = uint32_t{r} << shift_;
		return width_ == 4 ? regs_.get<uint32_t>(at) : regs_.get<uint8_t>(at);
	}
	void put(Register r, uint32_t v) const
	{
		const uint32_t at = uint32_t{r} << shift_;
		if (width_ == 4) {
			regs_.put<uint32_t>(at, v);
		} else {
			regs_.put<uint8_t>(at, static_cast<uint8_t>(v));
		}
	}
	uint32_t number(kstd::StrView name, uint32_t otherwise) const;
	uint32_t status();
	void receive();
	void send();
	int next();
	int client();
	void enable(bool sending)
	{
		sending_ = sending;
		put(kEnable,
		    uint32_t{chip_->always} | chip_->receive | (sending ? uint32_t{kEnableSend} : 0U));
	}
	uint32_t divisor() const;
	Status set_line(const kaos_serial_line& l);
	void look(); // now and then, for the log
	void drained();

	Device<P>* d_ = nullptr;
	GenericServer* server_ = nullptr;
	const Chip* chip_ = nullptr;
	Mmio<P, 0x40> regs_;
	uint32_t index_ = 0, shift_ = 0, width_ = 1;
	uint64_t clock_ = 0; // Hz, 0: not known
	kaos_serial_line line_{};
	Bytes<kIn> in_;
	Bytes<kOut> out_;
	Console log_;
	uint64_t reader_ = 0; // its badge
	bool sending_ = false, open_ = false, draining_ = false;
	uint32_t held_back_ = 0; // bytes of a client's, by which the log is late
	uint32_t held_ = 0;      // kStatusByte that was read, of a byte that was not
	kaos_serial_errors errors_{};
};

uint32_t Port::number(kstd::StrView name, uint32_t otherwise) const
{
	kaos::fdt::Prop p;
	return d_->tree().prop(d_->instances()[index_].tree_offset, name, p) == kaos::fdt::Error::Ok &&
	               p.len == 4
	           ? kaos::fdt::be32(p.data)
			   : otherwise;
}

Status Port::open(Device<P>& d, uint32_t instance, GenericServer& server)
{
	d_ = &d;
	server_ = &server;
	index_ = instance;
	for (const Chip& c : kChips) {
		if (chip_ == nullptr &&
		    d.tree().compatible(d.instances()[instance].tree_offset, c.compatible)) {
			chip_ = &c;
		}
	}
	if (chip_ == nullptr) {
		return Status::NotFound;
	}
	shift_ = chip_->words ? 2 : number("reg-shift", 0);
	width_ = chip_->words ? 4 : number("reg-io-width", 1);
	if (shift_ > 3 || (width_ != 1 && width_ != 4) || (width_ == 4 && shift_ < 2)) {
		return Status::Unsupported;
	}
	clock_ = number("clock-frequency", 0);
	if (clock_ == 0) {
		// Before the first look at a register: without its clocks the K1's port does not answer.
		const Clock c = d.clock(chip_->clock, instance);
		if (const Status s = c.enable(true); s != Status::Ok && s != Status::NotFound) {
			return s;
		}
		if (const Clock bus = d.clock("bus", instance); bus) {
			if (const Status s = bus.enable(true); s != Status::Ok) {
				return s;
			}
		}
		if (const Reset r = d.reset({}, instance); r) {
			if (const Status s = r.release(); s != Status::Ok) {
				return s;
			}
		}
		const Expected<uint64_t> rate = c.rate();
		clock_ = rate ? rate.value : 0;
	}
	return d.map(regs_, instance);
}

Status Port::quiet() const
{
	put(kEnable, chip_->always);
	for (const uint64_t until = P::now() + 50 * kMs;
	     (get(kStatus) & kStatusEmpty) == 0 && P::now() < until;) {
		P::sleep_until(P::now() + kMs);
	}
	return Status::Ok; // a wire that is held up forever does no harm: nothing here writes to memory
}

uint32_t Port::divisor() const
{
	const uint32_t format = get(kFormat) & ~uint32_t{kFormatDivisor};
	put(kFormat, format | kFormatDivisor);
	const uint32_t n = (get(kData) & 0xFF) | (get(kEnable) & 0xFF) << 8;
	put(kFormat, format);
	return n;
}

Status Port::start(kaos_handle_t log)
{
	// As the firmware left it, if it did use it: a format of 5 bits is what a reset leaves.
	const uint32_t was = divisor(), format = get(kFormat);
	if (was != 0 && (format & 3) != 0) {
		line_ = {.baud = static_cast<uint32_t>(clock_ / 16 / was),
		         .data_bits = static_cast<uint8_t>(5 + (format & 3)),
		         .stop_bits = static_cast<uint8_t>((format & kFormatTwoStops) != 0 ? 2 : 1),
		         .parity =
		             static_cast<uint8_t>((format & kFormatParity) == 0 ? KAOS_SERIAL_NO_PARITY
		                                  : (format & kFormatEven) != 0 ? KAOS_SERIAL_EVEN
		                                                                : KAOS_SERIAL_ODD),
		         .flow = 0,
		         .reserved = {}};
	} else if (const Status s = set_line({.baud = 115'200,
	                                      .data_bits = 8,
	                                      .stop_bits = 1,
	                                      .parity = KAOS_SERIAL_NO_PARITY,
	                                      .flow = 0,
	                                      .reserved = {}});
	           s != Status::Ok) {
		return s;
	}
	put(kFifo, uint32_t{kFifoOn} | kFifoHalf);
	put(kModem, uint32_t{kModemDtr} | kModemRts | kModemOut2);
	const Expected<SysLine> line = d_->line(index_);
	if (!line) {
		return line.status;
	}
	if (const Status s = d_->loop.on(line.value, [this](uint64_t, bool& cause) { fired(cause); });
	    s != Status::Ok) {
		return s;
	}
	if (log != 0 && !log_.open(log)) {
		return Status::IoError;
	}
	enable(false);
	if (log_) {
		look();
	}
	return Status::Ok;
}

void Port::look()
{
	const bool busy = sending_;
	if (!sending_) {
		send();
	}
	// Nothing wakes a reader of the log.
	(void)d_->loop.at(P::now() + (busy || sending_ ? 2 : 20) * kMs, [this] { look(); });
}

uint32_t Port::status()
{
	const uint32_t s = get(kStatus);
	errors_.overrun += (s & kStatusOverrun) != 0 ? 1 : 0;
	held_ |= s & kStatusByte; // reading it has cleared them
	return s;
}

void Port::fired(bool& cause)
{
	cause = false;
	for (uint32_t i = 0; i < 64 && (get(kCause) & 1) == 0; i++) {
		cause = true;
		receive();
		(void)get(kSignals);
		send();
	}
}

void Port::receive()
{
	for (uint32_t i = 0; i < 256 && (status() & kStatusData) != 0; i++) {
		const auto b = static_cast<uint8_t>(get(kData));
		const uint32_t held = held_;
		held_ = 0;
		if ((held & kStatusBreak) != 0) {
			errors_.breaks++; // its byte is none
			continue;
		}
		errors_.parity += (held & kStatusParity) != 0 ? 1 : 0;
		errors_.framing += (held & kStatusFraming) != 0 ? 1 : 0;
		if (in_.room() == 0) {
			errors_.dropped++;
			continue;
		}
		in_.put(b);
	}
	if (in_.size() != 0) {
		server_->readable(index_);
	}
}

// The next byte to go out, or -1. Lines of the log go first, but not into what a client has begun,
// if the rest of it is here: 4 KiB at most.
int Port::next()
{
	if (open_ && out_.size() != 0 && held_back_ < kOut) {
		held_back_++;
		return client();
	}
	held_back_ = 0;
	if (const int b = log_.next(open_); b >= 0) {
		return b;
	}
	if (out_.size() == 0 || log_.inside()) {
		return -1;
	}
	if (log_.ends_line()) {
		return log_.next(open_);
	}
	return client();
}
int Port::client()
{
	const uint8_t b = out_.take();
	open_ = b != '\n';
	return b;
}

void Port::send()
{
	if ((status() & kStatusRoom) == 0) {
		enable(true); // it tells
		return;
	}
	const uint32_t before = out_.size();
	uint32_t n = 0;
	for (; n < chip_->load; n++) {
		const int b = next();
		if (b < 0) {
			break;
		}
		put(kData, static_cast<uint32_t>(b));
	}
	if ((n == chip_->load) != sending_) {
		enable(n == chip_->load);
	}
	if (out_.size() != before && out_.room() >= KAOS_SERIAL_WHOLE) {
		server_->writable(index_);
	}
	if (draining_ && out_.size() == 0) {
		drained();
	}
}

// The chip has no interrupt for a quiet wire.
void Port::drained()
{
	if (out_.size() == 0 && (status() & kStatusEmpty) != 0) {
		draining_ = false;
		server_->writable(index_);
	} else if (out_.size() == 0) {
		draining_ = d_->loop.at(P::now() + kMs, [this] { drained(); });
	}
}

void Port::finish()
{
	for (const uint64_t until = P::now() + 500 * kMs; P::now() < until;) {
		if ((status() & kStatusRoom) == 0) {
			P::sleep_until(P::now() + kMs);
			continue;
		}
		const int b = next();
		if (b < 0) {
			return;
		}
		put(kData, static_cast<uint32_t>(b));
	}
}

Expected<uint32_t> Port::read(const Client& c, uint64_t, std::span<std::byte> to)
{
#ifndef KAOS_UART_FLAW_READERS
	if (reader_ != 0 && reader_ != c.badge) {
		return {Status::Busy, 0};
	}
#endif
	reader_ = c.badge;
	if (in_.size() == 0) {
		return {Status::WouldBlock, 0};
	}
	uint32_t n = 0;
	for (; n < to.size() && in_.size() != 0; n++) {
		to[n] = static_cast<std::byte>(in_.take());
	}
	return {Status::Ok, n};
}

Expected<uint32_t> Port::write(const Client&, uint64_t, std::span<const std::byte> from)
{
	const uint32_t room = out_.room();
	if (room < KAOS_SERIAL_WHOLE) { // so that what a poll says holds for the write after it
		return {Status::WouldBlock, 0};
	}
	const auto n = static_cast<uint32_t>(from.size() < room ? from.size() : room);
	for (const std::byte b : from.first(n)) {
		out_.put(static_cast<uint8_t>(b));
	}
	if (!sending_) {
		send();
	}
	return {Status::Ok, n};
}

Status Port::set_line(const kaos_serial_line& l)
{
	if (l.reserved[0] != 0 || l.reserved[1] != 0 || l.data_bits < 5 || l.data_bits > 8 ||
	    l.stop_bits < 1 || l.stop_bits > 2 || l.parity > KAOS_SERIAL_EVEN || l.baud == 0) {
		return Status::BadRequest;
	}
	const bool flow = l.flow == KAOS_SERIAL_RTS_CTS && chip_->flow;
	if ((l.flow != 0 && !flow) || clock_ == 0 ||
	    (!chip_->all_formats && (l.data_bits < 7 || l.stop_bits != 1)) ||
	    (l.data_bits == 5 && l.stop_bits == 2)) { // that would be one and a half
		return Status::Unsupported;
	}
	const uint64_t n = (clock_ + 8 * uint64_t{l.baud}) / (16 * uint64_t{l.baud});
	if (n == 0 || n > 0xFFFF) {
		return Status::Unsupported;
	}
	const uint64_t real = clock_ / (16 * n);
	[[maybe_unused]] const uint64_t off = real > l.baud ? real - l.baud : l.baud - real;
#ifndef KAOS_UART_FLAW_ANY_RATE
	if (off * 50 > l.baud) {
		return Status::Unsupported;
	}
#endif
	const uint32_t format = (l.data_bits - 5U) |
	                        (l.stop_bits == 2 ? uint32_t{kFormatTwoStops} : 0U) |
	                        (l.parity != 0 ? uint32_t{kFormatParity} : 0U) |
	                        (l.parity == KAOS_SERIAL_EVEN ? uint32_t{kFormatEven} : 0U);
	put(kFormat, format | kFormatDivisor);
	put(kData, static_cast<uint32_t>(n & 0xFF));
	put(kEnable, static_cast<uint32_t>(n >> 8));
	put(kFormat, format);
	const uint32_t modem = get(kModem) & ~uint32_t{kModemAuto};
	put(kModem, modem | (flow ? uint32_t{kModemAuto} : 0U));
	line_ = l;
	line_.baud = static_cast<uint32_t>(real);
	return Status::Ok;
}

Expected<uint32_t> Port::control(const Client&, uint32_t op, std::span<const std::byte> in,
                                 std::span<std::byte> out)
{
	const auto takes = [&](auto& v) {
		if (in.size() != sizeof v) {
			return false;
		}
		__builtin_memcpy(&v, in.data(), sizeof v);
		return true;
	};
	const auto gives = [&](const auto& v) {
		__builtin_memcpy(out.data(), &v, sizeof v);
		return Expected<uint32_t>{Status::Ok, sizeof v};
	};
	constexpr Expected<uint32_t> kBad{Status::BadRequest, 0}, kDone{Status::Ok, 0};
	uint32_t word = 0;
	switch (op) {
	case KAOS_SERIAL_GET_LINE:
		return in.empty() ? gives(line_) : kBad;
	case KAOS_SERIAL_SET_LINE: {
		kaos_serial_line l{};
		const Status s = takes(l) ? set_line(l) : Status::BadRequest;
		return s == Status::Ok ? gives(line_) : Expected<uint32_t>{s, 0};
	}
	case KAOS_SERIAL_GET_SIGNALS: {
		if (!in.empty()) {
			return kBad;
		}
		const uint32_t mine = get(kModem), theirs = get(kSignals);
		word = (mine & 3) | (theirs >> 4 & 1) << 2 | (theirs >> 5 & 1) << 3 |
		       (theirs >> 7 & 1) << 4 | (theirs >> 6 & 1) << 5;
		return gives(word);
	}
	case KAOS_SERIAL_SET_SIGNALS: {
		uint32_t w[2]{};
		if (!takes(w) || ((w[0] | w[1]) & ~3U) != 0) {
			return kBad;
		}
		put(kModem, (get(kModem) & ~w[0]) | (w[0] & w[1]));
		return kDone;
	}
	case KAOS_SERIAL_BREAK:
		if (!takes(word) || word > 1) {
			return kBad;
		}
		put(kFormat, (get(kFormat) & ~uint32_t{kFormatBreak}) | (word != 0 ? kFormatBreak : 0U));
		return kDone;
	case KAOS_SERIAL_DRAIN:
		if (!in.empty()) {
			return kBad;
		}
		if (out_.size() == 0 && (status() & kStatusEmpty) != 0) {
			return kDone;
		}
		if (!draining_) {
			draining_ = true;
			drained();
		}
		return {Status::WouldBlock, 0};
	case KAOS_SERIAL_FLUSH:
		if (!takes(word) || word > 3) {
			return kBad;
		}
		if ((word & KAOS_SERIAL_INPUT) != 0) {
			in_.clear();
			put(kFifo, uint32_t{kFifoOn} | kFifoEmpty | kFifoHalf);
		}
		if ((word & KAOS_SERIAL_OUTPUT) != 0) {
			out_.clear();
		}
		return kDone;
	case KAOS_SERIAL_ERRORS:
		return in.empty() ? gives(errors_) : kBad;
	default:
		return {Status::Unsupported, 0};
	}
}

class Uart16550
{
  public:
	Status stop_device(Device<P>& d)
	{
		if (count_ == 0) {
			if (d.instances().size() > kPorts) {
				return Status::Unsupported;
			}
			for (uint32_t i = 0; i < d.instances().size(); i++) {
				if (const Status s = ports_[i].open(d, i, server_); s != Status::Ok) {
					return s;
				}
				server_.add(i, ports_[i]);
			}
			count_ = static_cast<uint32_t>(d.instances().size());
		}
		for (uint32_t i = 0; i < count_; i++) {
			if (const Status s = ports_[i].quiet(); s != Status::Ok) {
				return s;
			}
		}
		return Status::Ok;
	}
	Status attach(Device<P>& d)
	{
		const kaos_handle_t log = kaos::service::self().named("log-ring");
		uint32_t node = 0;
		const bool console = log != 0 && kaos::devicegraph::stdout_node(d.tree(), node);
		for (uint32_t i = 0; i < count_; i++) {
			const bool here = console && d.instances()[i].tree_offset == node;
			if (const Status s = ports_[i].start(here ? log : 0); s != Status::Ok) {
				return s;
			}
			const Expected<uint32_t> id = d.publish({.device_class = KAOS_DEVICE_SERIAL,
			                                         .index = i,
			                                         .access = KAOS_ACCESS_ALL,
			                                         .instance = i,
			                                         .leaf = "",
			                                         .vendor = "",
			                                         .model = ports_[i].model(),
			                                         .serial = ""});
			if (!id) {
				return id.status;
			}
		}
		return Status::Ok;
	}
	void detach(Device<P>&)
	{
		for (uint32_t i = 0; i < count_; i++) {
			ports_[i].finish();
		}
	}
	static uint8_t access(uint64_t tag) { return GenericServer::access(tag); }
	void serve(kaos::service::Ask& ask, Client& c) { (void)server_.serve(ask, c); }
	void closed(Client& c) { server_.closed(c); }
	GenericServer& generic() { return server_; }

  private:
	GenericServer server_;
	Port ports_[kPorts];
	uint32_t count_ = 0;
};

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<Uart16550>();
}
