// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `virtio.queue` (LLD-05.2 §8): the transport and the split queue against a device written from the
// specification, which takes requests as soon as the index says so and ends them in any order.
#include "../../libs/drivermodel/model_platform.hpp"

#include <algorithm>
#include <kaos/ktest/ktest.hpp>
#include <kaos/virtio/mmio.hpp>
#include <map>
#include <random>

using namespace kaos::test;
using kaos::virtio::Descriptor;
using kaos::virtio::Queue;
using kaos::virtio::Run;
using kaos::virtio::Transport;

namespace {

struct Device final : ModelDevice {
	uint32_t status = 0, select = 0, features_select = 0, num = 0, ready = 0, irq = 0, version = 2;
	uint64_t offered = kaos::virtio::kVersion1 | 0x21, taken = 0;
	uint32_t address[10]{};
	bool sticks = false; // it does not reset

	uint64_t read(uint32_t offset, uint32_t) override
	{
		switch (offset) {
		case 0x00:
			return kaos::virtio::kMagicValue;
		case 0x04:
			return version;
		case 0x08:
			return 2;
		case 0x10:
			return uint32_t(offered >> (32 * features_select));
		case 0x34:
			return select == 0 ? 64 : 0;
		case 0x44:
			return ready;
		case 0x60:
			return irq;
		case 0x70:
			return status;
		default:
			return 0;
		}
	}
	void write(uint32_t offset, uint32_t, uint64_t v) override
	{
		const auto w = uint32_t(v);
		switch (offset) {
		case 0x14:
		case 0x24:
			features_select = w;
			break;
		case 0x20:
			taken |= uint64_t{w} << (32 * features_select);
			break;
		case 0x30:
			select = w;
			break;
		case 0x38:
			num = w;
			break;
		case 0x44:
			ready = w;
			break;
		case 0x64:
			irq &= ~w;
			break;
		case 0x70:
			status = w == 0 && sticks ? status : w;
			break;
		default:
			if (offset >= 0x80 && offset < 0xA8) {
				address[(offset - 0x80) / 4] = w;
			}
		}
	}

	// ---- The queue, from the device's side.
	uint64_t at(uint32_t i) const { return address[i] | uint64_t{address[i + 1]} << 32; }
	uint16_t next = 0, done = 0;
	std::vector<uint16_t> mine;
	std::string wrong;
	// It looks at any moment: called at each access of the driver's to the shared memory.
	void look()
	{
		Model& m = *ModelPlatform::g;
		if ((status & 4) == 0) {
			return;
		}
		while (m.device_read<uint16_t>(at(4) + 2) != next) {
			const auto head = m.device_read<uint16_t>(at(4) + 4 + uint64_t{2} * (next % num));
			next++;
			if (head >= num || std::find(mine.begin(), mine.end(), head) != mine.end()) {
				wrong = "a head that is not free";
				return;
			}
			mine.push_back(head);
		}
	}
	// Ends the `i`th that it has: fills what it may write with its first readable word.
	void end(size_t i)
	{
		Model& m = *ModelPlatform::g;
		const uint16_t head = mine[i];
		mine.erase(mine.begin() + ptrdiff_t(i));
		uint32_t word = 0, wrote = 0, steps = 0;
		for (uint16_t d = head;; steps++) {
			const auto x = m.device_read<Descriptor>(at(0) + uint64_t{16} * d);
			if (steps == num) {
				wrong = "a chain without an end";
				return;
			}
			if ((x.flags & 2) == 0) {
				word = steps == 0 ? m.device_read<uint32_t>(x.address) : word;
			} else {
				for (uint32_t b = 0; b < x.length; b += 4) {
					m.device_write(x.address + b, word);
				}
				wrote += x.length;
			}
			if ((x.flags & 1) == 0) {
				break;
			}
			d = x.next;
		}
		m.device_write(at(8) + 4 + uint64_t{8} * (done % num), uint32_t{head});
		m.device_write(at(8) + 8 + uint64_t{8} * (done % num), wrote);
		m.device_write(at(8) + 2, ++done);
		irq |= 1;
	}
};
} // namespace

KTEST_CASE(virtio, queue)
{
	for (uint32_t seed = 0; seed < 30; seed++) {
		Model model;
		ModelPlatform::g = &model;
		Device device;
		model.windows = {&device};
		model.sizes = {0x200};
		Transport<ModelPlatform> t(
		    Transport<ModelPlatform>::Registers(ModelPlatform::window(0, 0x200).value));
		REQUIRE(t.reset() == Status::Ok && t.device_id() == 2);
		const auto f = t.begin(1);
		CHECK(bool(f) && f.value == (kaos::virtio::kVersion1 | 1) && device.taken == f.value);
		constexpr uint32_t kSize = 16;
		const auto ring =
		    ModelPlatform::dma(0, DmaKind::Shared, Queue<ModelPlatform>::bytes(kSize), {});
		const auto data = ModelPlatform::dma(0, DmaKind::Shared, size_t{8} * 4096, {});
		REQUIRE(bool(ring) && bool(data));
		Queue<ModelPlatform> q;
		q.open(ring.value, kSize);
		CHECK(t.queue(1, q) == Status::Unsupported && t.queue(0, q) == Status::Ok);
		t.start();
		model.looked = [&] { device.look(); };

		std::mt19937 rng(seed);
		std::map<uint32_t, uint32_t> waiting; // token, the words that come back
		uint32_t token = 0, ended = 0;
		const Shared<ModelPlatform, uint32_t> words(data.value, 0, 8 * 1024);
		for (uint32_t step = 0; step < 3000; step++) {
			if (rng() % 2 == 0) {
				const uint32_t place = token % 64, writes = rng() % 4;
				Run r[4] = {{data.value.device(size_t{place} * 512), 4, false}};
				for (uint32_t i = 0; i < writes; i++) {
					r[i + 1] = {data.value.device(size_t{place} * 512 + size_t{128} * (i + 1)), 8,
					            true};
				}
				words.set(place * 128, token ^ 0x5A5A);
				if (waiting.size() == 64 || waiting.contains(token - 64)) {
					token += waiting.contains(token - 64) ? 1 : 0;
					continue;
				}
				const uint32_t room = q.room();
				const Status s = q.add({r, writes + 1}, token);
				CHECK(s == (room >= writes + 1 ? Status::Ok : Status::Busy));
				if (s == Status::Ok) {
					CHECK(q.kick());
					waiting[token++] = writes;
				}
			} else if (!device.mine.empty()) {
				device.end(rng() % device.mine.size());
			}
			uint32_t back = 0, length = 0;
			while (rng() % 3 != 0 && q.completed(back, length)) {
				REQUIRE(waiting.contains(back));
				CHECK(length == waiting[back] * 8);
				if (waiting[back] != 0) {
					CHECK(words.get(back % 64 * 128 + 32) == (back ^ 0x5A5A));
				}
				waiting.erase(back);
				ended++;
			}
			if (!device.wrong.empty()) {
				break;
			}
		}
		CHECK_MSG(device.wrong.empty(), "the device was given what is not whole");
		CHECK(ended > 300 && q.bad() == 0 && model.lost == 0);
		CHECK(t.interrupt().get<kaos::virtio::mmio::InterruptStatus::Used>() && device.irq == 0);
		device.sticks = true;
		CHECK(t.reset() == Status::TimedOut);
		device.version = 1;
		CHECK(t.reset() == Status::Unsupported);
	}
	ModelPlatform::g = nullptr;
}
