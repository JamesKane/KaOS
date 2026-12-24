// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-04.1 §8 on the host: the flat form, what a reader refuses, fields, and who has which handle.
#include "../../../system/kits/app/message/message_data.hpp"
#include "golden.hpp"

#include <StringList.h>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <map>
#include <random>
#include <set>
#include <string>

using namespace BPrivate;
using kaos::golden::golden;

namespace {

std::map<kaos_handle_t, int> g_open; // the kernel, as far as a message knows it
kaos_handle_t g_next = 100;

kaos_handle_t make_handle()
{
	g_open[++g_next] = 1;
	return g_next;
}
bool all_closed_but(std::size_t n)
{
	return g_open.size() == n;
}

} // namespace

namespace BPrivate {

extern std::atomic<uint64_t> g_looked; // message_data.cpp, KAOS_BE_COUNTS

status_t copy_handle(kaos_handle_t handle, kaos_handle_t& copy)
{
	if (!g_open.contains(handle)) {
		return B_BAD_VALUE;
	}
	copy = make_handle();
	return B_OK;
}
void close_handle(kaos_handle_t handle)
{
	if (g_open.erase(handle) != 1) {
		std::abort(); // closed twice
	}
}

} // namespace BPrivate

namespace {

using Bytes = std::vector<uint8_t>;

const Bytes& bytes_of(const char* name)
{
	for (const auto& g : golden()) {
		if (std::strcmp(g.name, name) == 0) {
			return g.bytes;
		}
	}
	std::abort();
}
void put32(Bytes& b, std::size_t at, uint32_t v)
{
	std::memcpy(b.data() + at, &v, sizeof v);
}
uint32_t get32(const Bytes& b, std::size_t at)
{
	uint32_t v = 0;
	std::memcpy(&v, b.data() + at, sizeof v);
	return v;
}
Ref<FlatBuffer> buffer(const Bytes& b)
{
	auto flat = Ref<FlatBuffer>::adopt(new FlatBuffer(uint32_t(b.size())));
	std::memcpy(flat->data(), b.data(), b.size());
	return flat;
}
CapRange some_caps(uint32_t n)
{
	auto set = Ref<CapSet>::adopt(new CapSet);
	for (uint32_t i = 0; i < n; i++) {
		set->caps.push_back(Ref<Cap>::adopt(new SharedHandle(make_handle())));
	}
	return {.set = std::move(set), .first = 0};
}

// The flat form with its capabilities, as the transport writes it.
Bytes sent(const BMessage& m, std::vector<Ref<Cap>>& caps, const DeliveryOut& out = {})
{
	FlatPlan plan;
	const MessageData* const d = MessageAccess::data(m);
	if (plan_flat(d, out, true, plan) != B_OK) {
		return {};
	}
	const auto flat = Ref<FlatBuffer>::adopt(new FlatBuffer(plan.size));
	std::memset(flat->data(), 0xEE, plan.size); // what the heap held before
	if (write_flat(d, m.what, out, plan, flat->data(), &caps) != B_OK || caps.size() != plan.caps) {
		return {};
	}
	const auto* const p = reinterpret_cast<const uint8_t*>(flat->data());
	return {p, p + plan.size};
}
status_t received(const Bytes& b, std::vector<Ref<Cap>> caps, BMessage& m)
{
	auto set = Ref<CapSet>::adopt(new CapSet);
	set->caps = std::move(caps);
	const auto count = uint32_t(set->caps.size());
	std::unique_ptr<MessageData> d;
	const auto flat = buffer(b);
	const uint32_t what = header_of(*flat).what;
	const status_t status = read_flat(flat, {.set = std::move(set), .first = 0}, count, d);
	if (status == B_OK) {
		MessageAccess::put(m, what, std::move(d));
	}
	return status;
}

} // namespace

KTEST_CASE(flat, golden)
{
	CHECK(kaos::golden::check_golden() == 0);
}

// Whatever single byte is changed: the message is refused, or it is the one form of another.
KTEST_CASE(flat, canonical)
{
	uint32_t taken = 0;
	for (const auto& g : golden()) {
		for (std::size_t i = 0; i < g.bytes.size(); i++) {
			for (const uint8_t with : {uint8_t(1), uint8_t(0x80), uint8_t(0xFF)}) {
				Bytes b = g.bytes;
				b[i] ^= with;
				const auto flat = buffer(b);
				const FlatHeader& h = header_of(*flat);
				std::unique_ptr<MessageData> d;
				if (read_flat(flat, some_caps(0), 0, d) != B_OK) {
					continue;
				}
				taken++;
				BMessage m;
				MessageAccess::put(m, h.what, std::move(d));
				std::vector<Ref<Cap>> caps;
				const Bytes again = sent(
				    m, caps,
				    {.flags = h.flags, .reply_id = h.reply_id, .route = h.route, .reply_to = {}});
				if (again != b) {
					std::printf("%s: byte %zu ^ %#x\n", g.name, i, with);
					CHECK_MSG(false, "two forms of one message");
					return;
				}
			}
		}
	}
	CHECK(taken > 1000);
}

