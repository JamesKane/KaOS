/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _SIZE_H
#define _SIZE_H

#include <SupportDefs.h>

inline constexpr float B_SIZE_UNSET = -2;
inline constexpr float B_SIZE_UNLIMITED = 1024.0f * 1024 * 1024;

class B_PUBLIC B_ABI_PLAIN BSize
{
  public:
	float width = B_SIZE_UNSET;
	float height = B_SIZE_UNSET;

	constexpr BSize() = default;
	constexpr BSize(float width_, float height_) : width(width_), height(height_) {}

	constexpr float Width() const { return width; }
	constexpr float Height() const { return height; }
	constexpr void Set(float width_, float height_)
	{
		width = width_;
		height = height_;
	}
	constexpr void SetWidth(float to) { width = to; }
	constexpr void SetHeight(float to) { height = to; }
	constexpr int32 IntegerWidth() const { return int32(width); }
	constexpr int32 IntegerHeight() const { return int32(height); }
	constexpr bool IsWidthSet() const { return width != B_SIZE_UNSET; }
	constexpr bool IsHeightSet() const { return height != B_SIZE_UNSET; }
	constexpr bool operator==(const BSize& other) const
	{
		return width == other.width && height == other.height;
	}
};

#endif /* _SIZE_H */
