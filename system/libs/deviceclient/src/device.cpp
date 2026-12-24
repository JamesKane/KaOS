// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <kaos/deviceclient/device.hpp>
#include <kaos/service/service.hpp>

namespace kaos::devices {

using service::kcall;

namespace {
constexpr uint32_t kInline = 224;
constexpr uint64_t kSignalCookie = 1, kBellCookie = 2;
} // namespace

uint32_t Device::call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps,
                      uint32_t& reply) const
{
	(void)me;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, badge_, tag, kaos_meta(words, caps), 0, 0);
	reply = r.status == KAOS_OK ? kaos_meta_words(r.r2) : 0;
	return r.status == KAOS_OK                                     ? static_cast<uint32_t>(r.r1)
	       : r.status == KAOS_REVOKED || r.status == KAOS_CANCELED ? uint32_t{KAOS_DEV_NOT_READY}
	                                                               : uint32_t{KAOS_DEV_BAD_REQUEST};
}

void Device::close()
{
	if (region_ != nullptr) {
		(void)kcall(KAOS_SYS_VM_UNMAP, service::self().startup.slot(KAOS_SLOT_DOMAIN),
		            reinterpret_cast<uint64_t>(region_), region_size_ / 4096);
		region_ = nullptr;
	}
	no_region_ = false;
	service::close(set_);
	service::close(bells_[0]);
	service::close(bells_[1]);
	service::close(signal_);
	service::close(badge_);
}

uint32_t Device::info(const Caller& me, DeviceInfo& out) const
{
	uint32_t n = 0;
	const uint32_t tag = call(me, KAOS_DEV_INFO, 0, 0, n);
	if (tag != KAOS_DEV_DONE) {
		return tag;
	}
	if (n < 4) {
		return KAOS_DEV_IO_ERROR;
	}
	out = {.device_class = static_cast<uint32_t>(me.words[0]),
	       .flags = static_cast<uint32_t>(me.words[1]),
	       .size = me.words[2],
	       .unit = me.words[3]};
	return tag;
}

