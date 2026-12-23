// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include <kaos/devicegraph/graph.hpp>
#include <kaos/devices/device.h>
#include <kaos/devices/provider.h>

namespace kaos::devices {

using fdt::Prop;
using kstd::StrView;
using Ok = fdt::Error;

namespace {

constexpr uint32_t kPage = 4096;
constexpr uint32_t kRangesMax = 32, kLinesMax = 32; // of one part
constexpr uint32_t kInputsMax = kFeedsMax * uint32_t{KAOS_FEED_ITEMS_MAX};
constexpr uint32_t kSpecRanges = 8, kSpecWires = 4, kSpecStreams = 4;
constexpr uint32_t kWindowsMax = 8; // of a reach on its way up; two are kept
constexpr uint32_t kSupplyDepth = 8;

constexpr StrView kControllers[] = {"riscv,plic0", "sifive,plic-1.0.0", "spacemit,k1-plic",
                                    "riscv,aplic"};

bool ends_with(StrView s, StrView tail)
{
	return s.size() > tail.size() && s.substr(s.size() - tail.size()) == tail;
}
bool digits(StrView s, uint32_t& out)
{
	out = 0;
	for (const char c : s) {
		if (c < '0' || c > '9' || out > 999) {
			return false;
		}
		out = out * 10 + uint32_t(c - '0');
	}
	return !s.empty();
}

} // namespace

size_t Graph::space(const fdt::Blob& tree)
{
	// Every record of a part comes from cells of the tree, of four bytes each.
	return kTreeNodesMax * sizeof(Node) + size_t{tree.total_size()} * 8 + size_t{64} * 1024;
}

// What build() does, with what it needs for that alone.
class Graph::Maker
{
  public:
	Maker(Graph& g, ProbeVirtio virtio, std::span<std::byte> memory)
	    : g_(g), tree_(*g.tree_), table_(*g.table_), virtio_(virtio), memory_(memory)
	{
	}
	GraphError run()
	{
		if (const GraphError e = scan(); e != GraphError::Ok) {
			return e;
		}
		number();
		group();
		if (!make_parts()) {
			return GraphError::NoMemory;
		}
		for (uint32_t i = 0; i < g_.part_count_; i++) {
			if (!find_inputs(i)) {
				return GraphError::NoMemory;
			}
		}
		return GraphError::Ok;
	}

  private:
	template <class T> T* take(size_t n)
	{
		const size_t bytes = (n * sizeof(T) + 7) & ~size_t{7};
		if (bytes > memory_.size()) {
			return nullptr;
		}
		T* const at = reinterpret_cast<T*>(memory_.data());
		memory_ = memory_.subspan(bytes);
		return at;
	}
	template <class T> bool keep(std::span<const T>& to, const T* from, uint32_t n)
	{
		T* const at = take<T>(n);
		if (at == nullptr) {
			return false;
		}
		for (uint32_t i = 0; i < n; i++) {
			at[i] = from[i];
		}
		to = {at, n};
		return true;
	}

	Node& node(uint32_t i) { return g_.nodes_[i]; }
	bool has(uint32_t i, StrView name)
	{
		Prop p;
		return prop(i, name, p);
	}
	bool prop(uint32_t i, StrView name, Prop& p)
	{
		return tree_.prop(node(i).at, name, p) == Ok::Ok;
	}
	uint32_t number_of(uint32_t i, StrView name, uint32_t otherwise)
	{
		Prop p;
		uint32_t v = 0;
		return prop(i, name, p) && fdt::read_u32(p, v) ? v : otherwise;
	}
	uint32_t by_phandle(uint32_t phandle)
	{
		for (uint32_t i = 0; phandle != 0 && i < g_.node_count_; i++) {
			if (node(i).phandle == phandle) {
				return i;
			}
		}
		return kNone;
	}

	// ---- §4.1 step 2, §4.2 --------------------------------------------------------------------
	GraphError scan()
	{
		g_.nodes_ = take<Node>(kTreeNodesMax);
		if (g_.nodes_ == nullptr) {
			return GraphError::NoMemory;
		}
		uint32_t above[fdt::FDT_MAX_DEPTH]{};
		bool many = false;
		const fdt::Error e = tree_.walk([&](uint32_t at, uint32_t depth) {
			if (g_.node_count_ == kTreeNodesMax) {
				many = true;
				return false;
			}
			const uint32_t i = above[depth] = g_.node_count_++;
			Node& n = node(i);
			n = {};
			n.at = at;
			n.parent = depth != 0 ? above[depth - 1] : kNone;
			n.phandle = tree_.phandle(at);
			n.driver = n.part = kNone;
			n.okay = tree_.okay(at) && (depth == 0 || node(n.parent).okay);
			match(i);
			return true;
		});
		return e != fdt::Error::Ok ? GraphError::BadTree
		       : many              ? GraphError::TooManyNodes
		                           : GraphError::Ok;
	}
	void match(uint32_t i)
	{
		Node& n = node(i);
		Prop p;
		if (!prop(i, "compatible", p)) {
			return;
		}
		n.compatible = true;
		StrView s;
		for (uint32_t off = 0; n.driver == kNone && fdt::next_string(p, off, s);) {
			drivertable::DriverTable::Hit hit;
			if (s == "virtio,mmio") {
				kaos_device_range r{};
				uint32_t count = 0;
				if (n.okay && virtio_.look != nullptr && ranges(i, &r, 1, count) && count == 1) {
					n.virtio = virtio_.look(virtio_.context, r.base);
				}
				n.compatible = n.virtio != 0; // an empty slot is nothing
				hit = table_.find_virtio(n.virtio);
			} else {
				hit = table_.find(s);
			}
			n.driver = hit.driver;
			n.match = hit.line;
#ifdef KAOS_GRAPH_FLAW_LAST_MATCH
			for (drivertable::DriverTable::Hit more; fdt::next_string(p, off, s);) {
				more = table_.find(s);
				n.driver = more.driver != kNone ? more.driver : n.driver;
			}
#endif
		}
	}

