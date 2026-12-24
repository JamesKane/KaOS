/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _ALIGNMENT_H
#define _ALIGNMENT_H

#include <InterfaceDefs.h>

class B_PUBLIC B_ABI_PLAIN BAlignment
{
  public:
	alignment horizontal = B_ALIGN_HORIZONTAL_UNSET;
	vertical_alignment vertical = B_ALIGN_VERTICAL_UNSET;

	constexpr BAlignment() = default;
	constexpr BAlignment(alignment horizontal_, vertical_alignment vertical_)
	    : horizontal(horizontal_), vertical(vertical_)
	{
	}

	constexpr alignment Horizontal() const { return horizontal; }
	constexpr vertical_alignment Vertical() const { return vertical; }
	constexpr void SetHorizontal(alignment to) { horizontal = to; }
	constexpr void SetVertical(vertical_alignment to) { vertical = to; }
	constexpr bool IsHorizontalSet() const { return horizontal != B_ALIGN_HORIZONTAL_UNSET; }
	constexpr bool IsVerticalSet() const { return vertical != B_ALIGN_VERTICAL_UNSET; }
	constexpr bool operator==(const BAlignment& other) const
	{
		return horizontal == other.horizontal && vertical == other.vertical;
	}
};

#endif /* _ALIGNMENT_H */
