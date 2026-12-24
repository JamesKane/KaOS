// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Ports of other teams, and this team's for them (LLD-04.2 §4.11): each write is one call. A writer
// that has to wait sleeps in it, and its token is kept here.
#include "team.hpp"

#include <algorithm>
#include <cstring>
#include <deque>
#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>
#include <kaos/port_ops.h>
#include <sys/uio.h>
#include <unordered_map>

namespace BPrivate {

namespace {

constexpr size_t kInWords = (kCallWords - 2) * sizeof(uint64);
constexpr size_t kMaxWrite = 256 << 10;
constexpr size_t kMaxKept = 64;

// ---- This team's --------------------------------------------------------------------------------

class PortRecord;

struct Exported {
	benaphore lock = BENAPHORE_INITIALIZER;
	std::unordered_map<port_id, Ref<PortRecord>> of;
};
Exported& exported()
{
	static auto* const all = new Exported;
	return *all;
}

uint64 tag_of(status_t status)
{
	return status == B_OK            ? uint64{kDone}
	       : status == B_WOULD_BLOCK ? uint64{kWouldBlock}
	       : status == B_NO_MEMORY   ? uint64{kNoMemory}
	                                 : uint64{kNotFound};
}

class PortRecord final : public Record
{
  public:
	explicit PortRecord(port_id id) : id_(id) {}

	status_t badge(uint64& out)
	{
		const BenaphoreGuard hold(lock_);
		Handle made;
		const status_t status = mint_badge(value, made);
		if (status == B_OK) {
			badges_++;
			out = made.leave();
		}
		return status;
	}
	void gone() override
	{
		{
			const BenaphoreGuard hold(exported().lock);
			const BenaphoreGuard mine(lock_);
			if (--badges_ != 0) {
				return;
			}
			if (const auto found = exported().of.find(id_);
			    found != exported().of.end() && found->second.get() == this) {
				drop_ = std::move(found->second);
				exported().of.erase(found);
			}
		}
		drop_record(value);
		const Ref<PortRecord> last = std::move(drop_);
	}
	uint64 port_write(Letter& letter, uint64 token, bool& later) override
	{
		if (letter.plain() < 2 || letter.caps > 1) {
			return kBadRequest;
		}
		Kept k;
		k.token = token;
		k.code = int32(uint32(letter.words[0]));
		k.until = letter.words[1];
		const auto size = uint32(letter.words[0] >> 32);
		k.bytes.resize(std::min<size_t>(size, kMaxWrite));
		if (letter.caps == 0) {
			if (size > (letter.plain() - 2) * sizeof(uint64)) {
				return kBadRequest;
			}
			std::memcpy(k.bytes.data(), &letter.words[2], size);
		} else {
			const Handle memory = letter.take(0);
			Mapping mapping;
			if (size == 0 || size > kMaxWrite || map_theirs(memory.get(), size, mapping) != B_OK) {
				return kBadRequest;
			}
			std::memcpy(k.bytes.data(), mapping.at(), size);
		}
		const BenaphoreGuard hold(lock_); // room() finds it in the list, or comes before the look
		const bool waits = k.until != kNotAtAll && kept_.size() < kMaxKept;
		const status_t status = !kept_.empty() ? status_t(B_WOULD_BLOCK) : arrive(k, waits);
		if (status == B_WOULD_BLOCK && waits) {
			kept_.push_back(std::move(k));
			later = true;
			return kDone;
		}
		return tag_of(status);
	}
	void room()
	{
		const BenaphoreGuard hold(lock_);
		while (!kept_.empty()) {
			const Kept& first = kept_.front();
			status_t status = B_TIMED_OUT; // who wrote it has been told so
			if (first.until == kForEver || first.until > now_ns() || kTransportFlaws.port_late) {
				status = arrive(first, true);
				if (status == B_WOULD_BLOCK) {
					return;
				}
				const uint64 meta = kaos_meta(0, 0);
				(void)kaos_syscall(KAOS_SYS_IPC_REPLY, first.token, tag_of(status), meta, 0, 0, 0);
			}
			kept_.pop_front();
		}
	}

  private:
	struct Kept {
		uint64 token = 0;
		Deadline until = 0;
		int32 code = 0;
		std::vector<std::byte> bytes;
	};
	status_t arrive(const Kept& k, bool keeps) const
	{
		return __kaos_port_arrive(id_, k.code, k.bytes.data(), k.bytes.size(), keeps);
	}