	// `reg`, as the CPU sees it: none if a bus above has addresses of its own. False if it cannot
	// be.
	bool ranges(uint32_t i, kaos_device_range* out, uint32_t most, uint32_t& count)
	{
		count = 0;
		Prop reg;
		if (node(i).parent == kNone || !prop(i, "reg", reg)) {
			return true;
		}
		uint32_t a = 0, s = 0;
		tree_.own_cells(node(node(i).parent).at, a, s);
		if (a == 0 || a > 2 || s == 0 || s > 2) {
			return true;
		}
		for (uint32_t c = 0; (c + a + s) * 4 <= reg.len; c += a + s) {
			kaos_device_range r{};
			(void)fdt::cells(reg, c, a, r.base);
			(void)fdt::cells(reg, c + a, s, r.size);
			if (r.size == 0) {
				continue;
			}
			bool inside = true;
			if (!up(node(i).parent, r, inside)) {
				return false;
			}
			if (!inside) {
				count = 0;
				return true;
			}
			if (r.base + r.size < r.base || count == most) {
				return false;
			}
			out[count++] = r;
		}
		return true;
	}
	// Through `ranges` of `bus` and all above it.
	bool up(uint32_t bus, kaos_device_range& r, bool& inside)
	{
		for (; node(bus).parent != kNone; bus = node(bus).parent) {
			Prop p;
			if (!prop(bus, "ranges", p)) {
				inside = false;
				return true;
			}
			if (p.len == 0) {
				continue;
			}
			uint32_t a = 0, s = 0, pa = 0, ps = 0;
			tree_.own_cells(node(bus).at, a, s);
			tree_.own_cells(node(node(bus).parent).at, pa, ps);
			if (a == 0 || a > 2 || s == 0 || s > 2 || pa == 0 || pa > 2) {
				inside = false;
				return true;
			}
			bool found = false;
			for (uint32_t c = 0; !found && (c + a + pa + s) * 4 <= p.len; c += a + pa + s) {
				uint64_t child = 0, parent = 0, size = 0;
				(void)fdt::cells(p, c, a, child);
				(void)fdt::cells(p, c + a, pa, parent);
				(void)fdt::cells(p, c + a + pa, s, size);
				if (r.base >= child && r.size <= size && r.base - child <= size - r.size) {
					r.base = r.base - child + parent;
					found = true;
				}
			}
			if (!found) {
				return false;
			}
		}
		return true;
	}

	// ---- §4.8: a device's number ---------------------------------------------------------------
	bool serial(uint32_t i)
	{
		return node(i).driver != kNone &&
		       (table_.driver(node(i).driver).classes >> KAOS_DEVICE_SERIAL & 1) != 0;
	}
	void number()
	{
		uint16_t next[KAOS_DRIVERS_MAX]{};
		uint32_t next_port = 0, aliases = 0;
		constexpr uint16_t kUnnamed = 0xFFFF;
		for (uint32_t i = 0; i < g_.node_count_; i++) {
			node(i).number = serial(i)                 ? kUnnamed
			                 : node(i).driver != kNone ? next[node(i).driver]++
			                                           : 0;
		}
		if (tree_.by_path("/aliases", aliases) == Ok::Ok) {
			(void)tree_.each_prop(aliases, [&](StrView name, uint32_t, Prop p) {
				uint32_t n = 0, at = 0;
				StrView path;
				if (name.starts_with("serial") && digits(name.substr(6), n)) {
					next_port = n >= next_port ? n + 1 : next_port;
					if (fdt::as_string(p, path) && tree_.by_path(path, at) == Ok::Ok) {
						const uint32_t i = g_.index_of(at);
						if (i != kNone && serial(i)) {
							node(i).number = uint16_t(n);
						}
					}
				}
				return true;
			});
		}
		for (uint32_t i = 0; i < g_.node_count_; i++) {
			if (serial(i) && node(i).number == kUnnamed) {
				node(i).number = uint16_t(next_port++);
			}
		}
	}

	// ---- §4.1 step 3 ---------------------------------------------------------------------------
	bool share_a_page(uint32_t i, uint32_t j)
	{
#ifdef KAOS_GRAPH_FLAW_PAGES
		return false;
#endif
		kaos_device_range a[kRangesMax], b[kRangesMax];
		uint32_t n = 0, m = 0;
		(void)ranges(i, a, kRangesMax, n);
		(void)ranges(j, b, kRangesMax, m);
		for (uint32_t x = 0; x < n; x++) {
			for (uint32_t y = 0; y < m; y++) {
				if (a[x].base / kPage <= (b[y].base + b[y].size - 1) / kPage &&
				    b[y].base / kPage <= (a[x].base + a[x].size - 1) / kPage) {
					return true;
				}
			}
		}
		return false;
	}
	static constexpr uint32_t kShared = kNone - 1;
	// Leaves the index of its part's first node in each node's `part`; kShared for one that fails.
	void group()
	{
		for (uint32_t i = 0; i < g_.node_count_; i++) {
			Node& n = node(i);
			if (n.driver == kNone || !n.okay) {
				continue;
			}
			n.part = i;
			for (uint32_t j = 0; j < i && n.part != kShared; j++) {
				const uint32_t other = node(j).part;
				if (other == kNone || other == kShared || other == n.part) {
					continue;
				}
				const bool same = node(j).driver == n.driver;
				const bool family = (table_.driver(n.driver).flags & KAOS_DRIVER_FAMILY) != 0;
				if (same && family) {
					join(other, n.part, i);
				} else if (share_a_page(i, j)) {
					if (same) {
						join(other, n.part, i);
					} else {
						n.part = kShared;
					}
				}
			}
		}
	}
	void join(uint32_t a, uint32_t b, uint32_t last)
	{
		const uint32_t to = a < b ? a : b, from = a < b ? b : a;
		for (uint32_t k = 0; k <= last; k++) {
			node(k).part = node(k).part == from ? to : node(k).part;
		}
	}

