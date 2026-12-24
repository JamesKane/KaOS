// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// flat.golden's messages (LLD-04.1 §8), built with libbe, beside the bytes that golden.py wrote.
// For the host's test and for the program that runs under QEMU.
#pragma once

#include <Message.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace kaos::golden {

struct Golden {
	const char* name;
	std::vector<uint8_t> bytes;
};
inline const std::vector<Golden>& golden()
{
	static const std::vector<Golden> all = {
#include "golden.inc"
	};
	return all;
}

inline bool build(const char* name, BMessage& m)
{
	const auto is = [&](const char* n) { return std::strcmp(name, n) == 0; };
	const auto example = [](BMessage& to) {
		to.what = 'Test';
		return to.AddInt32("count", 7) == B_OK && to.AddInt32("count", -1) == B_OK &&
		       to.AddString("path", "/boot") == B_OK;
	};
	m = BMessage('Test');
	if (is("example")) {
		return example(m);
	}
	if (is("empty")) {
		m.what = 0;
		return true;
	}
	if (is("bool")) {
		return m.AddBool("b", true) == B_OK && m.AddBool("b", false) == B_OK &&
		       m.AddBool("b", true) == B_OK;
	}
	if (is("int64")) {
		return m.AddInt64("v", -5) == B_OK && m.AddInt64("v", int64(1) << 40) == B_OK;
	}
	if (is("strings")) {
		return m.AddString("", "") == B_OK && m.AddString("", BString("1234567")) == B_OK &&
		       m.AddString(std::string_view(""), std::string_view("\xc3\xa9")) == B_OK;
	}
	if (is("own")) {
		return m.AddData("f", 'abcd', "xyz", 3) == B_OK &&
		       m.AddData("f", 'abcd', "uvw", 3) == B_OK &&
		       m.AddData("v", 'abcd', "x", 1, false) == B_OK &&
		       m.AddData("v", 'abcd', "12345678", 8, false) == B_OK;
	}
	if (is("ref")) {
		const entry_ref ref(3, 77, "file");
		const node_ref node(3, 78);
		return m.AddRef("r", &ref) == B_OK && m.AddNodeRef("n", &node) == B_OK;
	}
	if (is("nested")) {
		BMessage in;
		const BMessage other('in  ');
		return example(in) && m.AddMessage("m", &in) == B_OK && m.AddMessage("m", &other) == B_OK &&
		       m.AddInt8("v", 1) == B_OK;
	}
	if (is("many")) {
		for (int32 i = 0; i < 20; i++) {
			if (m.AddInt32(BString().SetToFormat("field %d", int(i)).String(), i) != B_OK) {
				return false;
			}
		}
		return true;
	}
	return (is("int8") && m.AddInt8("v", -3) == B_OK) ||
	       (is("uint8") && m.AddUInt8("v", 200) == B_OK) ||
	       (is("int16") && m.AddInt16("v", -300) == B_OK) ||
	       (is("uint16") && m.AddUInt16("v", 40000) == B_OK) ||
	       (is("uint32") && m.AddUInt32("v", 0xDEADBEEF) == B_OK) ||
	       (is("uint64") && m.AddUInt64("v", uint64(1) << 63) == B_OK) ||
	       (is("float") && m.AddFloat("v", 1.5f) == B_OK) ||
	       (is("double") && m.AddDouble("v", -0.25) == B_OK) ||
	       (is("point") && m.AddPoint("v", {1, 2}) == B_OK) ||
	       (is("rect") && m.AddRect("v", {1, 2, 3, 4}) == B_OK) ||
	       (is("size") && m.AddSize("v", {5, 6}) == B_OK) ||
	       (is("alignment") && m.AddAlignment("v", {B_ALIGN_CENTER, B_ALIGN_MIDDLE}) == B_OK) ||
	       (is("color") && m.AddColor("v", make_color(1, 2, 3)) == B_OK);
}

// How many are not as they should be, each with a line that says so.
inline int check_golden()
{
	int bad = 0;
	for (const Golden& g : golden()) {
		BMessage m;
		BMessage back;
		std::vector<char> bytes(g.bytes.size());
		const bool same = build(g.name, m) && m.FlattenedSize() == ssize_t(g.bytes.size()) &&
		                  m.Flatten(bytes.data(), ssize_t(bytes.size())) == B_OK &&
		                  std::memcmp(bytes.data(), g.bytes.data(), bytes.size()) == 0;
		const bool read = back.Unflatten(g.bytes.data(), g.bytes.size()) == B_OK &&
		                  back.HasSameData(m, false) && back.HasSameData(m, true, true);
		if (!same || !read) {
			std::printf("golden: wrong: '%s' is %s\n", g.name,
			            same ? "not read as it was" : "not what the design says");
			bad++;
		}
	}
	return bad;
}

} // namespace kaos::golden
