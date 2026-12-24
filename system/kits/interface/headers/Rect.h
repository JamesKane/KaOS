/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * A rectangle whose right and bottom edges belong to it, as in BeOS: one pixel has the width 0.
 */
#ifndef _RECT_H
#define _RECT_H

#include <Point.h>
#include <Size.h>

class B_PUBLIC B_ABI_PLAIN BRect
{
  public:
	float left = 0;
	float top = 0;
	float right = -1;
	float bottom = -1;

	constexpr BRect() = default;
	constexpr BRect(float left_, float top_, float right_, float bottom_)
	    : left(left_), top(top_), right(right_), bottom(bottom_)
	{
	}
	constexpr BRect(BPoint left_top, BPoint right_bottom)
	    : BRect(left_top.x, left_top.y, right_bottom.x, right_bottom.y)
	{
	}
	constexpr BRect(BPoint left_top, BSize size)
	    : BRect(left_top, left_top + BPoint(size.width, size.height))
	{
	}
	constexpr BRect(float side) : BRect(0, 0, side - 1, side - 1) {}
	constexpr BRect(float width, float height) : BRect(0, 0, width, height) {}

	constexpr void Set(float left_, float top_, float right_, float bottom_)
	{
		*this = {left_, top_, right_, bottom_};
	}
	void PrintToStream() const;

	constexpr BPoint LeftTop() const { return {left, top}; }
	constexpr BPoint RightBottom() const { return {right, bottom}; }
	constexpr BPoint LeftBottom() const { return {left, bottom}; }
	constexpr BPoint RightTop() const { return {right, top}; }
	constexpr void SetLeftTop(BPoint to)
	{
		left = to.x;
		top = to.y;
	}
	constexpr void SetRightBottom(BPoint to)
	{
		right = to.x;
		bottom = to.y;
	}
	constexpr void SetLeftBottom(BPoint to)
	{
		left = to.x;
		bottom = to.y;
	}
	constexpr void SetRightTop(BPoint to)
	{
		right = to.x;
		top = to.y;
	}

	constexpr BRect& InsetBySelf(float dx, float dy)
	{
		return *this = {left + dx, top + dy, right - dx, bottom - dy};
	}
	constexpr BRect& OffsetBySelf(float dx, float dy)
	{
		return *this = {left + dx, top + dy, right + dx, bottom + dy};
	}
	constexpr BRect& OffsetToSelf(float x, float y) { return OffsetBySelf(x - left, y - top); }
	constexpr BRect& InsetBySelf(BPoint by) { return InsetBySelf(by.x, by.y); }
	constexpr BRect& OffsetBySelf(BPoint by) { return OffsetBySelf(by.x, by.y); }
	constexpr BRect& OffsetToSelf(BPoint to) { return OffsetToSelf(to.x, to.y); }
	constexpr void InsetBy(float dx, float dy) { InsetBySelf(dx, dy); }
	constexpr void InsetBy(BPoint by) { InsetBySelf(by); }
	constexpr void OffsetBy(float dx, float dy) { OffsetBySelf(dx, dy); }
	constexpr void OffsetBy(BPoint by) { OffsetBySelf(by); }
	constexpr void OffsetTo(float x, float y) { OffsetToSelf(x, y); }
	constexpr void OffsetTo(BPoint to) { OffsetToSelf(to); }
	constexpr BRect InsetByCopy(float dx, float dy) const
	{
		return BRect(*this).InsetBySelf(dx, dy);
	}
	constexpr BRect InsetByCopy(BPoint by) const { return BRect(*this).InsetBySelf(by); }
	constexpr BRect OffsetByCopy(float dx, float dy) const
	{
		return BRect(*this).OffsetBySelf(dx, dy);
	}
	constexpr BRect OffsetByCopy(BPoint by) const { return BRect(*this).OffsetBySelf(by); }
	constexpr BRect OffsetToCopy(float x, float y) const { return BRect(*this).OffsetToSelf(x, y); }
	constexpr BRect OffsetToCopy(BPoint to) const { return BRect(*this).OffsetToSelf(to); }

	constexpr bool operator==(const BRect& other) const
	{
		return left == other.left && top == other.top && right == other.right &&
		       bottom == other.bottom;
	}
	constexpr BRect operator&(BRect other) const // what both have; not valid if that is nothing
	{
		return {max_c(left, other.left), max_c(top, other.top), min_c(right, other.right),
		        min_c(bottom, other.bottom)};
	}
	constexpr BRect operator|(BRect other) const // the smallest around both
	{
		return {min_c(left, other.left), min_c(top, other.top), max_c(right, other.right),
		        max_c(bottom, other.bottom)};
	}

	constexpr bool IsValid() const { return left <= right && top <= bottom; }
	constexpr float Width() const { return right - left; }
	constexpr float Height() const { return bottom - top; }
	constexpr int32 IntegerWidth() const { return Up(Width()); }
	constexpr int32 IntegerHeight() const { return Up(Height()); }
	constexpr BSize Size() const { return {Width(), Height()}; }

	constexpr bool Intersects(BRect rect) const
	{
		return IsValid() && rect.IsValid() && (*this & rect).IsValid();
	}
	constexpr bool Contains(BPoint point) const
	{
		return point.x >= left && point.x <= right && point.y >= top && point.y <= bottom;
	}
	constexpr bool Contains(BRect rect) const
	{
		return rect.left >= left && rect.right <= right && rect.top >= top && rect.bottom <= bottom;
	}

  private:
	static constexpr int32 Up(float n) { return int32(n) + (float(int32(n)) < n ? 1 : 0); }
};

#endif /* _RECT_H */
