// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The intrusive red-black tree of the run queues and timers (LLD-02.5 §3.1). Links are 31-bit
// indices, 0 for none, with the colour in bit 31 of the parent; the root is a word of the owner's.
// `A` finds a node and orders two: static RbLink& link(Idx), static bool less(Idx, Idx).
#pragma once

#include "slots.hpp"

namespace kaos::core::sched {

template <class A> class RbTree
{
  public:
	static Idx min(Idx root) { return end(root, &RbLink::left); }
	static Idx max(Idx root) { return end(root, &RbLink::right); }

	static void insert(Idx& root, Idx n)
	{
		Idx p = 0, at = root;
		bool left = false;
		while (at != 0) {
			p = at;
			left = A::less(n, at);
			at = left ? link(at).left : link(at).right;
		}
		link(n) = {0, 0, p | kRed};
		if (p == 0) {
			root = n;
		} else {
			(left ? link(p).left : link(p).right) = n;
		}
#ifndef KAOS_RB_FLAW_NO_RECOLOUR // the control: the tree is only a tree
		while (n != root && red(parent(n))) {
			p = parent(n);
			const Idx g = parent(p);
			const bool pl = link(g).left == p;
			const Idx uncle = pl ? link(g).right : link(g).left;
			if (red(uncle)) {
				paint(p, false);
				paint(uncle, false);
				paint(g, true);
				n = g;
				continue;
			}
			if (n == (pl ? link(p).right : link(p).left)) {
				rotate(root, p, pl);
				n = p;
				p = parent(n);
			}
			paint(p, false);
			paint(g, true);
			rotate(root, g, !pl);
		}
#endif
		paint(root, false);
	}

	static void erase(Idx& root, Idx n)
	{
		Idx x, xp; // the node that moved up, which may be none, and its parent
		bool black;
		if (link(n).left == 0 || link(n).right == 0) {
			x = link(n).left != 0 ? link(n).left : link(n).right;
			xp = parent(n);
			black = !red(n);
			replace(root, n, x);
		} else {
			const Idx s = min(link(n).right); // the successor takes n's place and colour
			x = link(s).right;
			black = !red(s);
			if (parent(s) == n) {
				xp = s;
			} else {
				xp = parent(s);
				replace(root, s, x);
				link(s).right = link(n).right;
				set_parent(link(s).right, s);
			}
			replace(root, n, s);
			link(s).left = link(n).left;
			set_parent(link(s).left, s);
			paint(s, red(n));
		}
		link(n) = {0, 0, 0};
		if (black) {
			mend(root, x, xp);
		}
	}

	static Idx parent(Idx n) { return link(n).parent_colour & ~kRed; }
	static bool red(Idx n) { return n != 0 && (link(n).parent_colour & kRed) != 0; }

  private:
	static constexpr uint32_t kRed = uint32_t{1} << 31;
	static RbLink& link(Idx n) { return A::link(n); }

	static Idx end(Idx n, uint32_t RbLink::* side)
	{
		while (n != 0 && link(n).*side != 0) {
			n = link(n).*side;
		}
		return n;
	}
	static void paint(Idx n, bool r)
	{
		if (n != 0) {
			link(n).parent_colour = parent(n) | (r ? kRed : 0);
		}
	}
	static void set_parent(Idx n, Idx p)
	{
		if (n != 0) {
			link(n).parent_colour = p | (link(n).parent_colour & kRed);
		}
	}
	// `by` hangs where `n` did.
	static void replace(Idx& root, Idx n, Idx by)
	{
		const Idx p = parent(n);
		if (p == 0) {
			root = by;
		} else {
			(link(p).left == n ? link(p).left : link(p).right) = by;
		}
		set_parent(by, p);
	}
	// `n` goes down to the left (or right), and its other child takes its place.
	static void rotate(Idx& root, Idx n, bool to_left)
	{
		const Idx c = to_left ? link(n).right : link(n).left;
		Idx& inner = to_left ? link(c).left : link(c).right;
		(to_left ? link(n).right : link(n).left) = inner;
		set_parent(inner, n);
		replace(root, n, c);
		inner = n;
		set_parent(n, c);
	}
	// The paths through x are one black node short.
	static void mend(Idx& root, Idx x, Idx p)
	{
		while (x != root && !red(x)) {
			const bool l = link(p).left == x;
			Idx w = l ? link(p).right : link(p).left;
			if (red(w)) {
				paint(w, false);
				paint(p, true);
				rotate(root, p, l);
				w = l ? link(p).right : link(p).left;
			}
			const Idx near = l ? link(w).left : link(w).right;
			Idx far = l ? link(w).right : link(w).left;
			if (!red(near) && !red(far)) {
				paint(w, true);
				x = p;
				p = parent(x);
				continue;
			}
			if (!red(far)) {
				paint(near, false);
				paint(w, true);
				rotate(root, w, !l);
				far = w;
				w = near;
			}
			paint(w, red(p));
			paint(p, false);
			paint(far, false);
			rotate(root, p, l);
			x = root;
		}
		paint(x, false);
	}
};

} // namespace kaos::core::sched