namespace {

// A message that breaks the rule, and what else it cannot help breaking.
struct Bad {
	Rule rule;
	const char* from;
	std::function<void(Bytes&)> change;
	std::vector<Rule> also = {};
	uint32_t caps = 0;
	bool stops = false; // without the rule the check would read what is not there
};

void hash_again(Bytes& b, std::size_t field)
{
	put32(b, field + 28,
	      name_hash(reinterpret_cast<const char*>(b.data() + get32(b, field + 8)),
	                get32(b, field + 12)));
}
// `n` fields of one byte, whose names have `length` letters.
Bytes many(uint32_t n, uint32_t length)
{
	const uint32_t names = 64 + 32 * n;
	const auto data = uint32_t(round8(names + n * (length + 1)));
	Bytes b(data + 8 * n);
	const Bytes& e = bytes_of("empty");
	std::copy(e.begin(), e.end(), b.begin());
	put32(b, 8, uint32_t(b.size()));
	put32(b, 20, n);
	put32(b, 28, names);
	put32(b, 32, data);
	put32(b, 36, 8 * n);
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t at = 64 + 32 * i;
		const uint32_t name = names + i * (length + 1);
		std::fill_n(b.begin() + name, length, uint8_t('a'));
		put32(b, at, B_INT8_TYPE);
		put32(b, at + 4, kFixedSize);
		put32(b, at + 8, name);
		put32(b, at + 12, length);
		put32(b, at + 16, 1);
		put32(b, at + 20, data + 8 * i);
		put32(b, at + 24, 1);
		hash_again(b, at);
	}
	return b;
}

constexpr std::size_t kF0 = 0x40, kF1 = 0x60; // of the example

