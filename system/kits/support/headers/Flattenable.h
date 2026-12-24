/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Something that can be written as bytes with a type, and read again.
 */
#ifndef _FLATTENABLE_H
#define _FLATTENABLE_H

#include <SupportDefs.h>

class B_PUBLIC BFlattenable
{
  public:
	virtual bool IsFixedSize() const = 0;
	virtual type_code TypeCode() const = 0;
	virtual ssize_t FlattenedSize() const = 0;
	virtual status_t Flatten(void* buffer, ssize_t size) const = 0;
	virtual bool AllowsTypeCode(type_code code) const;
	/* The bytes may be from anywhere: look at `size` before each of them. */
	virtual status_t Unflatten(type_code code, const void* buffer, ssize_t size) = 0;
	virtual ~BFlattenable();
};

#endif /* _FLATTENABLE_H */
