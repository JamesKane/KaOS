// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Ports (LLD-04.4 §4.5), and libbe's part of their road to other teams (§4.6).
#include "../sync/port.hpp"

#include "../signal/interrupt.hpp"
#include "kit.hpp"

#include <kaos/port_ops.h>

namespace kaos::root {

namespace {

using sync::Answer;
using sync::PortMessage;
using sync::Sys;

constexpr int32 kMaxCapacity = 4096;
constexpr size_t kMaxMessage = size_t{64} << 20;

struct PortObject {
	static constexpr Use kUse = kUsesPort;
	static sync::Table<Sys, PortObject> table;
	static void free(PortObject* p);

	sync::Port<Sys> queue;
	void* route = nullptr; // another team's, and libbe's
	uint64_t serial = 0;   // the order of their making
	uint32_t kept = 0;     // libbe keeps a writer's call until there is room
	bool hidden = false;
	char name[B_OS_NAME_LENGTH] = {};
};
constinit sync::Table<Sys, PortObject> PortObject::table;
constinit uint64_t g_serial = 0;
constinit const port_remote_ops* g_ops = nullptr;

const port_remote_ops* ops()
{
	return __atomic_load_n(&g_ops, __ATOMIC_ACQUIRE);
}

void free_all(PortMessage* m)
{
	while (m != nullptr) {
		PortMessage* const next = m->next;
		::free(m);
		m = next;
	}
}
void PortObject::free(PortObject* p)
{
	if (p != nullptr) {
		free_all(p->queue.drain());
		if (p->route != nullptr) {
			ops()->detach(p->route);
		}
		::free(p);
	}
}

port_id make(int32 capacity, const char* name, bool hidden, void* route)
{
	auto* const p = static_cast<PortObject*>(calloc(1, sizeof(PortObject)));
	if (p == nullptr) {
		return B_NO_MEMORY;
	}
	p->queue.init(uint32_t(capacity));
	p->hidden = hidden;
	p->route = route;
	p->serial = __atomic_add_fetch(&g_serial, 1, __ATOMIC_RELAXED);
	copy_name(p->name, name);
	const port_id id = PortObject::table.add(p, [] {
		using Chunk = sync::Table<Sys, PortObject>::Chunk;
		return static_cast<Chunk*>(calloc(1, sizeof(Chunk)));
	});
	if (id == 0) {
		p->route = nullptr; // the caller's still
		PortObject::free(p);
		return B_NO_MORE_PORTS;
	}
	return id;
}

status_t gather(int32 code, thread_id sender, const iovec* parts, size_t count, PortMessage*& out)
{
	size_t size = 0;
	for (size_t i = 0; i < count; i++) {
		if (__builtin_add_overflow(size, parts[i].iov_len, &size)) {
			return B_BAD_VALUE;
		}
	}
	if (size > kMaxMessage) {
		return B_BAD_VALUE;
	}
	auto* const m = static_cast<PortMessage*>(malloc(sizeof(PortMessage) + size));
	if (m == nullptr) {
		return B_NO_MEMORY;
	}
	*m = {.next = nullptr, .sender = sender, .size = size, .code = code};
	auto* to = static_cast<char*>(m->bytes());
	for (size_t i = 0; i < count; i++) {
		if (parts[i].iov_len != 0) {
			memcpy(to, parts[i].iov_base, parts[i].iov_len);
			to += parts[i].iov_len;
		}
	}
	out = m;
	return B_OK;
}

status_t put(port_id id, thread_id sender, int32 code, const iovec* parts, size_t count,
             uint32 flags, bigtime_t timeout)
{
	const InUse<PortObject> p(id);
	if (!p) {
		return B_BAD_PORT_ID;
	}
	if (p->route != nullptr) {
		return ops()->write(p->route, code, parts, count, flags, timeout);
	}
	PortMessage* m = nullptr;
	if (const status_t s = gather(code, sender, parts, count, m); s != B_OK) {
		return s;
	}
	Interrupt how((flags & B_CAN_INTERRUPT) != 0 ? Interrupt::By::Handler : Interrupt::By::Nothing);
	const Answer a = p->queue.write(m, deadline_of(flags, timeout), how);
	if (a != Answer::ok) {
		::free(m);
	}
	return to_status(a, B_BAD_PORT_ID);
}

ssize_t get(port_id id, thread_id* sender, int32* code, void* buffer, size_t size, uint32 flags,
            bigtime_t timeout)
{
	const InUse<PortObject> p(id);
	if (!p) {
		return B_BAD_PORT_ID;
	}
	if (p->route != nullptr) {
		return B_NOT_ALLOWED;
	}
	if (buffer == nullptr && size != 0) {
		return B_BAD_VALUE;
	}
	PortMessage* m = nullptr;
	Interrupt how((flags & B_CAN_INTERRUPT) != 0 ? Interrupt::By::Handler : Interrupt::By::Nothing);
	const Answer a = p->queue.read(m, deadline_of(flags, timeout), how);
	if (a != Answer::ok || m == nullptr) {
		return to_status(a, B_BAD_PORT_ID);
	}
	if (__atomic_load_n(&p->kept, __ATOMIC_SEQ_CST) != 0 &&
	    __atomic_exchange_n(&p->kept, 0, __ATOMIC_SEQ_CST) != 0) {
		ops()->room(id);
	}
	const size_t n = m->size < size ? m->size : size;
	if (n != 0) {
		memcpy(buffer, m->bytes(), n);
	}
	if (code != nullptr) {
		*code = m->code;
	}
	if (sender != nullptr) {
		*sender = m->sender;
	}
	::free(m);
	return ssize_t(n);
}

void tell(PortObject& p, port_id id, port_info* info)
{
	const auto n = p.queue.numbers();
	info->port = id;
	info->team = team_koid();
	memcpy(info->name, p.name, sizeof info->name);
	info->capacity = int32(n.capacity);
	info->queue_count = int32(n.count);
	info->total_count = int32(n.total);
}

} // namespace

void leave_port(int32_t id)
{
	PortObject::free(PortObject::table.leave(id));
}

port_id create_hidden_port(int32 capacity)
{
	return make(capacity, "", true, nullptr);
}
status_t write_from(port_id id, thread_id sender, int32 code, const void* buffer, size_t size)
{
	const iovec part{const_cast<void*>(buffer), size};
	return put(id, sender, code, &part, 1, 0, 0);
}
ssize_t read_with_sender(port_id id, thread_id* sender, int32* code, void* buffer, size_t size)
{
	return get(id, sender, code, buffer, size, 0, 0);
}

} // namespace kaos::root

