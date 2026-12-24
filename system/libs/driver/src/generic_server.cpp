// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/calls.h>
#include <kaos/abi/rights.h>
#include <kaos/driver/generic_server.hpp>
#include <kaos/service/service.hpp>

namespace kaos::driver {

using service::Ask;
using service::Hold;
using service::kcall;

namespace {

#ifdef KAOS_GENERIC_FLAW_LENGTH
constexpr uint64_t kFarMax = ~uint64_t{0};
#else
constexpr uint64_t kFarMax = kRegionSize;
#endif
constexpr uint32_t words_of(uint32_t bytes)
{
	return (bytes + 7) / 8;
}
void refuse(Ask& ask, Status s)
{
	ask.answer(static_cast<uint64_t>(s));
}
// The offset and the length for a device with a size: whole units, and no more than there is.
bool cut(const Info& i, uint64_t offset, uint64_t& length)
{
	if (i.size == kNoSize) {
		return true;
	}
	if (offset % i.unit != 0 || length % i.unit != 0) {
		return false;
	}
#ifndef KAOS_GENERIC_FLAW_NO_CUT
	const uint64_t left = offset < i.size ? i.size - offset : 0;
	length = length < left ? length : left;
#endif
	return true;
}

} // namespace

// What the device tells of in the meantime rings at the end, also for the one who has just armed.
class GenericServer::Inside
{
  public:
	explicit Inside(GenericServer& s) : hold_(s.lock_), s_(s)
	{
		__atomic_store_n(&s_.inside_, service::me().words, __ATOMIC_RELAXED);
	}
	~Inside()
	{
		__atomic_store_n(&s_.inside_, nullptr, __ATOMIC_RELAXED);
		for (uint32_t which = 0; which < 2; which++) {
			for (uint32_t i = 0; s_.after_[which] != 0; i++) {
				if ((s_.after_[which] >> i & 1) != 0) {
					s_.after_[which] &= ~(1U << i);
					s_.ring_armed(i, which);
				}
			}
		}
	}
	Inside(const Inside&) = delete;
	Inside& operator=(const Inside&) = delete;

