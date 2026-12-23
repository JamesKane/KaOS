// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/abi/calls.h>
#include <kaos/abi/ipc.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>
#include <kaos/deviceclient/deviceclient.hpp>

namespace kaos::devices {

namespace {
void copy(char* to, size_t most, const uint64_t* from, size_t n)
{
	__builtin_memcpy(to, from, n < most ? n : most);
}
} // namespace

uint32_t Client::call(const Caller& me, uint64_t tag, uint32_t words, uint32_t caps,
                      uint32_t& reply) const
{
	(void)me;
	const kaos_sysret r =
	    kaos_syscall_short(KAOS_SYS_IPC_CALL, manager_, tag, kaos_meta(words, caps), 0, 0);
	reply = r.status == KAOS_OK ? kaos_meta_words(r.r2) : 0;
	return r.status == KAOS_OK                                     ? static_cast<uint32_t>(r.r1)
	       : r.status == KAOS_REVOKED || r.status == KAOS_CANCELED ? uint32_t{KAOS_DEV_NOT_READY}
	                                                               : uint32_t{KAOS_DEV_BAD_REQUEST};
}

uint32_t Client::list(const Caller& me, Cursor& c, NodeRecord& out) const
{
	if (c.over) {
		return KAOS_DEV_NOT_FOUND;
	}
	uint32_t n = 0;
	me.words[0] = c.generation;
	me.words[1] = c.at;
	const uint32_t tag = call(me, KAOS_DEVICES_LIST, 2, 0, n);
	if (tag != KAOS_DEV_DONE) {
		c = {};
		return tag;
	}
	c.generation = me.words[0];
	c.at = me.words[1];
	c.over = c.at == 0;
	if (n < 2 + sizeof(kaos_device_node) / 8) {
		return KAOS_DEV_NOT_FOUND;
	}
	__builtin_memcpy(static_cast<kaos_device_node*>(&out), &me.words[2], sizeof(kaos_device_node));
	return KAOS_DEV_DONE;
}
uint32_t Client::find(const Caller& me, kstd::StrView name, NodeRecord& out) const
{
	for (Cursor c;;) {
		const uint64_t generation = c.generation;
		const uint32_t tag = list(me, c, out);
		if (tag == KAOS_DEV_NOT_READY && generation != 0) {
			continue;
		}
		if (tag != KAOS_DEV_DONE || out.name() == name) {
			return tag;
		}
	}
}
uint32_t Client::open(const Caller& me, uint32_t id, uint32_t access, kaos_handle_t& driver) const
{
	uint32_t n = 0;
	me.words[0] = id;
	me.words[1] = access;
	const uint32_t tag = call(me, KAOS_DEVICES_OPEN, 2, 0, n);
	driver = tag == KAOS_DEV_DONE && n == 2 ? me.words[1] : 0;
	return tag;
}
uint32_t Client::watch(const Caller& me, uint64_t bits, kaos_handle_t ringer,
                       uint64_t& generation) const
{
	uint32_t n = 0;
	me.words[0] = bits;
	me.words[1] = ringer;
	const uint32_t tag = call(me, KAOS_DEVICES_WATCH, 2, 1, n);
	generation = me.words[0];
	return tag;
}
uint32_t Client::session(const Caller& me, uint32_t classes, uint32_t access,
                         kaos_handle_t& badge) const
{
	uint32_t n = 0;
	me.words[0] = me.words[1] = 0;
	me.words[2] = classes;
	me.words[3] = access;
	const uint32_t tag = call(me, KAOS_DEVICES_SESSION, 4, 0, n);
	badge = tag == KAOS_DEV_DONE && n == 1 ? me.words[0] : 0;
	return tag;
}
uint32_t Client::drivers(const Caller& me, uint64_t& at, DriverRecord& out) const
{
	uint32_t n = 0;
	me.words[0] = at;
	const uint32_t tag = call(me, KAOS_DEVICES_DRIVERS, 1, 0, n);
	if (tag != KAOS_DEV_DONE) {
		return tag;
	}
	at = me.words[0];
	out.state = static_cast<uint32_t>(me.words[1]);
	out.why = static_cast<uint32_t>(me.words[2]);
	out.failures = static_cast<uint32_t>(me.words[3]);
	out.start_number = static_cast<uint32_t>(me.words[4]);
	out.path_length = me.words[5] < sizeof out.path ? static_cast<uint32_t>(me.words[5])
	                                                : uint32_t{sizeof out.path};
	copy(out.path, sizeof out.path, &me.words[6], out.path_length);
	return tag;
}
uint32_t Client::trusted(const Caller& me, uint64_t& at, TrustedRecord& out) const
{
	uint32_t n = 0;
	me.words[0] = at;
	const uint32_t tag = call(me, KAOS_DEVICES_TRUSTED, 1, 0, n);
	if (tag != KAOS_DEV_DONE) {
		return tag;
	}
	at = me.words[0];
	out.live = (me.words[1] & 1) != 0;
	out.quarantined = (me.words[1] & 2) != 0;
	out.pages = me.words[2];
	out.lowest = me.words[3];
	out.highest = me.words[4];
	out.length[0] = static_cast<uint8_t>(me.words[5]);
	out.length[1] = static_cast<uint8_t>(me.words[5] >> 8);
	copy(out.text, sizeof out.text, &me.words[6], size_t{out.length[0]} + out.length[1]);
	return tag;
}

} // namespace kaos::devices
