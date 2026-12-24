// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <Flattenable.h>

BFlattenable::~BFlattenable() = default;

bool BFlattenable::AllowsTypeCode(type_code code) const
{
	return code == TypeCode();
}