	bool make_parts()
	{
		uint32_t n = 0;
		for (uint32_t i = 0; i < g_.node_count_; i++) {
			n += node(i).part == i || node(i).part == kShared ? 1 : 0;
		}
		g_.parts_ = take<Part>(n);
		if (g_.parts_ == nullptr) {
			return false;
		}
		for (uint32_t i = 0; i < g_.node_count_; i++) {
			if (node(i).part == i || node(i).part == kShared) {
				if (!make_part(i, node(i).part)) {
					return false;
				}
			}
		}
		// From places to numbers; what has no driver belongs to the nearest above that has one.
		for (uint32_t i = 0; i < g_.node_count_; i++) {
			Node& x = node(i);
			if (x.driver == kNone && x.okay && x.parent != kNone) {
				x.part = node(x.parent).part;
				x.instance = node(x.parent).instance;
			}
		}
		return true;
	}
	bool make_part(uint32_t first, uint32_t leader)
	{
		const uint32_t me = g_.part_count_++;
		Part& p = g_.parts_[me];
		p = Part{};
		p.driver = node(first).driver;
		p.spec.bus_lo = 1; // no bus
		kaos_device_instance in[kPartNodesMax]{};
		kaos_device_range r[kRangesMax]{};
		kaos_device_line l[kLinesMax]{};
		kaos_device_stream s[kSpecStreams]{};
		uint32_t ins = 0, rs = 0, ls = 0, ss = 0;
		uint8_t why = leader == kShared ? uint8_t{KAOS_WHY_SHARED_PAGE} : uint8_t{0};
		const uint32_t last = leader == kShared ? first + 1 : g_.node_count_;
		for (uint32_t i = first; i < last; i++) {
			if (node(i).part != leader || (i != first && node(i).driver != p.driver)) {
				continue;
			}
			node(i).part = kNone - 2 - me; // out of the leaders' way
#ifndef KAOS_GRAPH_FLAW_NO_BOUND
			if (ins == kPartNodesMax) {
				why = KAOS_WHY_TOO_LARGE;
				continue;
			}
#endif
			node(i).instance = uint16_t(ins);
			kaos_device_instance& x = in[ins++];
			x.tree_offset = node(i).at;
			x.match = node(i).match;
			x.number = node(i).number;
			x.data = node(i).virtio;
			x.stream = KAOS_DEVICE_NO_STREAM;
			uint32_t n = 0;
			if (!ranges(i, r + rs, kRangesMax - rs, n)) {
				why = why != 0 ? why : uint8_t{KAOS_WHY_BAD_TREE};
				n = 0;
			}
			x.first_range = uint16_t(rs);
			x.ranges = uint16_t(n);
			rs += n;
			n = 0;
			if (!lines(i, l + ls, kLinesMax - ls, n)) {
				why = why != 0 ? why : uint8_t{KAOS_WHY_BAD_TREE};
				n = 0;
			}
			x.first_line = uint16_t(ls);
			x.lines = uint16_t(n);
			ls += n;
			if ((table_.driver(p.driver).flags & KAOS_DRIVER_DMA) != 0 && x.ranges != 0) {
				const uint64_t id = r[x.first_range].base / kPage;
				if (ss == kSpecStreams || id > ~uint32_t{0}) {
					why = why != 0 ? why : uint8_t{KAOS_WHY_TOO_LARGE};
					continue;
				}
				const bool coherent = is_coherent(i);
				x.stream = uint16_t(ss);
				s[ss] = {.id = id,
				         .flags = coherent ? uint32_t{KAOS_DEVICE_COHERENT} : 0,
				         .reserved = 0};
				kaos_dma_id& d = p.spec.dma[ss++];
				d.flags = coherent ? KAOS_DMA_COHERENT : 0;
				d.first = uint32_t(id);
				d.count = 1;
				if (!reach(i, d)) {
					why = why != 0 ? why : uint8_t{KAOS_WHY_BAD_TREE};
				}
			}
		}
		for (uint32_t i = 0; i < rs; i++) {
			why = add_pages(p.spec, r[i]) || why != 0 ? why : uint8_t{KAOS_WHY_TOO_LARGE};
		}
		for (uint32_t i = 0; i < ls; i++) {
			why = add_wire(p.spec, l[i].source) || why != 0 ? why : uint8_t{KAOS_WHY_TOO_LARGE};
		}
		if (why != 0) {
			p.state = State::Failed;
			p.why = why;
		}
		return keep(p.instances, in, ins) && keep(p.ranges, r, rs) && keep(p.lines, l, ls) &&
		       keep(p.streams, s, ss);
	}

	// Into runs that do not touch, in order; false if it takes one too many.
	template <class T, class V, uint32_t N>
	static bool insert(T (&runs)[N], V T::* at, V T::* n, V first, V count)
	{
		uint32_t used = 0;
		while (used < N && runs[used].*n != 0) {
			used++;
		}
		V end = first + count;
		uint32_t to = 0;
		for (uint32_t i = 0; i < used; i++) { // what touches it becomes part of it
			const V a = runs[i].*at, b = a + runs[i].*n;
			if (a <= end && first <= b) {
				first = a < first ? a : first;
				end = b > end ? b : end;
			} else {
				runs[to++] = runs[i];
			}
		}
		if (to == N) {
			return false;
		}
		for (uint32_t i = to; i < used; i++) {
			runs[i] = {};
		}
		uint32_t place = to;
		for (; place != 0 && runs[place - 1].*at > first; place--) {
			runs[place] = runs[place - 1];
		}
		runs[place].*at = first;
		runs[place].*n = end - first;
		return true;
	}
	static bool add_pages(kaos_lease_spec& s, const kaos_device_range& r)
	{
		static_assert(kSpecRanges == sizeof s.mmio / sizeof *s.mmio);
		uint64_t from = r.base / kPage, n = (r.base + r.size - 1) / kPage - from + 1;
		for (kaos_range& m : s.mmio) {
			m.base /= kPage;
		}
		const bool fits = insert(s.mmio, &kaos_range::base, &kaos_range::pages, from, n);
		for (kaos_range& m : s.mmio) {
			m.base *= kPage;
		}
		return fits;
	}
	static bool add_wire(kaos_lease_spec& s, uint32_t source)
	{
		static_assert(kSpecWires == sizeof s.wires / sizeof *s.wires);
		return insert(s.wires, &kaos_wire::first, &kaos_wire::count, source, uint32_t{1});
	}

