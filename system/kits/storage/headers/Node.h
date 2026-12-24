/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * node_ref: a file by its number. BNode comes with the Storage Kit (P2.storage).
 */
#ifndef _NODE_H
#define _NODE_H

#include <SupportDefs.h>

namespace BPrivate {
class Cap;
}

struct B_PUBLIC B_ABI_PLAIN node_ref {
	constexpr node_ref() = default;
	node_ref(dev_t device, ino_t node);
	node_ref(const node_ref& other);
	~node_ref();
	node_ref& operator=(const node_ref& other);

	bool operator==(const node_ref& other) const
	{
		return device == other.device && node == other.node;
	}
	bool operator<(const node_ref& other) const
	{
		return device < other.device || (device == other.device && node < other.node);
	}

	dev_t device = -1;
	ino_t node = -1;
	/* What opens it (LLD-06.2). Null: the numbers grant nothing. */
	BPrivate::Cap* cap = nullptr;
};

#endif /* _NODE_H */