  private:
	const Hold hold_;
	GenericServer& s_;
};

bool GenericServer::serve(Ask& ask, Client& c)
{
	if (ask.tag < KAOS_DEV_INFO || ask.tag > KAOS_DEV_REGION) {
		return false;
	}
	GenericDevice* const d = c.index < kDevices ? devices_[c.index] : nullptr;
	if (d == nullptr) {
		refuse(ask, Status::NotFound);
		return true;
	}
	Session& s = sessions_[c.place];
	s.index = c.index;
	if (ask.caps != 0 && ask.tag != KAOS_DEV_BELLS) { // no op takes one so far
		refuse(ask, Status::BadRequest);
		return true;
	}
	switch (ask.tag) {
	case KAOS_DEV_INFO: {
		const Info i = d->info();
		ask.words[0] = i.device_class;
		ask.words[1] = i.flags;
		ask.words[2] = i.size;
		ask.words[3] = i.unit;
		ask.answer(KAOS_DEV_DONE, 4);
		return true;
	}
	case KAOS_DEV_READ:
		read(ask, c, s, *d);
		return true;
	case KAOS_DEV_WRITE:
		write(ask, c, s, *d);
		return true;
	case KAOS_DEV_CONTROL:
		control(ask, c, s, *d);
		return true;
	case KAOS_DEV_BELLS:
		bells(ask, c, s);
		return true;
	default:
		region(ask, c, s);
		return true;
	}
}

bool GenericServer::probe(Ask& ask) const
{
	const auto index = static_cast<uint8_t>(ask.badge >> KAOS_DEVICE_BADGE_INDEX_SHIFT);
	if ((ask.badge >> KAOS_DEVICE_BADGE_KIND_SHIFT & KAOS_DEVICE_BADGE_KIND_MASK) !=
	        KAOS_DEVICE_CLIENT ||
	    index >= kDevices || devices_[index] == nullptr) {
		return false;
	}
	const Info i = devices_[index]->info();
	ask.words[0] = KAOS_DEVICE_VERSION;
	ask.words[1] = i.device_class;
	ask.words[2] = i.version;
	ask.answer(KAOS_DEV_DONE, 3);
	return true;
}

// One of the device's functions, under the lock; WouldBlock arms the session's bell.
template <class F> Expected<uint32_t> GenericServer::ask_device(Session& s, uint32_t which, F&& f)
{
	return look_and_arm<PlainWorld, Inside>(
	    *this, s.armed[which], s.bell[which] != 0, f,
	    [](const Expected<uint32_t>& r) { return r.status == Status::WouldBlock; });
}

void GenericServer::ring(uint32_t index, uint32_t which)
{
	wrong(index >= kDevices);
	if (__atomic_load_n(&inside_, __ATOMIC_RELAXED) == service::me().words) { // never another's
		after_[which] |= 1U << index;
		return;
	}
	const Hold hold(lock_);
	ring_armed(index, which);
}
void GenericServer::ring_armed(uint32_t index, uint32_t which)
{
	for (Session& s : sessions_) {
		if (s.index == index && disarm<PlainWorld>(s.armed[which])) {
			(void)kcall(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, s.bell[which]);
		}
	}
}

void GenericServer::read(Ask& ask, const Client& c, Session& s, GenericDevice& d)
{
	const uint64_t offset = ask.words[0], flags = ask.words[2];
	uint64_t length = ask.words[1];
	const bool far = flags == 1;
	if (ask.count != 3 || flags > 1 || length > (far ? kRegionSize : kInlineMax) ||
	    (far && s.region == 0) || !cut(d.info(), offset, length)) {
		return refuse(ask, Status::BadRequest);
	}
	std::byte near[kInlineMax];
	const std::span<std::byte> to(far ? regions_[s.region - 1].data : near, length);
	const Expected<uint32_t> r = length == 0 && ask.words[1] != 0 // the end
	                                 ? Expected<uint32_t>{}
	                                 : ask_device(s, 0, [&] { return d.read(c, offset, to); });
	if (!r) {
		return refuse(ask, r.status);
	}
	wrong(r.value > length);
	ask.words[0] = r.value;
	if (!far) {
		__builtin_memcpy(&ask.words[1], near, r.value);
	}
	ask.answer(KAOS_DEV_DONE, 1 + (far ? 0 : words_of(r.value)));
}

void GenericServer::write(Ask& ask, const Client& c, Session& s, GenericDevice& d)
{
	const uint64_t offset = ask.words[0], flags = ask.words[2], asked = ask.words[1];
	uint64_t length = asked;
	const bool far = flags == 1;
	if (ask.count < 3 || flags > 1 || length > (far ? kFarMax : kInlineMax) ||
	    ask.count != 3 + (far ? 0 : words_of(static_cast<uint32_t>(length))) ||
	    (far && s.region == 0) || !cut(d.info(), offset, length)) {
		return refuse(ask, Status::BadRequest);
	}
	__builtin_memcpy(
	    copy_, far ? regions_[s.region - 1].data : reinterpret_cast<std::byte*>(&ask.words[3]),
	    length);
#ifdef KAOS_GENERIC_FLAW_NO_COPY
	const std::span<const std::byte> from(far ? regions_[s.region - 1].data : copy_, length);
#else
	const std::span<const std::byte> from(copy_, length);
#endif
	const Expected<uint32_t> r = length == 0 && asked != 0
	                                 ? Expected<uint32_t>{}
	                                 : ask_device(s, 1, [&] { return d.write(c, offset, from); });
	if (!r) {
		return refuse(ask, r.status);
	}
	wrong(r.value > length);
	ask.words[0] = r.value;
	ask.answer(KAOS_DEV_DONE, 1);
}

void GenericServer::control(Ask& ask, const Client& c, Session& s, GenericDevice& d)
{
	const uint64_t op = ask.words[0], length = ask.words[1];
	if (ask.count < 2 || op > ~uint32_t{0} || length > kControlMax ||
	    ask.count != 2 + words_of(static_cast<uint32_t>(length))) {
		return refuse(ask, Status::BadRequest);
	}
	const uint8_t needs = d.access(static_cast<uint32_t>(op));
	if ((needs & ~uint32_t{c.access}) != 0) {
		return refuse(ask, Status::NotAllowed);
	}
	std::byte in[kControlMax], out[kControlMax];
	__builtin_memcpy(in, &ask.words[2], length);
	const Expected<uint32_t> r = ask_device(s, 1, [&] {
		return d.control(c, static_cast<uint32_t>(op), std::span<const std::byte>(in, length),
		                 std::span<std::byte>(out));
	});
	if (!r) {
		return refuse(ask, r.status);
	}
	wrong(r.value > kControlMax);
	ask.words[0] = r.value;
	__builtin_memcpy(&ask.words[1], out, r.value);
	ask.answer(KAOS_DEV_DONE, 1 + words_of(r.value));
}

void GenericServer::bells(Ask& ask, const Client&, Session& s)
{
	if (ask.count != 2 || ask.caps != 2) {
		return refuse(ask, Status::BadRequest);
	}
	const Hold hold(lock_);
	for (uint32_t i = 0; i < 2; i++) {
		service::close(s.bell[i]);
		s.bell[i] = ask.got[i];
		ask.got[i] = 0;
		s.armed[i] = 0;
	}
	ask.answer(KAOS_DEV_DONE);
}

void GenericServer::region(Ask& ask, const Client& c, Session& s)
{
	constexpr uint64_t kPages = kRegionSize / 4096;
	// INSPECT: a client looks whether it is sealed.
	constexpr uint32_t kRights =
	    uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE | KAOS_RIGHT_INSPECT;
	if (ask.count != 0) {
		return refuse(ask, Status::BadRequest);
	}
	if ((c.access & (uint32_t{KAOS_ACCESS_READ} | KAOS_ACCESS_WRITE)) == 0) {
		return refuse(ask, Status::NotAllowed);
	}
	for (uint32_t i = 0; i < kRegionsMax && s.region == 0; i++) {
		Region& r = regions_[i];
		if (r.memory != 0) {
			continue;
		}
		r.memory = kcall(KAOS_SYS_MEM_CREATE, kPages, KAOS_MEM_EAGER).r1;
		const uint64_t at =
		    r.memory != 0
		        ? kcall(KAOS_SYS_VM_MAP, service::self().startup.slot(KAOS_SLOT_DOMAIN), r.memory,
		                0, kPages, 0, uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE)
		              .r1
		        : 0;
		if (at == 0) {
			service::close(r.memory);
			return refuse(ask, Status::NoMemory);
		}
		(void)kcall(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, r.memory); // else it could shrink under us
		r.data = reinterpret_cast<std::byte*>(at);
		s.region = static_cast<uint8_t>(i + 1);
	}
	if (s.region == 0) {
		return refuse(ask, Status::Limit);
	}
	const kaos_sysret theirs =
	    kcall(KAOS_SYS_CAP_COPY, regions_[s.region - 1].memory, kRights | KAOS_RIGHT_GRANT);
	if (theirs.status != KAOS_OK) {
		return refuse(ask, Status::NoMemory);
	}
	ask.words[0] = kRegionSize;
	ask.give(KAOS_DEV_DONE, theirs.r1, 1);
}

void GenericServer::closed(const Client& c)
{
	Session& s = sessions_[c.place];
	if (GenericDevice* const d = c.index < kDevices ? devices_[c.index] : nullptr; d != nullptr) {
		const Inside in_call(*this);
		d->left(c);
	}
	const Hold hold(lock_);
	for (kaos_handle_t& b : s.bell) {
		service::close(b);
	}
	if (s.region != 0) {
		Region& r = regions_[s.region - 1];
		(void)kcall(KAOS_SYS_VM_UNMAP, service::self().startup.slot(KAOS_SLOT_DOMAIN),
		            reinterpret_cast<uint64_t>(r.data), kRegionSize / 4096);
		service::close(r.memory);
		r = {};
	}
	s = {};
}

} // namespace kaos::driver
