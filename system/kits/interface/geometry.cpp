// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <Rect.h>
#include <algorithm>
#include <cstdio>

void BPoint::ConstrainTo(BRect rect)
{
	x = std::max(std::min(x, rect.right), rect.left);
	y = std::max(std::min(y, rect.bottom), rect.top);
}
void BPoint::PrintToStream() const
{
	std::printf("BPoint(x:%f, y:%f)\n", double(x), double(y));
}
void BRect::PrintToStream() const
{
	std::printf("BRect(l:%.1f, t:%.1f, r:%.1f, b:%.1f)\n", double(left), double(top), double(right),
	            double(bottom));
}
