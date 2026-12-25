// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.5 §8 `query.fuzz.parse` and `query.fuzz.pattern`: the input's first line is a query's
// text, the rest a name and the value of every attribute. An error's place is in the text; a
// plan's ranges are right ones; no pattern costs more than its limit of steps.
#include <cstring>
#include <kaos/kfs/key.hpp>
#include <kaos/query/query.hpp>

using namespace kaos;

namespace kaos::query::detail {
bool points(std::string_view text, bool fold, std::u32string& out);
}

namespace {

class Entry final : public query::Entry
{
  public:
	explicit Entry(std::string_view text) : text_(text) {}
	// No volume has a name with a NUL.
	std::string_view name() override { return std::string_view(text_).substr(0, text_.find('\0')); }
	Got stat(query::u64& size, query::i64& modified, query::i64& created) override
	{
		size = text_.size();
		modified = query::i64(text_.size()) * 1'000'000'007;
		created = -modified;
		return Have;
	}
	Got attribute(std::string_view name, query::u32& type, std::string& value) override
	{
		// By the name's length: a string, a number, or none.
		switch (name.size() % 4) {
		case 0:
			return Absent;
		case 1: {
			type = kfs::kTypeInt32;
			int32_t number = 0;
			std::memcpy(&number, text_.data(), std::min(text_.size(), sizeof number));
			value.assign(reinterpret_cast<const char*>(&number), sizeof number);
			return Have;
		}
		case 2: {
			type = kfs::kTypeDouble;
			double number = 0;
			std::memcpy(&number, text_.data(), std::min(text_.size(), sizeof number));
			value.assign(reinterpret_cast<const char*>(&number), sizeof number);
			return Have;
		}
		default:
			type = kfs::kTypeString;
			value = text_;
			return Have;
		}
	}

  private:
	std::string text_;
};

class Indexes final : public query::Indexes
{
  public:
	explicit Indexes(uint8_t how) : how_(how) {}
	bool index(std::string_view name, query::u32& type, bool& ready) override
	{
		static constexpr query::u32 kTypes[] = {kfs::kTypeString, kfs::kTypeInt32, kfs::kTypeDouble,
		                                        kfs::kTypeInt64};
		type = kTypes[(name.size() + how_) % 4];
		ready = (how_ & 4) == 0 || name.size() % 2 == 0;
		return (how_ & 8) == 0 || name.size() % 3 != 0;
	}

  private:
	uint8_t how_;
};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	if (size < 1) {
		return 0;
	}
	const uint8_t how = data[0];
	const std::string_view all(reinterpret_cast<const char*>(data) + 1, size - 1);
	const size_t line = all.find('\n');
	const std::string_view text = all.substr(0, line), rest = line == std::string_view::npos
	                                                              ? std::string_view{}
	                                                              : all.substr(line + 1);
	query::Predicate p;
	const query::Fault fault = query::parse(text, p);
	if (fault.error != query::kNone) {
		if (fault.place > text.size() || fault.error > query::kBadOperator) {
			__builtin_trap();
		}
		return 0;
	}
	if (text.size() > query::kQueryMax || p.terms.empty() || p.terms.size() > query::kTerms) {
		__builtin_trap();
	}
	// `query.fuzz.pattern`: each term's patterns on the rest, as it is and folded.
	for (const bool fold : {false, true}) {
		std::u32string cps;
		if (!query::detail::points(rest, fold, cps)) {
			continue;
		}
		for (const query::Term& t : p.terms) {
			const query::Pattern& pattern = fold ? t.folded : t.exact;
			size_t work = 0;
			(void)query::matches(pattern, cps, &work);
			if (work > query::kPatternWork * (pattern.pieces.size() + cps.size() + 1)) {
				__builtin_trap(); // too slow
			}
		}
	}
	Entry entry(rest);
	Indexes indexes(how);
	const query::Truth plain = query::evaluate(p, entry);
	if (plain == query::Truth::Miss || query::annotate(p, indexes).error != query::kNone) {
		return 0;
	}
	query::Plan plan;
	const query::Fault planned = query::plan(p, indexes, (how & 16) != 0, plan);
	if (planned.error != query::kNone) {
		if (planned.error != query::kNoIndex) {
			__builtin_trap();
		}
		return 0;
	}
	if (plan.scan) {
		return 0;
	}
	if (plan.branches.empty() || plan.branches.size() > query::kBranches) {
		__builtin_trap();
	}
	// What matches is brought by a branch's driver: no answer is lost between the plan and a
	// scan. (An attribute whose type is not its index's is in no index, and matches nothing.)
	const query::Truth judged = query::evaluate(p, entry);
	bool brought = false;
	for (const query::Branch& b : plan.branches) {
		brought = brought || query::brought(p, b, entry) == query::Truth::True;
	}
	if (judged == query::Truth::True && !brought) {
		__builtin_trap();
	}
	return 0;
}
