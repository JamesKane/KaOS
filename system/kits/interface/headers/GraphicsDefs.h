/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A colour. P3.kit brings the rest of this header.
 */
#ifndef _GRAPHICS_DEFS_H
#define _GRAPHICS_DEFS_H

#include <SupportDefs.h>

struct B_ABI_PLAIN rgb_color {
	uint8 red = 0;
	uint8 green = 0;
	uint8 blue = 0;
	uint8 alpha = 255;

	constexpr rgb_color& set_to(uint8 r, uint8 g, uint8 b, uint8 a = 255)
	{
		return *this = {r, g, b, a};
	}
	constexpr bool operator==(const rgb_color& other) const = default;
};
constexpr rgb_color make_color(uint8 red, uint8 green, uint8 blue, uint8 alpha = 255)
{
	return {red, green, blue, alpha};
}

#endif /* _GRAPHICS_DEFS_H */
