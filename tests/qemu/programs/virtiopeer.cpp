// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A domain that virtio.cpp grants a line to: its exit code is the status of its ACK.
#include "hw.hpp"
#include "loader.hpp"

using namespace p1;

const char* const p1::kProgram = "virtiopeer";

extern "C" [[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                                     u64 /*others*/)
{
	g_start = start;
	g_support = support;
	exit(op(KAOS_LEASE_OP_ACK, child_words()[0]).status);
}
