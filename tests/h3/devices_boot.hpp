// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A machine with devices that the test plays, and a boot image with the device_manager and a driver
// for them, programs/fake.cpp (LLD-12.2 §4.9).
#pragma once

#include "init_boot.hpp"
#include "programs/fake.hpp"
#include "support/fdt_builder.hpp"
#include "uart.hpp"
#include "virtio_model.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <kaos/drivertable/drivertable.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace kaos::hosttest {

inline constexpr uint32_t kPages = 8;

// A page of registers for each device; what programs/fake.hpp says of them.
class FakeBoard final : public Board
{
  public:
	struct Note {
		uint32_t page, what;
		friend bool operator==(const Note&, const Note&) = default;
	};
	std::uint64_t read(std::uint64_t pa, std::uint32_t size) override
	{
		const auto page = uint32_t((pa - fake::kFirstPage) / 4096);
		if (const auto v = virtios.find(page); v != virtios.end()) {
			return v->second->read(uint32_t(pa % 4096), size);
		}
		if (const auto u = uarts.find(page); u != uarts.end()) {
			uint64_t v = 0;
			with(page, u->second, [&](Uart& of) { v = of.read(uint32_t(pa % 4096), size); });
			return v;
		}
		const std::scoped_lock l(mu_);
		Device& d = at(pa);
		const auto offset = uint32_t(pa % 4096);
		switch (offset) {
		case fake::kIdAt:
			return fake::kId;
		case fake::kRunAt:
			return d.runs ? 1 : 0;
		case fake::kCauseAt:
			return d.cause;
		case fake::kLifeAt:
			return ++d.lives;
		default:
			return offset >= fake::kStateAt && offset < fake::kStateAt + 64
			           ? d.state[(offset - fake::kStateAt) / 4]
					   : 0;
		}
	}
	void write(std::uint64_t pa, std::uint32_t size, std::uint64_t value) override
	{
		const auto page = uint32_t((pa - fake::kFirstPage) / 4096);
		if (const auto v = virtios.find(page); v != virtios.end()) {
			v->second->write(uint32_t(pa % 4096), uint32_t(value));
			return;
		}
		if (const auto u = uarts.find(page); u != uarts.end()) {
			with(page, u->second,
			     [&](Uart& of) { of.write(uint32_t(pa % 4096), size, uint32_t(value)); });
			return;
		}
		const auto offset = uint32_t(pa % 4096), v = uint32_t(value);
		int line = 0; // raised or lowered with nothing held
		{
			const std::scoped_lock l(mu_);
			Device& d = at(pa);
			switch (offset) {
			case fake::kRunAt:
				d.runs = v != 0 || (sticks && d.state[0] != 0);
				break;
			case fake::kAddressAt:
				d.address = (d.address >> 32 << 32) | v;
				break;
			case fake::kAddressAt + 4:
				d.address = uint32_t(d.address) | uint64_t{v} << 32;
				break;
			case fake::kLengthAt:
				d.length = v;
				break;
			case fake::kCauseAt:
				d.cause = 0;
				line = -1;
				break;
			case fake::kNoteAt:
				notes_.push_back({page, v});
				break;
			default:
				if (offset >= fake::kStateAt && offset < fake::kStateAt + 64) {
					const uint32_t n = (offset - fake::kStateAt) / 4;
					if (n == 2 && d.state[2] != v && d.state[14] == 0) {
						d.cause = 1;
						line = 1;
					}
					d.state[n] = v;
				}
			}
		}
		if (line > 0 && page == line_page) {
			host->raise(page + 1);
		} else if (line < 0 && page == line_page) {
			host->lower(page + 1);
		}
		step();
	}
	// The devices that run write to memory, whatever has become of it.
	void step()
	{
		for (const auto& [page, v] : virtios) {
			v->step();
		}
		std::vector<std::pair<uint64_t, uint32_t>> work;
		{
			const std::scoped_lock l(mu_);
			for (const Device& d : devices_) {
				if (d.runs) {
					work.push_back({d.address, d.length});
				}
			}
		}
		const std::vector<std::byte> bytes(4096, std::byte{0xDD});
		for (const auto& [address, length] : work) {
			host->dma_write(address, bytes.data(), std::min<size_t>(length, bytes.size()));
		}
	}
	std::vector<Note> notes()
	{
		const std::scoped_lock l(mu_);
		return notes_;
	}
	SysHost* host = nullptr;
	std::map<uint32_t, Uart> uarts; // by page; made before the start
	std::map<uint32_t, std::shared_ptr<VirtioModel>> virtios;
	bool sticks = false;      // a device whose word 0 is set does not stop
	uint32_t line_page = ~0U; // the device with an interrupt

	std::string sent(uint32_t page)
	{
		const std::scoped_lock l(mu_);
		return uarts.at(page).sent;
	}