	const port_id id_;
	benaphore lock_ = BENAPHORE_INITIALIZER;
	uint32 badges_ = 0;
	std::deque<Kept> kept_;
	Ref<PortRecord> drop_;
};

status_t export_port(port_id id, uint64* badge)
{
	status_t status = transport_start();
	if (status != B_OK) {
		return status;
	}
	try {
		const BenaphoreGuard hold(exported().lock);
		Ref<PortRecord>& record = exported().of[id];
		if (!record) {
			auto fresh = Ref<PortRecord>::adopt(new PortRecord(id));
			status = enter_record(BadgeKind::port, fresh);
			if (status == B_OK) {
				record = std::move(fresh);
			}
		}
		if (status == B_OK) {
			status = record->badge(*badge);
		}
		if (!record) {
			exported().of.erase(id);
		}
	} catch (const std::bad_alloc&) {
		status = B_NO_MEMORY;
	}
	return status;
}
void room(port_id id)
{
	Ref<PortRecord> record;
	{
		const BenaphoreGuard hold(exported().lock);
		if (const auto found = exported().of.find(id); found != exported().of.end()) {
			record = found->second;
		}
	}
	if (record) {
		record->room();
	}
}

// ---- Another team's -----------------------------------------------------------------------------

struct RemotePort {
	Handle badge;
};

status_t attach(uint64 badge, void** route)
{
	kaos_cap_info info{};
	if (!facts_of(badge, info) || info.kind != KAOS_KIND_BADGE) {
		return B_BAD_VALUE;
	}
	auto* const port = new (std::nothrow) RemotePort;
	if (port == nullptr) {
		return B_NO_MEMORY;
	}
	port->badge = Handle(badge);
	*route = port;
	return B_OK;
}
void detach(void* route)
{
	delete static_cast<RemotePort*>(route);
}

Deadline deadline_of(uint32 flags, bigtime_t timeout)
{
	if ((flags & B_ABSOLUTE_TIMEOUT) != 0) {
		const bigtime_t base =
		    (flags & B_TIMEOUT_REAL_TIME_BASE) != 0 ? real_time_clock_usecs() : system_time();
		return deadline_in(timeout == B_INFINITE_TIMEOUT ? timeout : timeout - base);
	}
	return (flags & B_RELATIVE_TIMEOUT) != 0 ? deadline_in(timeout) : kForEver;
}

status_t write(void* route, int32 code, const struct iovec* parts, size_t count, uint32 flags,
               bigtime_t timeout)
{
	size_t size = 0;
	for (size_t i = 0; i < count; i++) {
		if (parts[i].iov_len > kMaxWrite - size) {
			return B_BAD_VALUE;
		}
		size += parts[i].iov_len;
	}
	const auto gather = [&](std::byte* to) {
		for (size_t i = 0; i < count; i++) {
			if (parts[i].iov_len != 0) {
				std::memcpy(to, parts[i].iov_base, parts[i].iov_len);
				to += parts[i].iov_len;
			}
		}
	};
	const Deadline until = deadline_of(flags, timeout);
	Letter letter;
	letter.add(uint64(size) << 32 | uint32(code));
	letter.add(until);
	Handle memory;
	Handle readable;
	if (size <= kInWords) {
		gather(reinterpret_cast<std::byte*>(&letter.words[2]));
		letter.count += uint32((size + 7) / 8);
	} else {
		Mapping mapping;
		if (make_memory(size, memory, mapping) != B_OK ||
		    copy_with(memory.get(), kReadOnlyGrant, readable) != B_OK) {
			return B_NO_MEMORY;
		}
		gather(mapping.at());
		letter.add_cap(readable.get());
	}
	const auto& port = *static_cast<const RemotePort*>(route);
	const bool prompt = until == kNotAtAll;
	return status_of(
	    call(port.badge.get(), kPortWrite, letter, prompt ? call_deadline(until) : until, prompt));
}

constinit const port_remote_ops kOps = {
    .export_port = export_port,
    .write = write,
    .attach = attach,
    .detach = detach,
    .room = room,
    .find = nullptr, // the registrar's
};
[[gnu::constructor]] void set_ops()
{
	__kaos_set_port_ops(&kOps);
}

} // namespace

} // namespace BPrivate