// The driver may be out of them: then all goes in short calls.
bool Device::region(const Caller& me)
{
	if (region_ != nullptr || no_region_) {
		return region_ != nullptr;
	}
	no_region_ = true;
	uint32_t n = 0;
	if (call(me, KAOS_DEV_REGION, 0, 0, n) != KAOS_DEV_DONE || n != 2) {
		return false;
	}
	const uint64_t size = me.words[0];
	kaos_handle_t memory = me.words[1];
	kaos_cap_info i{};
	(void)kcall(KAOS_SYS_CAP_INFO, memory, reinterpret_cast<uint64_t>(&i));
	// Unsealed, the driver could take it from under us.
	if (size != 0 && size % 4096 == 0 && size <= 1U << 20 && (i.aux1 & KAOS_MEM_SEALED) != 0) {
		const uint64_t at =
		    kcall(KAOS_SYS_VM_MAP, service::self().startup.slot(KAOS_SLOT_DOMAIN), memory, 0,
			      size / 4096, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
		        .r1;
		region_ = reinterpret_cast<std::byte*>(at);
		region_size_ = static_cast<uint32_t>(size);
	}
	service::close(memory);
	no_region_ = region_ == nullptr;
	return region_ != nullptr;
}

uint32_t Device::read(const Caller& me, uint64_t offset, std::span<std::byte> to, uint32_t& count)
{
	count = 0;
	const bool far = to.size() > kInline && region(me);
	const size_t most = far ? region_size_ : kInline;
	const uint64_t length = to.size() < most ? to.size() : most;
	me.words[0] = offset;
	me.words[1] = length;
	me.words[2] = far ? 1 : 0;
	uint32_t n = 0;
	const uint32_t tag = call(me, KAOS_DEV_READ, 3, 0, n);
	if (tag != KAOS_DEV_DONE) {
		return tag;
	}
	const uint64_t got = me.words[0];
	if (n < 1 || got > length || (!far && n != 1 + (got + 7) / 8)) {
		return KAOS_DEV_IO_ERROR; // it does not hold to the protocol
	}
	__builtin_memcpy(to.data(), far ? region_ : reinterpret_cast<const std::byte*>(&me.words[1]),
	                 got);
	count = static_cast<uint32_t>(got);
	return tag;
}

uint32_t Device::write(const Caller& me, uint64_t offset, std::span<const std::byte> from,
                       uint32_t& count)
{
	count = 0;
	const bool far = from.size() > kInline && region(me);
	const size_t most = far ? region_size_ : kInline;
	const uint64_t length = from.size() < most ? from.size() : most;
	__builtin_memcpy(far ? region_ : reinterpret_cast<std::byte*>(&me.words[3]), from.data(),
	                 length);
	me.words[0] = offset;
	me.words[1] = length;
	me.words[2] = far ? 1 : 0;
	uint32_t n = 0;
	const uint32_t tag =
	    call(me, KAOS_DEV_WRITE, 3 + (far ? 0 : static_cast<uint32_t>((length + 7) / 8)), 0, n);
	if (tag != KAOS_DEV_DONE) {
		return tag;
	}
	if (n != 1 || me.words[0] > length) {
		return KAOS_DEV_IO_ERROR;
	}
	count = static_cast<uint32_t>(me.words[0]);
	return tag;
}

uint32_t Device::control(const Caller& me, uint32_t op, std::span<const std::byte> in,
                         std::span<std::byte> out, uint32_t& length) const
{
	length = 0;
	if (in.size() > 216) {
		return KAOS_DEV_BAD_REQUEST;
	}
	me.words[0] = op;
	me.words[1] = in.size();
	__builtin_memcpy(&me.words[2], in.data(), in.size());
	uint32_t n = 0;
	const uint32_t tag =
	    call(me, KAOS_DEV_CONTROL, 2 + static_cast<uint32_t>((in.size() + 7) / 8), 0, n);
	if (tag != KAOS_DEV_DONE) {
		return tag;
	}
	if (n < 1 || me.words[0] > 216 || n != 1 + (me.words[0] + 7) / 8) {
		return KAOS_DEV_IO_ERROR;
	}
	length = static_cast<uint32_t>(me.words[0]);
	__builtin_memcpy(out.data(), &me.words[1], length < out.size() ? length : out.size());
	return tag;
}

uint32_t Device::bells(const Caller& me)
{
	signal_ = kcall(KAOS_SYS_SIGNAL_CREATE).r1;
	set_ = kcall(KAOS_SYS_WAITSET_CREATE).r1;
	bool good =
	    signal_ != 0 && set_ != 0 &&
	    kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, uint32_t{kReadable} | kWritable, kSignalCookie)
	            .status == KAOS_OK;
	kaos_handle_t ringers[2]{};
	for (uint32_t i = 0; i < 2 && good; i++) {
		const kaos_sysret r =
		    kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, signal_, uint64_t{1} << i);
		bells_[i] = r.r1;
		ringers[i] = r.r2;
		good =
		    r.status == KAOS_OK &&
		    kcall(KAOS_SYS_WAITSET_WATCH, set_, bells_[i], KAOS_WS_PEER_GONE, kBellCookie).status ==
		        KAOS_OK;
	}
	uint32_t n = 0, tag = KAOS_DEV_NO_MEMORY;
	if (good) {
		me.words[0] = ringers[0];
		me.words[1] = ringers[1];
		tag = call(me, KAOS_DEV_BELLS, 2, 2, n);
	}
	service::close(ringers[0]); // else the driver's end would not show
	service::close(ringers[1]);
	if (tag != KAOS_DEV_DONE) {
		service::close(set_);
		service::close(bells_[0]);
		service::close(bells_[1]);
		service::close(signal_);
	}
	return tag;
}

uint32_t Device::wait(const Caller& me, uint32_t what, uint64_t until)
{
	if (set_ == 0) {
		return bells(me); // nothing was armed: look again
	}
	for (;;) {
		// Only what is waited for: the other kind's bell stays in the signal for its own wait.
		const kaos_sysret got = kcall(KAOS_SYS_SIGNAL_WAIT, signal_, what, 1 /* no wait */);
		if (got.status == KAOS_OK) {
			return KAOS_DEV_DONE;
		}
		(void)kcall(KAOS_SYS_WAITSET_WATCH, set_, signal_, what, kSignalCookie);
		kaos_wait_event e[3]{};
		const kaos_sysret r =
		    kcall(KAOS_SYS_WAITSET_WAIT, set_, reinterpret_cast<uint64_t>(e), 3, until);
		if (r.status != KAOS_OK) {
			return r.status == KAOS_TIMED_OUT ? uint32_t{KAOS_DEV_WOULD_BLOCK}
			                                  : uint32_t{KAOS_DEV_BAD_REQUEST};
		}
		for (uint64_t i = 0; i < r.r1; i++) {
			if (e[i].cookie == kBellCookie) {
				return KAOS_DEV_NOT_READY; // the driver has ended
			}
		}
	}
}

} // namespace kaos::devices
