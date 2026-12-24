/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Between libroot, which has the ports, and libbe, which has the road to other teams (LLD-04.4
 * §4.6). Private: no program uses it.
 */
#ifndef KAOS_PORT_OPS_H
#define KAOS_PORT_OPS_H

#include <OS.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct port_remote_ops {
	/* A badge for a port of this team. */
	status_t (*export_port)(port_id id, uint64* badge);
	status_t (*write)(void* route, int32 code, const struct iovec* parts, size_t count,
	                  uint32 flags, bigtime_t timeout);
	/* The handle is libbe's if it answers B_OK. */
	status_t (*attach)(uint64 badge, void** route);
	void (*detach)(void* route);
	/* There is room in a port, or it is gone, and calls for it are kept. */
	void (*room)(port_id id);
	port_id (*find)(const char* name); /* null: nobody to ask */
} port_remote_ops;

/* NOLINTBEGIN(bugprone-reserved-identifier): names of the system's own */
void __kaos_set_port_ops(const port_remote_ops* ops);
/* Another team's message. B_WOULD_BLOCK: no room; with `keeps`, room() is called when there is. */
status_t __kaos_port_arrive(port_id id, int32 code, const void* bytes, size_t size, bool keeps);
/* NOLINTEND(bugprone-reserved-identifier) */

#ifdef __cplusplus
}
#endif

#endif /* KAOS_PORT_OPS_H */