	// ---- Interrupts ----------------------------------------------------------------------------
	uint32_t interrupt_parent(uint32_t i)
	{
		for (uint32_t at = i; at != kNone; at = node(at).parent) {
			if (at != i && has(at, "#interrupt-cells")) {
				return at;
			}
			if (const uint32_t p = number_of(at, "interrupt-parent", 0); p != 0) {
				return by_phandle(p);
			}
		}
		return kNone;
	}
	// `fn(controller, cells, count, index, name)` for each interrupt of the node; false: a bad
	// tree.
	template <class Fn> bool each_interrupt(uint32_t i, Fn fn)
	{
		const bool extended = has(i, "interrupts-extended");
		bool good = true;
		(void)tree_.each_prop(node(i).at, [&](StrView name, uint32_t name_off, Prop p) {
			if (!(name == (extended ? "interrupts-extended" : "interrupts"))) {
				return true;
			}
			uint32_t to = extended ? kNone : interrupt_parent(i);
			for (uint32_t c = 0, index = 0; good && c * 4 < p.len; index++) {
				uint64_t v = 0;
				if (extended) {
					to = fdt::cells(p, c++, 1, v) ? by_phandle(uint32_t(v)) : kNone;
				}
				const uint32_t n = to != kNone ? number_of(to, "#interrupt-cells", 0) : 0;
				uint32_t cells[4]{};
				good = n != 0 && n <= 4;
				for (uint32_t k = 0; good && k < n; k++) {
					good = fdt::cells(p, c++, 1, v);
					cells[k] = uint32_t(v);
				}
				good = good && fn(to, cells, n, index, name_off);
			}
			return false;
		});
		return good;
	}
	bool ignored(uint32_t i, StrView property)
	{
		// The driver whose part the node belongs to.
		for (; i != kNone; i = node(i).parent) {
			if (node(i).driver != kNone) {
				return table_.ignores(node(i).driver, property);
			}
		}
		return false;
	}
	bool lines(uint32_t i, kaos_device_line* out, uint32_t most, uint32_t& count)
	{
		return ignored(i, "interrupts") || each_interrupt(i, [&](uint32_t to, const uint32_t* cells,
		                                                         uint32_t n, uint32_t, uint32_t) {
			       if (!tree_.compatible(node(to).at, kControllers)) {
				       return true; // a GPIO block's is an input
			       }
			       if (count == most || cells[0] == 0) {
				       return false;
			       }
			       // One of 1 rising, 2 falling, 4 high, 8 low; a PLIC does not say.
			       const uint32_t type = n > 1 ? cells[1] : 4;
			       out[count++] = {.source = cells[0],
				                   .flags =
				                       ((type & 3) != 0 ? uint32_t{KAOS_DEVICE_LINE_EDGE} : 0) |
				                       ((type & 10) != 0 ? uint32_t{KAOS_DEVICE_LINE_LOW} : 0)};
			       return true;
		       });
	}

	// ---- DMA -----------------------------------------------------------------------------------
	bool is_coherent(uint32_t i)
	{
		for (; i != kNone; i = node(i).parent) {
			if (has(i, "dma-noncoherent")) {
				return false;
			}
			if (has(i, "dma-coherent")) {
				return true;
			}
		}
		return true; // RISC-V's
	}
	struct Window {
		uint64_t lo, hi, offset; // CPU addresses; the device's are `offset` below them
	};
	// The product of `dma-ranges` from the node's parent up.
	bool reach(uint32_t i, kaos_dma_id& out)
	{
		Window w[kWindowsMax] = {{.lo = 0, .hi = ~uint64_t{0}, .offset = 0}};
		uint32_t n = 1;
		for (uint32_t bus = node(i).parent; bus != kNone && node(bus).parent != kNone;
		     bus = node(bus).parent) {
			Prop p;
			if (!prop(bus, "dma-ranges", p) || p.len == 0) {
				continue;
			}
			uint32_t a = 0, s = 0, pa = 0, ps = 0;
			tree_.own_cells(node(bus).at, a, s);
			tree_.own_cells(node(node(bus).parent).at, pa, ps);
			if (a == 0 || a > 2 || s == 0 || s > 2 || pa == 0 || pa > 2) {
				return false;
			}
			Window next[kWindowsMax]{};
			uint32_t m = 0;
			for (uint32_t c = 0; (c + a + pa + s) * 4 <= p.len; c += a + pa + s) {
				uint64_t child = 0, parent = 0, size = 0;
				(void)fdt::cells(p, c, a, child);
				(void)fdt::cells(p, c + a, pa, parent);
				(void)fdt::cells(p, c + a + pa, s, size);
				if (size == 0 || child + (size - 1) < child || parent + (size - 1) < parent) {
					continue;
				}
				for (uint32_t k = 0; k < n; k++) {
					const uint64_t lo = w[k].lo > child ? w[k].lo : child;
					const uint64_t end = child + (size - 1), hi = w[k].hi < end ? w[k].hi : end;
					if (lo <= hi) {
						lowest(next, m,
						       {.lo = lo - child + parent,
						        .hi = hi - child + parent,
						        .offset = w[k].offset + parent - child});
					}
				}
			}
			n = m;
			for (uint32_t k = 0; k < m; k++) {
				w[k] = next[k];
			}
#ifdef KAOS_GRAPH_FLAW_ONE_BUS
			break;
#endif
		}
		out.nwin = uint8_t(n < 2 ? n : 2);
		for (uint32_t k = 0; k < out.nwin; k++) {
			out.win[k] = {.phys_lo = w[k].lo, .phys_hi = w[k].hi, .bus_offset = w[k].offset};
		}
		return n != 0;
	}
	// In order; of too many the highest goes.
	static void lowest(Window (&w)[kWindowsMax], uint32_t& n, const Window& add)
	{
		if (n == kWindowsMax && add.lo >= w[n - 1].lo) {
			return;
		}
		uint32_t at = n < kWindowsMax ? n++ : n - 1;
		for (; at != 0 && w[at - 1].lo > add.lo; at--) {
			w[at] = w[at - 1];
		}
		w[at] = add;
	}