using namespace kaos::root;

extern "C" {

void __kaos_set_port_ops(const port_remote_ops* with)
{
	__atomic_store_n(&g_ops, with, __ATOMIC_RELEASE);
}

status_t __kaos_port_arrive(port_id id, int32 code, const void* bytes, size_t size, bool keeps)
{
	const InUse<PortObject> p(id);
	if (!p || p->route != nullptr) {
		return B_BAD_PORT_ID;
	}
	const iovec part{const_cast<void*>(bytes), size};
	PortMessage* m = nullptr;
	if (const status_t s = gather(code, 0, &part, 1, m); s != B_OK) {
		return s;
	}
	// The mark first, then the look: the read that makes room after it sees the mark. Only a read
	// takes it away, since another call may have been kept before this one.
	if (keeps) {
		__atomic_store_n(&p->kept, 1, __ATOMIC_SEQ_CST);
	}
	const Answer a = p->queue.write(m, sync::kPoll);
	if (a != Answer::ok) {
		::free(m);
	}
	return to_status(a, B_BAD_PORT_ID);
}

port_id create_port(int32 capacity, const char* name)
{
	return capacity < 1 || capacity > kMaxCapacity ? B_BAD_VALUE
	                                               : make(capacity, name, false, nullptr);
}

port_id find_port(const char* name)
{
	if (name == nullptr) {
		return B_BAD_VALUE;
	}
	port_id found = B_NAME_NOT_FOUND;
	uint64_t oldest = UINT64_MAX;
	port_id id = 0;
	for (uint32_t i = 0; (id = PortObject::table.at(i)) >= 0; i++) {
		if (id == 0) {
			continue;
		}
		const InUse<PortObject> p(id);
		if (p && !p->hidden && p->route == nullptr && p->serial < oldest &&
		    strncmp(p->name, name, sizeof p->name - 1) == 0) {
			oldest = p->serial;
			found = id;
		}
	}
	const port_remote_ops* const o = ops();
	return found < 0 && o != nullptr && o->find != nullptr ? o->find(name) : found;
}

ssize_t read_port(port_id id, int32* code, void* buffer, size_t size)
{
	return get(id, nullptr, code, buffer, size, 0, 0);
}
ssize_t read_port_etc(port_id id, int32* code, void* buffer, size_t size, uint32 flags,
                      bigtime_t timeout)
{
	return get(id, nullptr, code, buffer, size, flags, timeout);
}
status_t write_port(port_id id, int32 code, const void* buffer, size_t size)
{
	return write_port_etc(id, code, buffer, size, 0, 0);
}
status_t write_port_etc(port_id id, int32 code, const void* buffer, size_t size, uint32 flags,
                        bigtime_t timeout)
{
	if (buffer == nullptr && size != 0) {
		return B_BAD_VALUE;
	}
	const iovec part{const_cast<void*>(buffer), size};
	return put(id, this_note().koid, code, &part, 1, flags, timeout);
}
status_t writev_port_etc(port_id id, int32 code, const struct iovec* parts, size_t count,
                         uint32 flags, bigtime_t timeout)
{
	return parts == nullptr && count != 0
	           ? B_BAD_VALUE
			   : put(id, this_note().koid, code, parts, count, flags, timeout);
}

ssize_t port_buffer_size(port_id id)
{
	return port_buffer_size_etc(id, 0, 0);
}
ssize_t port_buffer_size_etc(port_id id, uint32 flags, bigtime_t timeout)
{
	const InUse<PortObject> p(id);
	if (!p || p->route != nullptr) {
		return !p ? B_BAD_PORT_ID : B_NOT_ALLOWED;
	}
	uint64_t size = 0;
	const Answer a = p->queue.look(size, deadline_of(flags, timeout));
	return a == Answer::ok ? ssize_t(size) : to_status(a, B_BAD_PORT_ID);
}
ssize_t port_count(port_id id)
{
	const InUse<PortObject> p(id);
	return !p                    ? B_BAD_PORT_ID
	       : p->route != nullptr ? B_NOT_ALLOWED
	                             : ssize_t(p->queue.numbers().count);
}

status_t close_port(port_id id)
{
	const InUse<PortObject> p(id);
	if (!p || p->route != nullptr) {
		return !p ? B_BAD_PORT_ID : B_NOT_ALLOWED;
	}
	p->queue.close();
	return B_OK;
}
status_t delete_port(port_id id)
{
	const InUse<PortObject> p(id);
	if (!p || !PortObject::table.remove(id)) {
		return B_BAD_PORT_ID;
	}
	p->queue.close();
	if (__atomic_load_n(&p->kept, __ATOMIC_SEQ_CST) != 0) {
		ops()->room(id); // those whose calls are kept are told that it is gone
	}
	return B_OK;
}

status_t set_port_owner(port_id id, team_id team)
{
	const InUse<PortObject> p(id);
	return !p                                              ? B_BAD_PORT_ID
	       : team == B_CURRENT_TEAM || team == team_koid() ? B_OK
	                                                       : B_NOT_ALLOWED;
}

status_t _get_port_info(port_id id, port_info* info, size_t size)
{
	const InUse<PortObject> p(id);
	if (!p || info == nullptr || size != sizeof *info) {
		return !p ? B_BAD_PORT_ID : B_BAD_VALUE;
	}
	if (p->route != nullptr) {
		return B_NOT_ALLOWED;
	}
	tell(*p.operator->(), id, info);
	return B_OK;
}
status_t _get_next_port_info(team_id team, int32* cookie, port_info* info, size_t size)
{
	if (cookie == nullptr || info == nullptr || size != sizeof *info || *cookie < 0) {
		return B_BAD_VALUE;
	}
	if (team != B_CURRENT_TEAM && team != team_koid()) {
		return B_NOT_ALLOWED;
	}
	for (port_id id = 0; (id = PortObject::table.at(uint32_t(*cookie))) >= 0;) {
		++*cookie;
		const InUse<PortObject> p(id);
		if (p && !p->hidden && p->route == nullptr) {
			tell(*p.operator->(), id, info);
			return B_OK;
		}
	}
	return B_BAD_VALUE;
}

port_id port_for_handle(uint64 badge)
{
	const port_remote_ops* const o = ops();
	if (o == nullptr) {
		return B_UNSUPPORTED;
	}
	void* route = nullptr;
	if (const status_t s = o->attach(badge, &route); s != B_OK) {
		return s;
	}
	const port_id id = make(1, "", false, route);
	if (id < 0) {
		o->detach(route);
	}
	return id;
}
status_t get_port_handle(port_id id, uint64* badge)
{
	const InUse<PortObject> p(id);
	const port_remote_ops* const o = ops();
	return !p || p->hidden                           ? B_BAD_PORT_ID
	       : o == nullptr                            ? B_UNSUPPORTED
	       : p->route != nullptr || badge == nullptr ? B_NOT_ALLOWED
	                                                 : o->export_port(id, badge);
}

} // extern "C"
