// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// QEMU's clock: nanoseconds of UTC since 1970 in two words (LLD-05.8 §4.10). The registers and
// their order are those of FreeBSD's sys/dev/goldfish/goldfish_rtc.c.
#include <kaos/driver/run.hpp>

using namespace kaos::driver;

namespace {

using P = SysPlatform;
constexpr uint64_t kSecond = 1'000'000'000;

struct TimeLow : Reg<0x00, uint32_t> {};  // a read keeps the other half for TimeHigh
struct TimeHigh : Reg<0x04, uint32_t> {}; // a write waits for the one of TimeLow
struct AlarmOn : Reg<0x10, uint32_t> {};

class GoldfishRtc final : public ProviderDevice
{
  public:
	Status stop_device(Device<P>& d)
	{
		if (const Status s = d.map(r_); s != Status::Ok) {
			return s;
		}
		r_.write<AlarmOn>(0U);
		return Status::Ok;
	}
	Status attach(Device<P>&) { return Status::Ok; }
	void detach(Device<P>&) {}
	ProviderServer& provider() { return server_; }

	Status check(const Item&) override { return Status::Unsupported; } // it feeds nobody
	Status on(const Item&) override { return Status::Unsupported; }
	Expected<uint64_t> time(bool set, uint64_t seconds) override
	{
		if (set) {
			if (seconds > ~uint64_t{0} / kSecond) {
				return {Status::BadRequest, 0};
			}
			const uint64_t ns = seconds * kSecond;
			r_.write<TimeHigh>(static_cast<uint32_t>(ns >> 32));
			r_.write<TimeLow>(static_cast<uint32_t>(ns));
			return {Status::Ok, seconds};
		}
#ifdef KAOS_RTC_FLAW_HIGH_FIRST
		const uint64_t high = r_.read<TimeHigh>().word, low = r_.read<TimeLow>().word;
#else
		const uint64_t low = r_.read<TimeLow>().word, high = r_.read<TimeHigh>().word;
#endif
		return {Status::Ok, (high << 32 | low) / kSecond};
	}

  private:
	Mmio<P, 0x20> r_;
	ProviderServer server_{*this};
};

} // namespace

int kaos::service::service_main()
{
	return kaos::driver::run<GoldfishRtc>();
}