	// ---- §4.3 ----------------------------------------------------------------------------------
	struct Found {
		kaos_device_input in[kInputsMax];
		uint32_t named[kFeedsMax]; // the provider's node
		uint32_t parts[kFeedsMax];
		uint32_t items[kFeedsMax];
		uint32_t count, feeds;
		uint32_t part;
		uint8_t why;
	};
	struct Source { // of an input
		uint32_t node, name;
		uint16_t index;
	};
	bool fail(uint8_t why)
	{
		found_.why = found_.why != 0 ? found_.why : why;
		return false;
	}
	bool collect(const Source& from, uint8_t kind, uint32_t provider, const uint32_t* cells,
	             uint32_t n)
	{
		if (provider == kNone || n > 3) {
			return fail(KAOS_WHY_BAD_TREE);
		}
		const uint32_t part = number_of_part(provider);
		if (part == found_.part) {
			return true; // a driver finds its own
		}
		uint32_t f = 0;
		while (f < found_.feeds &&
		       !(found_.parts[f] == part && (part != kNone || found_.named[f] == provider))) {
			f++;
		}
		if (f == kFeedsMax) {
			return fail(KAOS_WHY_TOO_LARGE);
		}
		if (f == found_.feeds) {
			found_.named[f] = provider;
			found_.parts[f] = part;
			found_.items[f] = 0;
			found_.feeds++;
		}
		if (found_.items[f] == KAOS_FEED_ITEMS_MAX) {
			return fail(KAOS_WHY_TOO_LARGE);
		}
		kaos_device_input& x = found_.in[found_.count++];
		x = {};
		x.property = from.name;
		x.index = from.index;
		x.feed = uint8_t(f);
		x.kind = kind;
		x.instance = part != kNone ? node(provider).instance : uint16_t{0};
		x.item = uint16_t(found_.items[f]++);
		x.cell_count = n;
		for (uint32_t k = 0; k < n; k++) {
			x.cells[k] = cells[k];
		}
		x.node = node(from.node).at;
		return true;
	}
	uint32_t number_of_part(uint32_t i)
	{
		const uint32_t p = node(i).part;
		return p == kNone ? kNone : kNone - 2 - p;
	}

