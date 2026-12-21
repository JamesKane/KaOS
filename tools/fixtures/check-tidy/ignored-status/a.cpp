// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// check-tidy's control: a Status-returning call whose result is dropped. The function is not
// [[nodiscard]], so only the custom kaos-status-ignored check can catch it.

enum class Status { ok, invalid };

Status poke(int x)
{
	return x > 0 ? Status::ok : Status::invalid;
}

void caller()
{
	poke(1);
}