  private:
	template <class F> void with(uint32_t page, Uart& u, F&& f)
	{
		bool line = false;
		{
			const std::scoped_lock l(mu_);
			f(u);
			line = u.line();
		}
		if (line) {
			host->raise(page + 1);
		} else {
			host->lower(page + 1);
		}
	}
	struct Device {
		std::array<uint32_t, 16> state{};
		uint64_t address = 0;
		uint32_t length = 0, cause = 0, lives = 0;
		bool runs = false;
	};
	Device& at(std::uint64_t pa)
	{
		const uint64_t page = (pa - fake::kFirstPage) / 4096;
		if (page >= kPages) {
			std::fprintf(stderr, "FAIL a register at %llx\n", static_cast<unsigned long long>(pa));
			std::abort();
		}
		return devices_[page];
	}
	std::mutex mu_;
	std::array<Device, kPages> devices_;
	std::vector<Note> notes_;
};

// One device of the machine.
struct FakeDevice {
	std::string name{}; // and its driver's
	uint32_t page = 0;  // its phandle is one more
	std::vector<std::string> words{};
	std::vector<std::pair<uint32_t, uint32_t>> clocks{}; // of the device at a page, that one
	std::string extra{};                                 // of its driver's manifest
	bool disabled = false, coherent = true, line = false;
	int card = -1;                              // `cd-gpios`: line 2 of the device at that page
	std::string program = "fake", compatible{}; // else test,<name>
	std::vector<std::pair<std::string, uint32_t>> numbers{};
	std::string clock_name{};
	const Uart* uart = nullptr; // its registers
	std::shared_ptr<VirtioModel> virtio{};
};

class DeviceBoot
{
  public:
	// `flaws`: the controls of this test, as program and name; `client`: what else the table has.
	DeviceBoot(const std::vector<FakeDevice>& devices, const std::string& client,
	           const std::vector<std::pair<std::string, std::string>>& flaws = {},
	           kaos::hosttest::Options more = {}, bool no_reset = false, const Files& files = {})
	{
		const auto name = [&](const std::string& program) {
			for (const auto& [p, f] : flaws) {
				if (p == program && flaw(f)) {
					return std::string(program).append("-").append(f);
				}
			}
			return program;
		};
		Options o = std::move(more);
		o.board = &board_;
		o.devicetree = tree(devices);
		const std::string table = "drivers-" + std::to_string(getpid());
		write_table(devices, name, KAOS_HOST_STUBS "/" + table);
		const std::vector<std::string> also = o.bootfs; // the test's own files
		o.bootfs = {"file system/boot/drivers " + table + " config",
		            "file system/test/" + name("fake") + " " + name("fake") + " exec",
		            "file system/servers/" + name("device_manager") + " " + name("device_manager") +
		                " exec"};
		for (const FakeDevice& d : devices) {
			if (d.uart != nullptr) {
				board_.uarts.emplace(d.page, *d.uart);
			}
			if (d.virtio) {
				d.virtio->source = d.page + 1;
				board_.virtios.emplace(d.page, d.virtio);
			}
			const std::string image =
			    "file system/test/" + name(d.program) + " " + name(d.program) + " exec";
			if (std::find(o.bootfs.begin(), o.bootfs.end(), image) == o.bootfs.end()) {
				o.bootfs.push_back(image);
			}
		}
		for (const FakeDevice& d : devices) {
			board_.line_page = d.line ? d.page : board_.line_page;
		}
		o.bootfs.insert(o.bootfs.end(), also.begin(), also.end());
		const std::string manager =
		    "service device_manager\n\timage system/servers/" + name("device_manager") +
		    "\n\tsignature application/x-vnd.kaos-device_manager\n\tpolicy critical\n"
		    "\tneeds syslog_daemon loader\n\tauthority hardware fixed_high realtime\n"
		    "\tgrant bootfs devicetree platform-report log-ring\n\tfaults init\n\tstop 20\n";
		std::vector<std::string> other;
		if (name("service") != "service") {
			other = {"service", name("service")};
		}
		for (const char* const c : {"one-thread", "calls-client", "exe-unused"}) { // the loader's
			other = flaw(c) ? program("loader", c) : other;
		}
		other = files.other.empty() ? other : files.other;
		boot_.emplace(
		    Servers::syslog(files.on ? "\tuses vfs\n" + files.log : "") +
		        (files.on ? Servers::debug("\tneeds syslog_daemon loader\n\tuses vfs\n") : "") +
		        Servers::loader(
		            std::string("\tneeds syslog_daemon\n") +
		            (client.find("service vfs\n") != std::string::npos ? "\tuses vfs\n" : "")) +
		        manager + client,
		    other, no_reset, std::string{}, o);
		std::filesystem::remove(KAOS_HOST_STUBS "/" + table);
		board_.host = &*boot_;
		for (const auto& [page, v] : board_.virtios) {
			v->host = &*boot_;
		}
		hardware_ = std::thread([this] {
			while (!over_) {
				board_.step();
				std::this_thread::sleep_for(std::chrono::microseconds(200));
			}
		});
	}
	DeviceBoot(const DeviceBoot&) = delete;
	DeviceBoot& operator=(const DeviceBoot&) = delete;
	~DeviceBoot() { stop(); }