	// A list of phandles, each with as many cells as its target says.
	bool specifiers(Source from, uint8_t kind, StrView cells_name, Prop p)
	{
		for (uint32_t c = 0; c * 4 < p.len; from.index++) {
			uint64_t v = 0;
			if (!fdt::cells(p, c++, 1, v)) {
				return fail(KAOS_WHY_BAD_TREE);
			}
			if (v == 0) {
				continue; // one that is left out
			}
			const uint32_t to = by_phandle(uint32_t(v));
			const uint32_t n = to != kNone ? number_of(to, cells_name, 0) : kNone;
			uint32_t cells[3]{};
			for (uint32_t k = 0; k < n; k++) {
				if (k == 3 || !fdt::cells(p, c++, 1, v)) {
					return fail(KAOS_WHY_BAD_TREE);
				}
				cells[k] = uint32_t(v);
			}
			if (kind == KAOS_INPUT_CLOCK && (tree_.compatible(node(to).at, "fixed-clock") ||
			                                 tree_.compatible(node(to).at, "fixed-factor-clock"))) {
				continue;
			}
			uint32_t count = n;
			if (kind == KAOS_INPUT_NVMEM) { // the cell's node goes first
				cells[1] = cells[0];
				cells[0] = node(to).at;
				count = n < 2 ? n + 1 : 4;
			}
			if (kind == KAOS_INPUT_GPIO ? !gpio(from, to, cells, n, 0)
			                            : !collect(from, kind, to, cells, count)) {
				return false;
			}
		}
		return true;
	}
	// Bank, line, flags; a block of one bank has no cell for it.
	bool gpio(const Source& from, uint32_t to, const uint32_t* cells, uint32_t n, uint32_t flags)
	{
		if (n != 2 && n != 3) {
			return fail(KAOS_WHY_BAD_TREE);
		}
		const uint32_t raw = cells[n - 1];
		// A line's level or edge, for an event; else bit 0.
		const bool low =
		    (flags & KAOS_GPIO_EVENT) != 0 ? (raw & 10) != 0 : (raw & KAOS_GPIO_ACTIVE_LOW) != 0;
		const uint32_t to_say[3] = {n == 3 ? cells[0] : 0, cells[n - 2],
		                            flags | (low ? uint32_t{KAOS_GPIO_ACTIVE_LOW} : 0)};
		return collect(from, KAOS_INPUT_GPIO, to, to_say, 3);
	}
	bool supply(const Source& from, Prop p, uint32_t depth)
	{
		uint32_t phandle = 0;
		const uint32_t to = fdt::read_u32(p, phandle) ? by_phandle(phandle) : kNone;
		if (to == kNone || depth == kSupplyDepth) {
			return fail(KAOS_WHY_BAD_TREE);
		}
		if (!tree_.compatible(node(to).at, "regulator-fixed")) {
			return collect(from, KAOS_INPUT_REGULATOR, to, &node(to).at, 1);
		}
		Prop line;
		if (prop(to, "gpio", line) || prop(to, "gpios", line) || prop(to, "enable-gpios", line)) {
			uint64_t v = 0;
			const uint32_t block = fdt::cells(line, 0, 1, v) ? by_phandle(uint32_t(v)) : kNone;
			const uint32_t n = block != kNone ? number_of(block, "#gpio-cells", 0) : 0;
			uint32_t cells[3]{};
			for (uint32_t k = 0; k < n; k++) {
				if (k == 3 || !fdt::cells(line, k + 1, 1, v)) {
					return fail(KAOS_WHY_BAD_TREE);
				}
				cells[k] = uint32_t(v);
			}
			if (n != 0) { // the regulator's own property says which level it is on at
				cells[n - 1] = has(to, "enable-active-high") ? 0 : uint32_t{KAOS_GPIO_ACTIVE_LOW};
			}
			if (block == kNone || !gpio(from, block, cells, n, KAOS_GPIO_SUPPLY)) {
				return fail(KAOS_WHY_BAD_TREE);
			}
		}
		Prop input;
		return !prop(to, "vin-supply", input) || supply(from, input, depth + 1);
	}
	bool pins(uint32_t i, uint32_t name, uint32_t state, Prop p)
	{
		Prop names;
		bool with_feed = state == 0;
		if (prop(i, "pinctrl-names", names)) {
			StrView s;
			with_feed =
			    fdt::string_at(names, state, s) &&
			    (s == "default" || (s == "init" && !fdt::string_list_contains(names, "default")));
		}
		for (uint32_t c = 0; c * 4 < p.len; c++) {
			uint64_t v = 0;
			const uint32_t to = fdt::cells(p, c, 1, v) ? by_phandle(uint32_t(v)) : kNone;
			if (to == kNone) {
				return fail(KAOS_WHY_BAD_TREE);
			}
			const uint32_t cells[2] = {node(to).at, with_feed ? uint32_t{KAOS_PINS_WITH_FEED} : 0};
			if (!collect({.node = i, .name = name, .index = uint16_t(c)}, KAOS_INPUT_PINS, to,
			             cells, 2)) {
				return false;
			}
		}
		return true;
	}
	bool property(uint32_t i, StrView name, uint32_t name_off, Prop p, uint32_t driver)
	{
		const Source from{.node = i, .name = name_off, .index = 0};
		uint32_t state = 0;
		if (table_.ignores(driver, name)) {
			return true;
		}
		if (name == "clocks") {
			return specifiers(from, KAOS_INPUT_CLOCK, "#clock-cells", p);
		}
		if (name == "resets") {
			return specifiers(from, KAOS_INPUT_RESET, "#reset-cells", p);
		}
		if (name == "power-domains") {
			return specifiers(from, KAOS_INPUT_DOMAIN, "#power-domain-cells", p);
		}
		if (name == "nvmem-cells") {
			return specifiers(from, KAOS_INPUT_NVMEM, "#nvmem-cell-cells", p);
		}
		if (name == "gpios" || ends_with(name, "-gpios")) {
			return has(i, "gpio-hog") || specifiers(from, KAOS_INPUT_GPIO, "#gpio-cells", p);
		}
		if (ends_with(name, "-supply")) {
			return supply(from, p, 0);
		}
		if (name.starts_with("pinctrl-") && digits(name.substr(8), state)) {
			return pins(i, name_off, state, p);
		}
		if (table_.names_syscon(driver, name)) {
			uint64_t v = 0;
			const uint32_t to = fdt::cells(p, 0, 1, v) ? by_phandle(uint32_t(v)) : kNone;
			const uint32_t offset = fdt::cells(p, 1, 1, v) ? uint32_t(v) : 0;
			return collect(from, KAOS_INPUT_FIELD, to, &offset, 1);
		}
		return true;
	}
	// A chip on an I2C bus is reached through the bus's driver.
	bool on_a_bus(uint32_t i)
	{
		const uint32_t bus = node(i).parent;
		if (bus == kNone || node(i).driver == kNone || number_of(bus, "#size-cells", 1) != 0) {
			return true;
		}
		if (node(bus).driver != kNone &&
		    (table_.driver(node(bus).driver).provides >> KAOS_INPUT_I2C & 1) == 0) {
			return true;
		}
		bool good = true;
		(void)tree_.each_prop(node(i).at, [&](StrView name, uint32_t name_off, Prop p) {
			uint64_t address = 0;
			if (name == "reg" && fdt::cells(p, 0, 1, address)) {
				const uint32_t cell = uint32_t(address);
				good = collect({.node = i, .name = name_off, .index = 0}, KAOS_INPUT_I2C, bus,
				               &cell, 1);
			}
			return good;
		});
		return good;
	}
	bool find_inputs(uint32_t me)
	{
		Part& part = g_.parts_[me];
		found_.count = found_.feeds = 0;
		found_.part = me;
		found_.why = 0;
		bool good = part.state != State::Failed;
		for (uint32_t i = 0; good && i < g_.node_count_; i++) {
			if (node(i).part == kNone || number_of_part(i) != me) {
				continue;
			}
			good = on_a_bus(i);
			(void)tree_.each_prop(node(i).at, [&](StrView name, uint32_t name_off, Prop p) {
				good = good && property(i, name, name_off, p, part.driver);
				return good;
			});
			good =
			    good &&
			    (table_.ignores(part.driver, "interrupts") ||
				 each_interrupt(i,
				                [&](uint32_t to, const uint32_t* cells, uint32_t n, uint32_t index,
				                    uint32_t name) {
				                    return !has(to, "gpio-controller") ||
									       gpio({.node = i, .name = name, .index = uint16_t(index)},
									            to, cells, n, KAOS_GPIO_EVENT);
			                    }) ||
				 fail(KAOS_WHY_BAD_TREE));
		}
		if (part.state == State::Failed) {
			return true;
		}
		if (!good) {
			part.state = State::Failed;
			part.why = found_.why;
			return true;
		}
		// Sorted by feed; in a feed they stay as they were found.
		auto* const in = take<kaos_device_input>(found_.count);
		auto* const feeds = take<kaos_device_feed>(found_.feeds);
		if (in == nullptr || feeds == nullptr ||
		    !keep(part.providers, found_.parts, found_.feeds)) {
			return false;
		}
		uint32_t to = 0;
		for (uint32_t f = 0; f < found_.feeds; f++) {
			feeds[f] = {.provider = node(found_.named[f]).at,
			            .first_input = uint16_t(to),
			            .inputs = uint16_t(found_.items[f]),
			            .reserved = 0};
			for (uint32_t k = 0; k < found_.count; k++) {
				if (found_.in[k].feed == f) {
					in[to++] = found_.in[k];
				}
			}
		}
		part.inputs = {in, found_.count};
		part.feeds = {feeds, found_.feeds};
		part.first_feed = g_.feed_count_;
		g_.feed_count_ += found_.feeds;
		return true;
	}

