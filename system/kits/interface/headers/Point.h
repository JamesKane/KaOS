/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
#ifndef _POINT_H
#define _POINT_H

#include <SupportDefs.h>

class BRect;

class B_PUBLIC B_ABI_PLAIN BPoint
{
  public:
	float x = 0;
	float y = 0;

	constexpr BPoint() = default;
	constexpr BPoint(float x_, float y_) : x(x_), y(y_) {}

	constexpr void Set(float x_, float y_)
	{
		x = x_;
		y = y_;
	}
	void ConstrainTo(BRect rect);
	void PrintToStream() const;

	constexpr BPoint operator-() const { return {-x, -y}; }
	constexpr BPoint operator+(const BPoint& other) const { return {x + other.x, y + other.y}; }
	constexpr BPoint operator-(const BPoint& other) const { return {x - other.x, y - other.y}; }
	constexpr BPoint& operator+=(const BPoint& other) { return *this = *this + other; }
	constexpr BPoint& operator-=(const BPoint& other) { return *this = *this - other; }
	constexpr bool operator==(const BPoint& other) const { return x == other.x && y == other.y; }
};

inline constexpr BPoint B_ORIGIN;

#endif /* _POINT_H */
