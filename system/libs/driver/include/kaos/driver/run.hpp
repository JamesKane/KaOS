// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The life of a driver (LLD-05.2 §4.6). A driver is a class with
//
//   Status stop_device(Device<P>&);        its first call; works in any state of the device, and
//                                          is Ok only if the device has confirmed
//   Status attach(Device<P>&);             then it is ready to serve; it publishes its nodes
//   void   detach(Device<P>&);             after STOP
// and, if it has clients or consumers,
//   void   serve(service::Ask&, Client&);  a client's message; `access` in it is to be checked
//   uint8_t access(uint64_t tag);          what a tag needs, before serve(): KAOS_ACCESS_*
//   void   closed(Client&);
//   ProviderServer& provider();
//   void   badge_gone(uint64_t badge);     of any client, after closed()
//   GenericServer& generic();              for the class in PROBE's answer; or a BlockServer
//
// and its service_main() is `return kaos::driver::run<MyDriver>();`.
#pragma once

#include <kaos/driver/clients.hpp>
#include <kaos/driver/device.hpp>
#include <kaos/driver/provider_server.hpp>

namespace kaos::driver {

// Of the one thread that has both the line and the requests (LLD-03.6 §4.3: a server's receiver).
inline constexpr uint8_t kLoopPriority = 100;

// What run() does that no driver's type matters for.
class Life
{
  public:
	explicit Life(Part& part) : part_(part) {}
	bool open();                               // the endpoint
	int failed(Status s, uint32_t detail = 0); // the exit code
	Status attached();
	kaos_handle_t endpoint() const { return endpoint_; }
	void provider(ProviderServer& server, service::Ask& ask, bool manager);
	void drain(); // answers what waits with GONE

  private:
	Part& part_;
	kaos_handle_t endpoint_ = 0;
};

template <class D> struct Driver {
	using P = SysPlatform;
	Device<P> device;
	D mine;
};

template <class D> int run()
{
	static Driver<D> d;
	static Life life(d.device);
	Device<SysPlatform>& device = d.device;
	const service::Self& self = service::self();
	if (Status s = device.open(); s != Status::Ok || !life.open() || !device.loop.good()) {
		return life.failed(s != Status::Ok ? s : Status::NoMemory);
	}
	device.endpoint = life.endpoint();
	(void)service::set_priority(kLoopPriority);
	const kaos_handle_t lease = self.named("lease");
	if (lease != 0) {
		if (const Status s =
		        device.platform.open(lease, device.ranges(), device.lines(), device.streams());
		    s != Status::Ok) {
			return life.failed(s);
		}
	}
	// Whoever ran before this one, the firmware too, has left the device as it is. Only what
	// stopped after BEGIN counts.
	uint64_t tokens[SysPlatform::kStreams]{};
	for (uint32_t i = 0; i < device.platform.streams(); i++) {
		tokens[i] = service::kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_STOP_BEGIN, lease,
		                           device.platform.stream_id(i))
		                .r1;
	}
#ifndef KAOS_DRIVER_FLAW_NO_STOP
	if (const Status s = d.mine.stop_device(device); s != Status::Ok) {
#ifndef KAOS_DRIVER_FLAW_PROVED_ANYWAY
		return life.failed(s);
#endif
	}
#endif
	for (uint32_t i = 0; i < device.platform.streams(); i++) {
		(void)service::kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_STOP_PROVED, lease,
		                     device.platform.stream_id(i), tokens[i]);
	}
	if (const Status s = d.mine.attach(device); s != Status::Ok) {
		return life.failed(s);
	}

	static Loop& loop = device.loop;
	(void)loop.on_signal(self.control, KAOS_CONTROL_STOP, [](uint64_t) { loop.stop(); });
	if (lease != 0) {
		(void)loop.on_source(lease, KAOS_WS_QUIESCING, [](uint64_t) { loop.stop(); });
	}
	(void)loop.on_endpoint(life.endpoint(), [](service::Ask& ask) {
		if (ask.kernel) {
			if (ask.tag == KAOS_KMSG_BADGE_GONE) {
				d.device.clients.closed(ask.badge, [](Client& c) {
					if constexpr (requires { d.mine.closed(c); }) {
						d.mine.closed(c);
					}
				});
				if constexpr (requires { d.mine.badge_gone(ask.badge); }) {
					d.mine.badge_gone(ask.badge); // also of one that never said anything
				}
			}
			return;
		}
		if (ask.tag == KAOS_DEV_PROBE) {
			ask.words[0] = KAOS_DEVICE_VERSION;
			if constexpr (requires { d.mine.generic(); }) {
				if (d.mine.generic().probe(ask)) { // the class and its version
					return;
				}
			}
			return ask.answer(KAOS_DEV_DONE, 1);
		}
		const uint64_t kind =
		    ask.badge >> KAOS_DEVICE_BADGE_KIND_SHIFT & KAOS_DEVICE_BADGE_KIND_MASK;
		if (kind == KAOS_DEVICE_CLIENT) {
			if constexpr (requires(Client& c) { d.mine.serve(ask, c); }) {
				const Expected<Client*> c = d.device.clients.of(ask.badge, D::access(ask.tag));
				if (!c) {
					return ask.answer(static_cast<uint64_t>(c.status));
				}
				return d.mine.serve(ask, *c.value);
			}
		} else {
			if constexpr (requires { d.mine.provider(); }) {
				life.provider(d.mine.provider(), ask, kind == KAOS_DEVICE_MANAGER);
			}
		}
	});
	if (const Status s = life.attached(); s != Status::Ok) {
		return life.failed(s);
	}
	loop.run();

	life.drain();
	d.mine.detach(device);
	if (d.mine.stop_device(device) == Status::Ok && lease != 0) {
		(void)service::kcall(KAOS_SYS_LEASE, KAOS_LEASE_OP_DONE, lease);
	}
	return device.failed ? 1 : 0;
}

} // namespace kaos::driver
