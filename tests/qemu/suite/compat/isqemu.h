/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* For FreeBSD's tests: whether times may be late. */
#pragma once
#include <stdbool.h>
static inline bool isQEMU(void)
{
	return true;
}