const std::vector<Bad>& bad()
{
	using enum Rule;
	const auto word = [](std::size_t at, uint32_t v) { return [=](Bytes& b) { put32(b, at, v); }; };
	const auto byte = [](std::size_t at, uint8_t v) { return [=](Bytes& b) { b[at] = v; }; };
	// In "nested": the first message inside.
	const auto in = [](std::size_t at, uint32_t v) {
		return [=](Bytes& b) { put32(b, get32(b, get32(b, kF0 + 20)) + at, v); };
	};
	static const std::vector<Bad> all = {
	    {.rule = size, .from = "empty", .change = [](Bytes& b) { b.resize(56); }, .stops = true},
	    {.rule = size,
		 .from = "empty",
		 .change = [](Bytes& b) { b.resize(68); },
		 .also = {total_size, data_end}},
	    {.rule = magic, .from = "example", .change = byte(0, 'X')},
	    {.rule = version, .from = "example", .change = byte(4, 2)},
	    {.rule = header_size, .from = "example", .change = byte(6, 72)},
	    {.rule = total_size, .from = "example", .change = word(8, 176)},
	    {.rule = flags, .from = "example", .change = word(12, 4)},
	    {.rule = reserved, .from = "example", .change = word(52, 1)},
	    {.rule = reserved, .from = "example", .change = word(60, 1)},
	    {.rule = field_count, .from = "empty", .change = [](Bytes& b) { b = many(65'536, 0); }},
	    {.rule = fields_off, .from = "example", .change = word(24, 72)},
	    {.rule = names_off, .from = "example", .change = word(28, 0x88)},
	    {.rule = cap_base, .from = "example", .change = byte(56, 1)},
	    {.rule = names_end, .from = "example", .change = word(32, 0x10000), .stops = true},
	    {.rule = name_off, .from = "example", .change = word(kF1 + 8, 0x87)},
	    {.rule = name_len, .from = "empty", .change = [](Bytes& b) { b = many(1, 256); }},
	    {.rule = name_inside, .from = "example", .change = word(kF1 + 12, 200), .stops = true},
	    {.rule = name_nul,
		 .from = "example",
		 .change =
		     [](Bytes& b) {
		         b[0x82] = 0;
		         hash_again(b, kF0);
	         }},
	    {.rule = name_end, .from = "example", .change = byte(0x85, 'x')},
	    {.rule = Rule::name_hash, .from = "example", .change = word(kF0 + 28, 1)},
	    {.rule = data_off, .from = "example", .change = word(kF1 + 20, 0xA0)},
	    {.rule = data_inside, .from = "example", .change = word(kF1 + 24, 0x10000), .stops = true},
	    {.rule = count, .from = "example", .change = word(kF0 + 16, 0), .also = {fixed_size}},
	    {.rule = type, .from = "int64", .change = word(kF0, B_POINTER_TYPE), .also = {type_flags}},
	    {.rule = type_flags, .from = "example", .change = word(kF0 + 4, 5)},
	    {.rule = type_flags, .from = "example", .change = word(kF0 + 4, 3)},
	    {.rule = type_flags, .from = "own", .change = word(kF0 + 4, 3)},
	    {.rule = fixed_size, .from = "example", .change = word(kF0 + 16, 1)},
	    {.rule = fixed_size, .from = "own", .change = word(kF0 + 16, 4)},
	    {.rule = pairs_inside, .from = "example", .change = word(kF1 + 16, 100), .stops = true},
	    {.rule = item_off, .from = "example", .change = word(0x98, 0x98)},
	    {.rule = item_inside, .from = "example", .change = word(0x9C, 4000), .stops = true},
	    {.rule = item_padding, .from = "example", .change = byte(0xA6, 1)},
	    {.rule = items_end,
		 .from = "example",
		 .change =
		     [](Bytes& b) {
		         b.resize(b.size() + 8);
		         put32(b, 8, uint32_t(b.size()));
		         put32(b, 36, get32(b, 36) + 8);
		         put32(b, kF1 + 24, 24);
	         }},
	    {.rule = boolean,
		 .from = "bool",
		 .change = [](Bytes& b) { b[get32(b, kF0 + 20) + 1] = 2; }},
	    {.rule = string_nul, .from = "example", .change = byte(0xA2, 0)},
	    {.rule = string_end, .from = "example", .change = word(0x9C, 5)},
	    {.rule = string_end,
		 .from = "ref",
		 .change = [](Bytes& b) { put32(b, get32(b, kF0 + 20) + 4, 16); },
		 .also = {item_padding},
		 .stops = true},
	    {.rule = capability,
		 .from = "ref",
		 .change =
		     [](Bytes& b) {
		         put32(b, get32(b, get32(b, kF0 + 20)), 1);
		         b[40] = 1;
	         },
		 .caps = 1},
	    {.rule = nested_header, .from = "nested", .change = in(0, 1)},
	    {.rule = nested_header, .from = "nested", .change = in(4, 2 | 64 << 16)},
	    {.rule = nested_size, .from = "nested", .change = in(8, 160)},
	    {.rule = nested_delivery, .from = "nested", .change = in(12, 1)},
	    {.rule = nested_delivery, .from = "nested", .change = in(44, 1)},
	    {.rule = nested_delivery, .from = "nested", .change = in(48, 1)},
	    {.rule = nested_delivery, .from = "nested", .change = in(56, 1 << 16)},
	    {.rule = nested_caps, .from = "nested", .change = in(56, 1)},
	    {.rule = field_padding,
		 .from = "bool",
		 .change = [](Bytes& b) { b[get32(b, kF0 + 20) + 3] = 1; }},
	    {.rule = names_padding, .from = "example", .change = byte(0x8F, 1)},
	    {.rule = data_end, .from = "example", .change = word(36, 16)},
	    {.rule = reply_cap,
		 .from = "example",
		 .change =
		     [](Bytes& b) {
		         b[58] = 2;
		         b[40] = 1;
	         },
		 .caps = 1},
	    {.rule = cap_count, .from = "example", .change = byte(40, 1)},
	    {.rule = cap_count, .from = "example", .change = byte(0, 'G'), .caps = 1},
	};
	return all;
}

} // namespace

// Each rule has a message that this rule finds, and that would pass without it.
KTEST_CASE(flat, refuse)
{
	std::set<Rule> seen{Rule::unique};
	for (const Bad& b : bad()) {
		Bytes bytes = bytes_of(b.from);
		b.change(bytes);
		const auto flat = buffer(bytes);
		const std::span<const std::byte> all(flat->data(), bytes.size());
		Rule first = Rule::kCount;
		const bool passed = check_flat(all, b.caps, 0, [&](Rule r, bool ok) {
			first = ok || first != Rule::kCount ? first : r;
			return ok;
		});
		const bool without = b.stops || check_flat(all, b.caps, 0, [&](Rule r, bool ok) {
			                     return ok || r == b.rule ||
								        std::find(b.also.begin(), b.also.end(), r) != b.also.end();
		                     });
		if (passed || first != b.rule || !without) {
			std::printf("rule %u: passed %d, found by %u, without it %d\n", unsigned(b.rule),
			            passed, unsigned(first), without);
			CHECK_MSG(false, "a rule does not do its work");
		}
		BMessage m;
		CHECK(m.Unflatten(bytes.data(), bytes.size()) != B_OK || b.rule == Rule::size ||
		      b.rule == Rule::total_size || b.rule == Rule::cap_count);
		CHECK(b.rule == Rule::cap_count || m.IsEmpty() || b.rule == Rule::size);
		seen.insert(b.rule);
	}
	CHECK_MSG(seen.size() == std::size_t(Rule::kCount), "a rule without a message");

	std::unique_ptr<MessageData> d;
	CHECK(read_flat(buffer(many(1, 3)), some_caps(0), 0, d) == B_OK);
	CHECK(read_flat(buffer(many(2, 3)), some_caps(0), 0, d) == B_NOT_A_MESSAGE);
}

namespace {

using Random = std::mt19937;

uint32_t pick(Random& r, uint32_t n)
{
	return r() % n;
}

std::string any_name(Random& r)
{
	return std::string(pick(r, 12), char('a' + pick(r, 26)));
}

void fill(BMessage& m, Random& r, int depth)
{
	m.what = uint32(r());
	const uint32_t fields = pick(r, depth == 0 ? 24 : 6);
	for (uint32_t i = 0; i < fields; i++) {
		const std::string s = any_name(r);
		const char* const name = s.c_str();
		const uint32_t kind = pick(r, 10);
		const uint32_t count = 1 + pick(r, 4);
		for (uint32_t n = 0; n < count; n++) {
			switch (kind) {
			case 0:
				(void)m.AddBool(name, pick(r, 2) != 0);
				break;
			case 1:
				(void)m.AddInt16(name, int16(r()));
				break;
			case 2:
				(void)m.AddRect(name, {float(pick(r, 9)), 2, 3, 4});
				break;
			case 3:
				(void)m.AddString(name, any_name(r).c_str());
				break;
			case 4: {
				const std::string data(1 + pick(r, 30), 'd');
				(void)m.AddData(name, 'mine', data.data(), ssize_t(data.size()), false);
				break;
			}
			case 5: {
				const kaos_handle_t h = make_handle();
				(void)m.AddHandle(name, h);
				close_handle(h);
				break;
			}
			case 6: {
				entry_ref ref(1, ino_t(r()), name);
				if (pick(r, 2) != 0) {
					ref.cap = new SharedHandle(make_handle());
				}
				(void)m.AddRef(name, &ref);
				break;
			}
			case 7:
				if (depth < 4) {
					BMessage in;
					fill(in, r, depth + 1);
					(void)m.AddMessage(name, &in);
				}
				break;
			case 8:
				(void)m.AddInt64(name, int64(r()));
				break;
			default:
				(void)m.RemoveData(name, int32(pick(r, 3)));
				break;
			}
		}
	}
}

} // namespace

KTEST_CASE(flat, roundtrip)
{
	Random r(1);
	for (uint32_t i = 0; i < 1500; i++) {
		BMessage m;
		fill(m, r, 0);
		std::vector<Ref<Cap>> caps;
		const Bytes b = sent(m, caps);
		BMessage back;
		REQUIRE(received(b, caps, back) == B_OK);
		CHECK(back.HasSameData(m, false) && m.HasSameData(back, true, true));
		std::vector<Ref<Cap>> again;
		CHECK_MSG(sent(back, again) == b, "bytes are not what they were");
		CHECK(std::equal(again.begin(), again.end(), caps.begin(), caps.end(),
		                 [](const auto& x, const auto& y) { return x.get() == y.get(); }));

		// The same data in a file, without what opens anything.
		std::vector<char> flat(std::size_t(m.FlattenedSize()));
		REQUIRE(m.Flatten(flat.data(), ssize_t(flat.size())) == B_OK);
		REQUIRE(back.Unflatten(flat.data(), flat.size()) == B_OK);
		caps.clear();
		(void)sent(back, caps);
		CHECK(caps.empty() && (again.empty() ? back.HasSameData(m) : !back.HasSameData(m)));
		// Changed in every field, by the same change on both, they are still the same.
		REQUIRE(received(b, again, back) == B_OK);
		for (int32 n = m.CountNames(B_ANY_TYPE); n-- > 0;) {
			char* name = nullptr;
			type_code type = 0;
			REQUIRE(m.GetInfo(B_ANY_TYPE, n, &name, &type) == B_OK);
			const std::string copy = name;
			CHECK(back.RemoveData(copy.c_str(), 0) == B_OK &&
			      m.RemoveData(copy.c_str(), 0) == B_OK);
		}
		CHECK(back.HasSameData(m, false));
	}
	CHECK_MSG(all_closed_but(0), "handles are left open");
}

KTEST_CASE(flat, stream)
{
	BMessage m;
	Random r(7);
	fill(m, r, 0);
	(void)m.RemoveName("");
	BMallocIO file;
	ssize_t size = 0;
	CHECK(m.Flatten(&file, &size) == B_OK && size == m.FlattenedSize());
	const BMessage second('two ');
	CHECK(second.Flatten(&file) == B_OK && file.Seek(0, SEEK_SET) == 0);
	BMessage back;
	CHECK(back.Unflatten(&file) == B_OK && back.what == m.what && file.Position() == size);
	CHECK(back.Unflatten(&file) == B_OK && back.what == 'two ');
	CHECK(back.Unflatten(&file) == B_NOT_A_MESSAGE && back.IsEmpty() && back.what == 0);
	// A size that is not true costs no more than what is there.
	Bytes b = bytes_of("example");
	put32(b, 8, 64u << 20);
	BMemoryIO lies(static_cast<const void*>(b.data()), b.size());
	CHECK(back.Unflatten(&lies) == B_NOT_A_MESSAGE);
	// What a file says about its delivery is not true.
	b = bytes_of("example");
	put32(b, 12, kReplyWanted | kIsReply | kWasDropped);
	put32(b, 44, 77);
	CHECK(back.Unflatten(b.data(), b.size()) == B_OK);
	std::vector<char> out(b.size());
	CHECK(back.Flatten(out.data(), ssize_t(out.size())) == B_OK &&
	      std::memcmp(out.data(), bytes_of("example").data(), out.size()) == 0);
	std::vector<char> apart(b.size() + 1);
	CHECK(back.Flatten(apart.data() + 1, ssize_t(b.size())) == B_OK &&
	      std::equal(out.begin(), out.end(), apart.begin() + 1));
}

// §4.3's table, line by line.
KTEST_CASE(message, fields)
{
	BMessage m('test');
	int32 v = 5;
	CHECK(m.IsEmpty() && m.FindInt32("a", &v) == B_NAME_NOT_FOUND && v == 0);
	CHECK(m.AddInt32("a", 1) == B_OK && m.AddFloat("a", 1) == B_BAD_TYPE);
	CHECK(m.AddInt32("a", 2) == B_OK && m.FindInt32("a", 1, &v) == B_OK && v == 2);
	CHECK(m.FindInt32("a", 2, &v) == B_BAD_INDEX && v == 0 &&
	      m.FindInt32("a", -1, &v) == B_BAD_INDEX);
	float f = 3;
	CHECK(m.FindFloat("a", &f) == B_BAD_TYPE && f == 0);
	CHECK(m.AddInt32(static_cast<const char*>(nullptr), 1) == B_BAD_VALUE);
	CHECK(m.AddInt32(std::string(256, 'n').c_str(), 1) == B_BAD_VALUE);
	CHECK(m.AddInt32(std::string(255, 'n').c_str(), 1) == B_OK);
	CHECK(m.AddData("d", 'mine', "abc", 3) == B_OK);
	CHECK(m.AddData("d", 'mine', "abcd", 4) == B_BAD_VALUE &&
	      m.AddData("d", 'mine', "", 0) == B_BAD_VALUE);
	CHECK(m.AddData("d", 'mine', "abc", 3, false) == B_BAD_VALUE);
	CHECK(m.AddData("x", B_INT32_TYPE, "ab", 2) == B_BAD_VALUE);
	CHECK(m.AddData("x", B_BOOL_TYPE, "\2", 1) == B_BAD_VALUE);
	CHECK(m.AddData("x", B_TIME_TYPE, "1234", 4) == B_BAD_VALUE);
	CHECK(m.AddData("x", B_ANY_TYPE, "1", 1) == B_BAD_VALUE &&
	      m.AddData("x", 0, "1", 1) == B_BAD_VALUE);
	CHECK(m.AddData("x", B_STRING_TYPE, "ab", 2) == B_BAD_VALUE);
	CHECK(m.AddData("x", B_STRING_TYPE, "ab\0cd", 6) == B_BAD_VALUE);
	CHECK(m.AddData("x", B_HANDLE_TYPE, "1234", 4) == B_BAD_TYPE);
	CHECK(m.AddData("x", B_MESSAGE_TYPE, "12345678", 8) == B_BAD_VALUE &&
	      !m.HasData("x", B_ANY_TYPE));
	const Bytes& flat = bytes_of("example");
	CHECK(m.AddData("m", B_MESSAGE_TYPE, flat.data(), ssize_t(flat.size())) == B_OK);
	BMessage in;
	CHECK(m.FindMessage("m", &in) == B_OK && in.GetInt32("count", 1, 0) == -1);

	// Strings: longer, shorter, in the middle, and one of the message's own.
	const char* text = nullptr;
	for (const char* const s : {"one", "two and more", "three"}) {
		CHECK(m.AddString("s", s) == B_OK);
	}
	CHECK(m.ReplaceString("s", 1, "a much longer one than the one before") == B_OK);
	CHECK(m.ReplaceString("s", 0, "") == B_OK && m.ReplaceString("s", 3, "") == B_BAD_INDEX);
	CHECK(m.ReplaceInt32("s", 1) == B_BAD_TYPE && m.ReplaceInt32("none", 1) == B_NAME_NOT_FOUND);
	CHECK(m.FindString("s", 2, &text) == B_OK && std::strcmp(text, "three") == 0);
	CHECK(m.AddString("s", text) == B_OK && m.FindString("s", 3, &text) == B_OK &&
	      std::strcmp(text, "three") == 0);
	CHECK(m.FindString("s", 1, &text) == B_OK && m.ReplaceString("s", 0, text) == B_OK);
	CHECK(m.FindString("s", 0, &text) == B_OK && std::strlen(text) == 37);
	CHECK(m.RemoveData("s", 1) == B_OK && m.FindString("s", 1, &text) == B_OK &&
	      std::strcmp(text, "three") == 0);
	CHECK(m.FindString("s", 9, &text) == B_BAD_INDEX && *text == 0);
	BString string("before");
	CHECK(m.FindString("none", &string) == B_NAME_NOT_FOUND && string == "");
	std::string_view seen;
	CHECK(m.FindString(std::string_view("s1", 1), &seen) == B_OK && seen.size() == 37);

	CHECK(m.Rename("a", "s") == B_NAME_IN_USE && m.Rename("none", "b") == B_NAME_NOT_FOUND);
	CHECK(m.Rename("a", "b") == B_OK && !m.HasInt32("a") && m.HasInt32("b", 1) &&
	      !m.HasInt32("b", 2));
	CHECK(m.RemoveData("b") == B_OK && m.RemoveData("b") == B_OK && !m.HasInt32("b"));
	CHECK(m.RemoveName("b") == B_NAME_NOT_FOUND && m.RemoveData("b") == B_NAME_NOT_FOUND);

	char* name = nullptr;
	type_code type = 0;
	int32 count = 0;
	CHECK(m.GetInfo(B_STRING_TYPE, 0, &name, &type, &count) == B_OK &&
	      std::strcmp(name, "s") == 0 && type == B_STRING_TYPE && count == 3);
	CHECK(m.GetInfo(B_FLOAT_TYPE, 0, &name, &type) == B_BAD_TYPE);
	CHECK(m.GetInfo(B_STRING_TYPE, 1, &name, &type) == B_BAD_INDEX);
	CHECK(m.GetInfo("d", &type, &count) == B_OK && type == 'mine' && count == 1);
	CHECK(m.CountNames(B_ANY_TYPE) == 4 && m.CountNames(B_STRING_TYPE) == 1);

	CHECK(m.GetInt32("none", 9) == 9 && m.GetInt32("s", 9) == 9);
	CHECK(m.SetInt32("i", 1) == B_OK && m.SetInt32("i", 2) == B_OK && m.GetInt32("i") == 2);
	CHECK(m.SetString("i", "now a string") == B_OK && m.GetString("i")[0] == 'n');

	// Not as large as it says, or not to be had by anybody else.
	int here = 0;
	void* pointer = nullptr;
	CHECK(m.AddPointer("p", &here) == B_OK && m.FindPointer("p", &pointer) == B_OK &&
	      pointer == &here);
	CHECK(m.FlattenedSize() == B_BAD_TYPE && BMessage().AddMessage("m", &m) == B_BAD_TYPE);
	CHECK(BMessage(m).GetPointer("p") == &here && m.RemoveName("p") == B_OK);
	char small[8];
	CHECK(m.Flatten(small, sizeof small) == B_NO_MEMORY);

	// A message within itself, taken out of itself.
	CHECK(m.AddMessage("self", &m) == B_OK && m.FindMessage("self", &m) == B_OK &&
	      !m.HasMessage("self"));
	BMessage more('more');
	CHECK(more.AddFloat("s", 1) == B_OK && more.AddInt32("new", 1) == B_OK);
	CHECK(m.Append(more) == B_BAD_TYPE && !m.HasInt32("new") && more.RemoveName("s") == B_OK);
	CHECK(m.Append(more) == B_OK && m.HasInt32("new") && m.Append(m) == B_OK &&
	      m.HasInt32("new", 1));

	BMessage moved(std::move(m));
	CHECK(m.IsEmpty() && m.what == 0 && moved.HasInt32("new") && moved.what == 'test');
	CHECK(m.MakeEmpty() == B_OK && sizeof(BMessage) == 24);
}

// 20,000 names, in and out, received and not: few looks at names for each.
KTEST_CASE(message, many_names)
{
	constexpr int32 kNames = 20'000;
	BMessage m;
	char name[16];
	g_looked = 0;
	for (int32 i = 0; i < kNames; i++) {
		(void)std::snprintf(name, sizeof name, "%d", int(i));
		CHECK(m.AddInt32(name, i) == B_OK);
	}
	std::vector<char> flat(std::size_t(m.FlattenedSize()));
	CHECK(m.Flatten(flat.data(), ssize_t(flat.size())) == B_OK);
	BMessage back;
	CHECK(back.Unflatten(flat.data(), flat.size()) == B_OK);
	for (int32 i = 0; i < kNames; i++) {
		(void)std::snprintf(name, sizeof name, "%d", int(i));
		CHECK(m.GetInt32(name, -1) == i && back.GetInt32(name, -1) == i);
	}
	// 60,000 searches with up to 64 unsorted names each, and merging 312 times.
	CHECK_MSG(g_looked < 60'000UL * (15 + 64 + 1) + 312UL * 2 * uint64_t{kNames},
	          "names are searched in order");
}

KTEST_CASE(message, handles)
{
	const kaos_handle_t mine = make_handle();
	{
		BMessage m;
		uint64 h = 1;
		CHECK(m.AddHandle("h", 5) == B_BAD_VALUE && m.IsEmpty() &&
		      m.FindHandle("h", &h) == B_NAME_NOT_FOUND);
		CHECK(m.AddHandle("h", mine) == B_OK && m.AddHandle("h", mine) == B_OK &&
		      all_closed_but(3));
		CHECK(m.FindHandle("h", 1, &h) == B_OK && g_open.contains(h) && h != mine);
		const void* data = nullptr;
		CHECK(m.FindData("h", B_HANDLE_TYPE, &data, nullptr) == B_BAD_TYPE && data == nullptr);
		{
			const BMessage copy(m);
			CHECK(all_closed_but(3) && m.TakeHandle("h", &h) == B_BUSY && h == 0);
			CHECK(m.FindHandle("h", &h) == B_OK);
		}
		REQUIRE(m.TakeHandle("h", &h) == B_OK && m.FindHandle("h", &h) == B_BAD_VALUE);
		const bool all_there = all_closed_but(3);
		CHECK_MSG(all_there, "a handle that was taken is closed");
		REQUIRE(all_there);
		for (const auto& [handle, n] : std::map(g_open)) {
			uint64 other = 0;
			(void)m.FindHandle("h", 1, &other);
			if (handle != mine && handle != other) {
				close_handle(handle);
			}
		}
		// Inside a message, inside a message; received, and taken from there.
		BMessage outer, outermost, back, in;
		CHECK(outer.AddMessage("in", &m) == B_OK && outermost.AddMessage("out", &outer) == B_OK);
		(void)m.MakeEmpty();
		(void)outer.MakeEmpty();
		CHECK(all_closed_but(2));
		std::vector<Ref<Cap>> caps;
		const Bytes b =
		    sent(outermost, caps, {.reply_to = Ref<Cap>::adopt(new SharedHandle(make_handle()))});
		CHECK(caps.size() == 2);
		(void)outermost.MakeEmpty();
		CHECK(received(b, std::move(caps), back) == B_OK);
		CHECK(back.FindMessage("out", &in) == B_OK && in.FindMessage("in", &in) == B_OK);
		CHECK(in.FindHandle("h", 1, &h) == B_OK && g_open.contains(h));
		CHECK(in.TakeHandle("h", 1, &h) == B_BUSY); // `back` has it too
		(void)back.MakeEmpty();
		CHECK(in.TakeHandle("h", 1, &h) == B_OK && g_open.contains(h));
		close_handle(h);
		// Too few came, or too many.
		CHECK(received(b, {}, back) == B_NOT_A_MESSAGE);
	}
	close_handle(mine);
	CHECK_MSG(all_closed_but(0), "handles are left open");
}

KTEST_CASE(support, string)
{
	BString s("hello");
	CHECK(s.Length() == 5 && s == "hello" && s != "hell" && s < "help" && BString() == "");
	s << ' ' << int32(-5) << "," << uint64(7) << " " << 1.5;
	CHECK(s == "hello -5,7 1.5");
	CHECK(s.Insert(s, 5) == "hellohello -5,7 1.5 -5,7 1.5"); // a part of itself
	CHECK(s.ReplaceAll("hello", "hi") == "hihi -5,7 1.5 -5,7 1.5" && s.FindFirst("-5") == 5 &&
	      s.FindLast("-5") == 14 && s.FindFirst("x") == B_ERROR && s.FindFirst("h", 1) == 2);
	CHECK(s.Truncate(4).Append('!', 3) == "hihi!!!" && s.Remove(0, 2).Prepend("O") == "Ohi!!!");
	CHECK(BString("  a b\t\n").Trim() == "a b" && BString(" ").Trim().IsEmpty());
	CHECK(BString("Grün").CountChars() == 4 && BString("abc", 2) == "ab");
	CHECK(BString("ABC").ICompare("abd") < 0 && BString("Ab").ICompare("aB") == 0);
	CHECK(BString("aB").ToUpper() == "AB" && BString("aB").ToLower() == "ab");
	char* const to = s.LockBuffer(100);
	REQUIRE(to != nullptr);
	std::memcpy(to, "written", sizeof "written");
	CHECK(s.UnlockBuffer() == "written" && s.ByteAt(9) == 0 && s.EndsWith("ten") &&
	      s.StartsWith("wr"));
	const BString copy = s;
	s = std::move(s.SetTo("other"));
	CHECK(copy == "written" && std::string_view(copy).size() == 7 && sizeof s == sizeof(void*));
}

// The calls that few programs need.
KTEST_CASE(support, string_more)
{
	const auto is = [](const BString& s, std::string_view want) {
		return std::string_view(s) == want;
	};
	CHECK(is(BString("aXbX").ReplaceFirst("X", "--"), "a--bX") &&
	      is(BString("aXbX").ReplaceLast("X", "--"), "aXb--"));
	CHECK(is(BString("aXbXcX").Replace("X", "XX", 2, 2), "aXbXXcXX") &&
	      is(BString("aXbX").Replace("X", "", 0), "aXbX"));
	CHECK(is(BString("Ab aB AB").IReplaceAll("ab", "x"), "x x x") &&
	      is(BString("Ab aB AB").IReplace("ab", "x", 1, 1), "Ab x AB") &&
	      is(BString("Ab aB").IReplaceLast("AB", "x"), "Ab x") &&
	      is(BString("Ab aB").IReplaceFirst("AB", "x"), "x aB"));
	CHECK(is(BString("a.b.c").ReplaceAll('.', '/', 2), "a.b/c") &&
	      is(BString("a.b,c").ReplaceSet(".,", '_'), "a_b_c") &&
	      is(BString(".a.b,").ReplaceSet(".,", "<>"), "<>a<>b<>") &&
	      is(BString("a.b,c").RemoveSet(".,"), "abc"));
	CHECK(is(BString("ababa").RemoveAll("ab"), "a") &&
	      is(BString("abab").RemoveFirst("b"), "aab") &&
	      is(BString("abab").RemoveLast("a"), "abb"));
	BString s("aa");
	CHECK(is(s.ReplaceAll("a", s), "aaaa") && is(s.ReplaceLast("aa", s), "aaaaaa"));
	CHECK(is(s.ReplaceAll("", "x"), "aaaaaa"));

	s = "One two ONE";
	CHECK(s.FindFirst('o') == 6 && s.FindFirst('O', 1) == 8 && s.FindLast('O') == 8 &&
	      s.FindLast('O', 8) == 0 && s.FindLast('O', 0) == B_ERROR);
	CHECK(s.IFindFirst("one", 1) == 8 && s.IFindLast("one") == 8 && s.IFindLast("one", 10) == 0 &&
	      s.IFindLast("one", 2) == B_ERROR && s.IFindFirst("none") == B_ERROR);
	CHECK(s.FindLast("ONE", 11) == 8 && s.FindLast("ONE", 10) == B_ERROR &&
	      s.FindLast("", 4) == 4 && s.IFindLast("", 4) == 4 && s.FindLast("One", -1) == B_ERROR);
	CHECK(s.FindFirst("x", 100) == B_ERROR && s.IFindFirst("x", 100) == B_ERROR &&
	      BString().IFindFirst("a") == B_ERROR && BString().IFindFirst("") == 0);
	CHECK(s.Compare("One TWO", 4) == 0 && s.Compare("One TWO", 5) > 0 &&
	      s.ICompare("ONE TWO x", 7) == 0 && s.ICompare("ONE TWO x", 9) < 0 &&
	      s.Compare("z", 0) == 0);

	CHECK(is(BString("hELLO wORLD").Capitalize(), "Hello world") &&
	      is(BString("it's a grün-TEST").CapitalizeEachWord(), "It's A Grün-Test") &&
	      BString().Capitalize().IsEmpty());
	CHECK(is(BString("a b\\c").CharacterEscape(" \\", '\\'), "a\\ b\\\\c") &&
	      is(BString("a\\ b\\\\c").CharacterDeescape('\\'), "a b\\c") &&
	      is(BString("a\\").CharacterDeescape('\\'), "a\\"));

	CHECK(
	    is(BString().SetTo('x', 3), "xxx") && is(BString("a").SetTo('x', -1), "") &&
	    is(BString("ad").Insert('x', 2, 1), "axxd") && is(BString("ad").Prepend('x', 2), "xxad") &&
	    is(BString("ad").Insert("bcz", 2, 1), "abcd") && is(BString("a").Append("bcz", 2), "abc") &&
	    is(BString("c").Prepend("abz", 2), "abc") && is(BString("a").Insert('x', 1, 5), "a"));
	BString from("from"), to("to");
	CHECK(is(to.Adopt(from), "from") && from.IsEmpty() && is(to.Adopt(to), "from"));
	CHECK(is(to.CopyInto(from, 1, 2), "ro") && is(to.CopyInto(from, 2, 99), "om") &&
	      is(to.CopyInto(from, 9, 1), "") && is(to.CopyInto(from, -1, 1), ""));
	CHECK(is(to.MoveInto(from, 1, 2), "ro") && to == "fm");
	char bytes[4] = "...";
	to.CopyInto(bytes, 1, 5);
	CHECK(std::string_view(bytes) == "m..");
	to.MoveInto(bytes, 0, 1);
	CHECK(std::string_view(bytes) == "f.." && to == "m");
	// Into itself: the part is what is left.
	to = "abcd";
	CHECK(is(to.CopyInto(to, 1, 2), "bc"));

	BStringList list;
	CHECK(BString("a,,b,").Split(",", false, list) && list.CountStrings() == 4 &&
	      is(list.Join("|"), "a||b|"));
	CHECK(BString("a,,b,").Split(",", true, list) && list.CountStrings() == 6 &&
	      is(list.Join("|"), "a||b||a|b"));
	CHECK(!BString("a").Split("", false, list) && list.CountStrings() == 6);
	list.MakeEmpty();
	CHECK(BString().Split(",", false, list) && list.CountStrings() == 1 &&
	      BString().Split(",", true, list) && list.CountStrings() == 1);
}

KTEST_CASE(support, string_list)
{
	const auto is = [](const BStringList& l, std::string_view want) {
		return std::string_view(l.Join(" ")) == want;
	};
	BStringList list;
	CHECK(list.IsEmpty() && list.First().IsEmpty() && !list.Remove("a") && list.Join(" ") == "" &&
	      list == BStringList());
	CHECK(list.Add("b") && list.Add("a", 0) && list.Add("C") && !list.Add("x", 4) &&
	      !list.Add("x", -1) && is(list, "a b C"));
	CHECK(list.Add(list) && is(list, "a b C a b C") && list.Add(list, 1) &&
	      is(list, "a a b C a b C b C a b C"));
	CHECK(list.Remove(2, 100) && is(list, "a a") && list.Remove(2, 1) && !list.Remove(3, 1) &&
	      !list.Remove(0, -1));
	CHECK(list.Remove(list.StringAt(0)) && list.IsEmpty());

	CHECK(BString("d B c A").Split(" ", true, list));
	const BStringList copy(list);
	list.Sort();
	CHECK(is(list, "A B c d") && is(copy, "d B c A") && list != copy);
	CHECK(list.Swap(0, 3) && !list.Swap(0, 4) && is(list, "d B c A") && list == copy);
	list.Sort(true);
	CHECK(is(list, "A B c d") && list.Move(0, 2) && is(list, "B c A d") && list.Move(3, 0) &&
	      is(list, "d B c A") && !list.Move(0, 4));
	CHECK(list.IndexOf("b") == -1 && list.IndexOf("b", true) == 1 && list.HasString("A") &&
	      list.Last() == "A" && list.StringAt(9).IsEmpty());
	CHECK(list.Replace(1, "x") && !list.Replace(4, "x") && list.Remove(int32(0)) == "d" &&
	      list.Remove(int32(7)).IsEmpty() && is(list, "x c A") && is(copy, "d B c A"));
	list.Remove(copy, true);
	CHECK(is(list, "x") && is(copy, "d B c A") && std::string_view(copy.Join(", ", 2)) == "d, B");
	int32 seen = 0;
	copy.DoForEach(
	    [](const BString& s, void* n) {
		    ++*static_cast<int32*>(n);
		    return s == "c";
	    },
	    &seen);
	CHECK(seen == 3);
	list = copy;
	const BStringList taken(std::move(list));
	CHECK(taken == copy);

	// Its bytes, and what is none.
	char bytes[16];
	CHECK(copy.FlattenedSize() == 8 && copy.Flatten(bytes, 7) == B_NO_MEMORY &&
	      copy.Flatten(bytes, sizeof bytes) == B_OK && std::memcmp(bytes, "d\0B\0c\0A", 8) == 0);
	BStringList back;
	CHECK(back.Unflatten(B_STRING_LIST_TYPE, bytes, 8) == B_OK && back == copy);
	CHECK(back.Unflatten(B_STRING_LIST_TYPE, bytes, 7) == B_BAD_VALUE &&
	      back.Unflatten(B_STRING_TYPE, bytes, 8) == B_BAD_VALUE &&
	      back.Unflatten(B_STRING_LIST_TYPE, nullptr, 8) == B_BAD_VALUE && back == copy);
	CHECK(back.Unflatten(B_STRING_LIST_TYPE, "\0", 2) == B_OK && back.CountStrings() == 2 &&
	      back.Unflatten(B_STRING_LIST_TYPE, nullptr, 0) == B_OK && back.IsEmpty());
	CHECK(back.Add(BString(std::string_view("a\0b", 3))) && back.Flatten(bytes, 16) == B_BAD_VALUE);

	// In a message: items of one name, like those that AddString() makes.
	BMessage m('test');
	CHECK(m.AddString("s", "first") == B_OK && m.AddStrings("s", copy) == B_OK);
	CHECK(BString(m.GetString("s", 4, "")) == "A" && m.FindStrings("s", &list) == B_OK &&
	      is(list, "first d B c A"));
	list = copy;
	CHECK(list.Add(back) && m.AddStrings("s", list) == B_BAD_VALUE); // none of it
	int32 count = 0;
	type_code type = 0;
	CHECK(m.GetInfo("s", &type, &count) == B_OK && count == 5 && type == B_STRING_TYPE);
	CHECK(m.AddStrings("new", list) == B_BAD_VALUE && !m.HasString("new"));
	CHECK(m.AddInt32("n", 1) == B_OK && m.AddStrings("n", copy) == B_BAD_TYPE &&
	      m.FindStrings("n", &list) == B_BAD_TYPE && list.IsEmpty() &&
	      m.FindStrings("none", &list) == B_NAME_NOT_FOUND &&
	      m.FindStrings("s", nullptr) == B_BAD_VALUE);
	CHECK(m.AddStrings("none", BStringList()) == B_OK && !m.HasString("none"));
	CHECK(m.AddFlat("flat", &copy) == B_OK && m.FindFlat("flat", &list) == B_OK && list == copy);
}

KTEST_CASE(support, data_io)
{
	BMallocIO io;
	char out[8] = {};
	CHECK(io.Write("abcdef", 6) == 6 && io.Position() == 6 && io.Read(out, 4) == 0);
	CHECK(io.WriteAt(1000, "x", 1) == 1 && io.BufferLength() == 1001);
	CHECK(io.Seek(-4, SEEK_END) == 997 && io.Seek(-5000, SEEK_CUR) == B_BAD_VALUE);
	CHECK(io.ReadAt(1, out, 2) == 2 && std::memcmp(out, "bc", 2) == 0);
	size_t done = 0;
	CHECK(io.ReadExactly(out, 8, &done) == B_PARTIAL_READ && done == 4);
	off_t size = 0;
	CHECK(io.SetSize(3) == B_OK && io.GetSize(&size) == B_OK && size == 3 &&
	      io.SetSize(-1) == B_BAD_VALUE);
	CHECK(io.SetSize(5) == B_OK && std::memcmp(io.Buffer(), "abc\0\0", 5) == 0);
	CHECK(io.WriteAt(INT64_MAX, "x", 2) < 0);
	char room[4];
	BMemoryIO memory(room, sizeof room);
	CHECK(memory.WriteExactly("abcdef", 6, &done) == B_PARTIAL_WRITE && done == 4);
	BMemoryIO constant(static_cast<const void*>("abc"), 3);
	CHECK(constant.Write("x", 1) == B_NOT_ALLOWED && constant.Seek(1, SEEK_SET) == 1 &&
	      constant.Read(out, 8) == 2 && out[0] == 'b');
}
