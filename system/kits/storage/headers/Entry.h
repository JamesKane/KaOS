/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * entry_ref: a name in a directory. BEntry comes with the Storage Kit (P2.storage).
 */
#ifndef _ENTRY_H
#define _ENTRY_H

#include <SupportDefs.h>

namespace BPrivate {
class Cap;
}

struct B_PUBLIC B_ABI_PLAIN entry_ref {
	constexpr entry_ref() = default;
	entry_ref(dev_t device, ino_t directory, const char* name);
	entry_ref(const entry_ref& other);
	entry_ref(entry_ref&& other) noexcept;
	~entry_ref();
	entry_ref& operator=(const entry_ref& other);
	entry_ref& operator=(entry_ref&& other) noexcept;

	status_t set_name(const char* to);
	bool operator==(const entry_ref& other) const; /* the numbers and the name */

	dev_t device = -1;
	ino_t directory = -1;
	char* name = nullptr;
	/* What opens it (LLD-06.2). Null: the numbers and the name grant nothing. */
	BPrivate::Cap* cap = nullptr;
};

#endif /* _ENTRY_H */