	// A client that runs the scenario, as the service `as`.
	static std::string client(const std::string& scenario, const std::string& as = "vfs",
	                          const std::string& more = {})
	{
		return service(as, "run=" + scenario,
		               once_long() + "\tneeds device_manager loader\n" + more);
	}
	// NOLINTNEXTLINE(bugprone-unchecked-optional-access): the constructor fills it
	Boot& host() { return *boot_; }
	FakeBoard& board() { return board_; }
	// The scenario's end, and nothing that the SysHost or a device complains of.
	bool passes(const std::string& scenario)
	{
		host().wait_log("scenario " + scenario + ": ok");
		return ends();
	}
	bool ends()
	{
		stop();
		return fine(host());
	}

  private:
	using Options = kaos::hosttest::Options;
	void stop()
	{
		over_ = true;
		if (hardware_.joinable()) {
			hardware_.join();
		}
	}
	static std::vector<uint8_t> tree(const std::vector<FakeDevice>& devices)
	{
		test::FdtBuilder b;
		b.begin("").u32s("#address-cells", {2}).u32s("#size-cells", {2});
		// A port here is no console: the log would come back from its far end.
		b.begin("chosen").str("bootargs", {""}).end();
		b.begin("soc").u32s("#address-cells", {1}).u32s("#size-cells", {1}).empty("ranges");
		b.u32s("interrupt-parent", {100});
		b.begin("plic").str("compatible", {"riscv,plic0"}).u32s("phandle", {100});
		b.u32s("#interrupt-cells", {1}).empty("interrupt-controller").end();
		for (const FakeDevice& d : devices) {
			const auto at = uint32_t(fake::kFirstPage + uint64_t{d.page} * 4096);
			char name[64];
			(void)std::snprintf(name, sizeof name, "%s@%x", d.name.c_str(), at);
			b.begin(name).str("compatible", {compatible(d)}).u32s("reg", {at, 0x100});
			for (const auto& [n, v] : d.numbers) {
				b.u32s(n, {v});
			}
			if (!d.clock_name.empty()) {
				b.str("clock-names", {d.clock_name});
			}
			b.u32s("phandle", {d.page + 1}).u32s("#clock-cells", {1}).u32s("#gpio-cells", {2});
			b.empty("gpio-controller");
			std::vector<uint8_t> words;
			for (const std::string& w : d.words) {
				words.insert(words.end(), w.begin(), w.end());
				words.push_back(0);
			}
			b.prop("fake", words);
			std::vector<uint8_t> clocks;
			for (const auto& [page, which] : d.clocks) {
				for (const uint32_t v : {page + 1, which}) {
					for (const uint32_t s : {24, 16, 8, 0}) {
						clocks.push_back(uint8_t(v >> s));
					}
				}
			}
			if (!clocks.empty()) {
				b.prop("clocks", clocks);
			}
			if (d.card >= 0) {
				b.u32s("cd-gpios", {uint32_t(d.card) + 1, 2, 0});
			}
			if (d.line) {
				b.u32s("interrupts", {d.page + 1});
			}
			if (d.disabled) {
				b.str("status", {"disabled"});
			}
			if (!d.coherent) {
				b.empty("dma-noncoherent");
			}
			b.end();
		}
		b.end().end();
		return b.finish();
	}
	static std::string compatible(const FakeDevice& d)
	{
		return d.compatible.empty() ? "test," + d.name : d.compatible;
	}
	template <class F>
	static void write_table(const std::vector<FakeDevice>& devices, F&& name,
	                        const std::string& path)
	{
		std::map<std::string, std::string> manifests;
		for (const FakeDevice& d : devices) {
			manifests[d.name] = "driver " + d.name + "\n\timage system/test/" + name(d.program) +
			                    "\n\tmatch compatible " + compatible(d) + "\n" + d.extra;
		}
		std::string text;
		for (const auto& [n, m] : manifests) {
			text += m;
		}
		const auto b = std::make_unique<drivertable::Builder>();
		drivertable::Error e;
		std::vector<uint64_t> out(KAOS_DRIVERS_SIZE_MAX / 8);
		const uint32_t n = drivertable::parse({text.data(), text.size()}, "test", *b, e)
		                       ? b->finish(std::as_writable_bytes(std::span(out)), e)
		                       : 0;
		if (n == 0) {
			std::fprintf(stderr, "FAIL the manifests, line %u: %s\n", e.line, e.text);
			std::abort();
		}
		std::ofstream(path, std::ios::binary)
		    .write(reinterpret_cast<const char*>(out.data()), std::streamsize(n));
	}
	FakeBoard board_;
	std::optional<Boot> boot_;
	std::atomic<bool> over_ = false;
	std::thread hardware_;
};

} // namespace kaos::hosttest
