// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// policy.fuzz (LLD-03.5 §8): manifests and policy files. A flat message has one form, so changed
// bytes seldom are one: the input says which fields to add, and is tried as it is too.
#include <cstdlib>
#include <kaos/abi/types.h>
#include <kaos/policy/policy.hpp>
#include <kaos/policy/resources.hpp>
#include <string>

using namespace kaos::policy;

namespace BPrivate {

status_t copy_handle(kaos_handle_t, kaos_handle_t&)
{
	return B_BAD_VALUE;
}
void close_handle(kaos_handle_t)
{
}

} // namespace BPrivate

namespace {

constexpr const char* kNames[] = {"version", "signature", "name",    "flags",  "need",   "why",
                                  "class",   "rt_share",  "place",   "path",   "digest", "folder",
                                  "answer",  "when",      "retired", "program"};

struct Input {
	const uint8_t* at;
	const uint8_t* end;
	uint8_t byte() { return at < end ? *at++ : 0; }
	std::string text()
	{
		const size_t want = byte(), left = size_t(end - at), n = want < left ? want : left;
		std::string s(reinterpret_cast<const char*>(at), n);
		at += n;
		return std::string(s.c_str());
	}
};

void fill(BMessage& m, Input& in, int depth)
{
	(void)m.AddInt32("version", 1);
	for (int i = 0; i < 400 && in.at < in.end; i++) {
		const unsigned b = in.byte();
		const char* const name = kNames[b & 15];
		switch (b >> 4 & 7) {
		case 0:
			(void)m.AddInt32(name, int8_t(in.byte()));
			break;
		case 1:
			(void)m.AddInt64(name, in.byte());
			break;
		case 2: {
			const std::string bytes = in.text();
			(void)m.AddData(name, B_RAW_TYPE, bytes.data(), ssize_t(bytes.size()), false);
			break;
		}
		case 3: {
			BMessage inner;
			if (depth < 2) {
				fill(inner, in, depth + 1);
			}
			(void)m.AddMessage(name, &inner);
			break;
		}
		case 4:
			(void)m.AddUInt32(name, in.byte());
			break;
		case 5: { // many of one name
			const std::string text = in.text();
			for (int n = in.byte(); n >= 0; n--) {
				(void)m.AddString(name, text.c_str());
			}
			break;
		}
		default:
			(void)m.AddString(name, in.text().c_str());
		}
	}
}

void look(const Manifest& m)
{
	if (m.needs.size() + m.unknown.size() > size_t(kNeedsMax)) {
		std::abort(); // a manifest has more needs than a dialog can show
	}
	for (const Need& n : m.needs) {
		Need again;
		if (n.why.size() > kWhyMax || !parse_need(n.text, again) || again.text != n.text) {
			std::abort();
		}
	}
	for (const Place p : {Place::System, Place::Apps, Place::Elsewhere}) {
		(void)decide(m, p, nullptr);
	}
}

void look(const Policy& p)
{
	for (const Record& r : p.records) {
		if (r.folder.empty() || r.folder.find('/') != std::string::npos || r.folder[0] == '.') {
			std::abort();
		}
		(void)identify(p, r.program, [](const Record&) { return true; });
		(void)new_folder(p, r.program, 1);
	}
	BMessage m;
	Policy again;
	if (p.to(m) != B_OK || !again.from(m) || again.records.size() != p.records.size()) {
		std::abort();
	}
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	Manifest manifest;
	Policy policy;
	(void)parse(data, size, manifest);
	look(manifest);
	kaos::resources::Section section;
	(void)section.open(data, size);
	Input in{data, data + size};
	BMessage m;
	fill(m, in, 0);
	m.what = kManifestWhat;
	(void)parse(m, manifest);
	look(manifest);
	m.what = kPolicyWhat;
	if (policy.from(m)) {
		look(policy);
	}
	return 0;
}
