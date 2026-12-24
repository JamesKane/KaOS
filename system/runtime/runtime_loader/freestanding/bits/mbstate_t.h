/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * What libc++'s <string_view> wants of a C library, before there is one. runtime_loader uses the
 * view and nothing that these belong to.
 */
#pragma once

typedef struct {
	unsigned word[2];
} mbstate_t;
#define EOF (-1)