	Graph& g_;
	const fdt::Blob& tree_;
	const drivertable::DriverTable& table_;
	ProbeVirtio virtio_;
	std::span<std::byte> memory_;
	Found found_{};
};

GraphError Graph::build(const fdt::Blob& tree, const drivertable::DriverTable& table,
                        ProbeVirtio virtio, std::span<std::byte> memory)
{
	tree_ = &tree;
	table_ = &table;
	node_count_ = part_count_ = feed_count_ = 0;
	const GraphError e = Maker(*this, virtio, memory).run();
	if (e != GraphError::Ok) {
		node_count_ = part_count_ = feed_count_ = 0;
		return e;
	}
	for (uint32_t i = 0; i < node_count_; i++) { // as Maker had them, from the top down
		nodes_[i].part = nodes_[i].part != kNone ? kNone - 2 - nodes_[i].part : kNone;
	}
	work_out();
	return GraphError::Ok;
}

uint32_t Graph::index_of(uint32_t at) const
{
	uint32_t from = 0, to = node_count_; // they are in the tree's order
	while (from < to) {
		const uint32_t mid = (from + to) / 2;
		if (nodes_[mid].at == at) {
			return mid;
		}
		(nodes_[mid].at < at ? from : to) = nodes_[mid].at < at ? mid + 1 : mid;
	}
	return kNone;
}

// ---- §4.4 --------------------------------------------------------------------------------------

void Graph::set(uint32_t part, State state, uint8_t why)
{
	Part& p = parts_[part];
	if (p.state == State::Failed || p.state == State::Stuck) {
		return;
	}
	p.state = state;
	p.why = why;
	work_out();
}

void Graph::work_out()
{
	const auto stick = [](Part& p, uint8_t why, uint32_t culprit) {
		p.state = State::Stuck;
		p.why = why;
		p.culprit = culprit;
	};
	for (bool more = true; more;) {
		more = false;
		for (uint32_t i = 0; i < part_count_; i++) {
			Part& p = parts_[i];
			for (uint32_t f = 0; p.state == State::Waiting && f < p.feeds.size(); f++) {
				const uint32_t from = p.providers[f];
				uint8_t why = 0;
				if (from == kNone) {
					const uint32_t n = index_of(p.feeds[f].provider);
					why = n == kNone || nodes_[n].okay ? KAOS_WHY_NO_PROVIDER
					                                   : KAOS_WHY_PROVIDER_DISABLED;
				} else if (parts_[from].state == State::Failed) {
					why = KAOS_WHY_PROVIDER_FAILED;
				} else if (parts_[from].state == State::Stuck) {
					why = KAOS_WHY_PROVIDER_STUCK;
				}
				if (why != 0) {
					stick(p, why, p.feeds[f].provider);
					more = true;
				}
			}
		}
	}
#ifndef KAOS_GRAPH_FLAW_CIRCLE
	// Whoever waits for parts that run, or will once theirs do, will run. The rest is a circle.
	constexpr uint32_t kWill = kNone - 1; // for a moment in `culprit`, which only Stuck ones use
	for (bool more = true; more;) {
		more = false;
		for (uint32_t i = 0; i < part_count_; i++) {
			Part& p = parts_[i];
			if (p.state != State::Waiting || p.culprit == kWill) {
				continue;
			}
			bool will = true;
			for (const uint32_t from : p.providers) {
				will =
				    will && (parts_[from].state != State::Waiting || parts_[from].culprit == kWill);
			}
			if (will) {
				p.culprit = kWill;
				more = true;
			}
		}
	}
	for (uint32_t i = 0; i < part_count_; i++) {
		Part& p = parts_[i];
		if (p.state != State::Waiting) {
			continue;
		}
		if (p.culprit == kWill) {
			p.culprit = kNone;
			continue;
		}
		uint32_t f = 0; // one that waits too
		while (f + 1 < p.providers.size() && parts_[p.providers[f]].culprit == kWill) {
			f++;
		}
		stick(p, KAOS_WHY_CIRCLE, p.feeds[f].provider);
	}
#endif
}

uint32_t Graph::next_ready(uint32_t after) const
{
	for (uint32_t i = after + 1; i < part_count_; i++) {
		const Part& p = parts_[i];
		bool ready = p.state == State::Waiting;
#ifdef KAOS_GRAPH_FLAW_ANY_PROVIDER
		bool any = p.providers.empty();
		for (const uint32_t from : p.providers) {
			any = any || parts_[from].state == State::Running;
		}
		ready = ready && any;
#else
		for (const uint32_t from : p.providers) {
			ready = ready && parts_[from].state == State::Running;
		}
#endif
		if (ready) {
			return i;
		}
	}
	return kNone;
}

bool Graph::storage_settled() const
{
	// A disk's part that runs had all that it needs, and one that waits is not settled.
	for (uint32_t i = 0; i < part_count_; i++) {
		const Part& p = parts_[i];
		if ((table_->driver(p.driver).classes >> KAOS_DEVICE_BLOCK & 1) != 0 &&
		    p.state != State::Running && p.state != State::Failed && p.state != State::Stuck) {
			return false;
		}
	}
	return true;
}

bool Graph::needed(uint32_t part, bool (*counts)(State)) const
{
	for (uint32_t i = 0; i < part_count_; i++) {
		if (!counts(parts_[i].state)) {
			continue;
		}
		for (const uint32_t from : parts_[i].providers) {
			if (from == part) {
				return true;
			}
		}
	}
	return false;
}

uint32_t Graph::feed_owner(uint32_t number, uint32_t& index) const
{
	for (uint32_t i = 0; i < part_count_; i++) {
		const Part& p = parts_[i];
		if (number >= p.first_feed && number - p.first_feed < p.feeds.size()) {
			index = number - p.first_feed;
			return i;
		}
	}
	return kNone;
}

uint32_t Graph::next_other(uint32_t i, State& state) const
{
	for (; i < node_count_; i++) {
		const Node& n = nodes_[i];
		if (n.compatible && (n.driver == kNone || !n.okay)) {
			state = n.okay ? State::NoDriver : State::Disabled;
			return i;
		}
	}
	return kNone;
}

uint32_t Graph::find_stream(uint64_t id, uint32_t& instance) const
{
	for (uint32_t i = 0; i < part_count_; i++) {
		const Part& p = parts_[i];
		for (instance = 0; instance < p.instances.size(); instance++) {
			const uint16_t s = p.instances[instance].stream;
			if (s != KAOS_DEVICE_NO_STREAM && p.streams[s].id == id) {
				return i;
			}
		}
	}
	return kNone;
}

void Graph::path(uint32_t at, service::Text& out) const
{
	uint32_t chain[fdt::FDT_MAX_DEPTH];
	uint32_t n = 0;
	size_t size = 0;
	for (uint32_t i = index_of(at);
	     i != kNone && nodes_[i].parent != kNone && n < fdt::FDT_MAX_DEPTH; i = nodes_[i].parent) {
		StrView name;
		(void)tree_->name(nodes_[i].at, name);
		size += name.size() + 1;
		chain[n++] = i;
	}
	if (n == 0) {
		out << "/";
		return;
	}
	size_t skip = size > out.room() ? size - out.room() : 0;
	while (n != 0) {
		StrView name;
		(void)tree_->name(nodes_[chain[--n]].at, name);
		for (size_t c = 0; c <= name.size(); c++) {
			if (skip != 0) {
				skip--;
				continue;
			}
			out.escaped(c == 0 ? StrView("/") : name.substr(c - 1, 1));
		}
	}
}

size_t Graph::block(uint32_t part, uint32_t start_number, std::span<std::byte> out) const
{
	const Part& p = parts_[part];
	const kaos_device_header h{.magic = KAOS_DEVICE_BLOCK_MAGIC,
	                           .version = KAOS_DEVICE_BLOCK_VERSION,
	                           .header_size = sizeof(kaos_device_header),
	                           .total = uint32_t(sizeof(kaos_device_header) +
	                                             p.instances.size_bytes() + p.ranges.size_bytes() +
	                                             p.lines.size_bytes() + p.streams.size_bytes() +
	                                             p.feeds.size_bytes() + p.inputs.size_bytes()),
	                           .start_number = start_number,
	                           .driver_flags = table_->driver(p.driver).flags,
	                           .instances = uint16_t(p.instances.size()),
	                           .ranges = uint16_t(p.ranges.size()),
	                           .lines = uint16_t(p.lines.size()),
	                           .streams = uint16_t(p.streams.size()),
	                           .feeds = uint16_t(p.feeds.size()),
	                           .inputs = uint16_t(p.inputs.size()),
	                           .reserved = {}};
	if (h.total > out.size()) {
		return 0;
	}
	std::byte* to = out.data();
	const auto put = [&](const void* from, size_t n) {
		__builtin_memcpy(to, from, n);
		to += n;
	};
	put(&h, sizeof h);
	put(p.instances.data(), p.instances.size_bytes());
	put(p.ranges.data(), p.ranges.size_bytes());
	put(p.lines.data(), p.lines.size_bytes());
	put(p.streams.data(), p.streams.size_bytes());
	put(p.feeds.data(), p.feeds.size_bytes());
	put(p.inputs.data(), p.inputs.size_bytes());
	return h.total;
}

const char* why_text(uint8_t why)
{
	switch (why) {
	case KAOS_WHY_NO_DEVICE:
		return "there is no such device";
	case KAOS_WHY_UNSUPPORTED:
		return "the driver does not support it";
	case KAOS_WHY_NO_ANSWER:
		return "the device does not answer";
	case KAOS_WHY_NO_MEMORY:
		return "no memory";
	case KAOS_WHY_BAD_TREE:
		return "the devicetree is wrong";
	case KAOS_WHY_SHARED_PAGE:
		return "its registers share a page with another driver's device";
	case KAOS_WHY_TOO_LARGE:
		return "it has more parts than a lease may have";
	case KAOS_WHY_NO_PROVIDER:
		return "no driver for what it needs";
	case KAOS_WHY_PROVIDER_DISABLED:
		return "what it needs is disabled";
	case KAOS_WHY_PROVIDER_FAILED:
		return "the driver of what it needs has failed";
	case KAOS_WHY_PROVIDER_STUCK:
		return "what it needs cannot start";
	case KAOS_WHY_CIRCLE:
		return "it is in a circle of devices that need each other";
	case KAOS_WHY_ENDS:
		return "it ended three times in 60 s";
	case KAOS_WHY_KERNEL:
		return "the kernel refused it";
	case KAOS_WHY_IMAGE:
		return "the driver does not load";
	case KAOS_WHY_FEED:
		return "a provider refused it";
	default:
		return "no reason";
	}
}

} // namespace kaos::devices
