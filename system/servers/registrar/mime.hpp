// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The rules of the MIME database (LLD-03.4 §3.4, §4.8): which names are types, which of three
// directories counts, and what programs claim. `Store` has the files; tests have one in memory.
#pragma once

#include <Message.h>
#include <functional>
#include <kaos/policy/policy.hpp>
#include <kaos/sniff/sniff.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kaos::registrar::mime {

// `out`: lower case; it is a path below a directory of the database. A supertype has one part.
bool check_type(std::string_view type, std::string& out);
std::string supertype(std::string_view type); // of one that is checked; empty for a supertype

struct Attribute {
	const char* name;
	type_code type;
};
inline constexpr type_code kRemoved = 'KDEL'; // the system's does not show through
// Null: not one of §3.4's.
const Attribute* find_attribute(std::string_view name);

struct Value {
	type_code type = 0;
	std::string data;
	friend bool operator==(const Value&, const Value&) = default;
};

enum class Layer : uint8 { User, System, Claims };

class Store
{
  public:
	virtual ~Store();
	// B_ENTRY_NOT_FOUND: there is no such file, or not this attribute. `type` is checked.
	virtual status_t read(Layer layer, const std::string& type, const char* which,
	                      Value& out) const = 0;
	virtual status_t write(Layer layer, const std::string& type, const char* which,
	                       const Value& value) = 0; // makes the file
	virtual status_t remove(Layer layer, const std::string& type, const char* which) = 0;
	virtual status_t make(Layer layer, const std::string& type) = 0;
	virtual status_t unmake(Layer layer, const std::string& type) = 0; // and all it has
	virtual bool has(Layer layer, const std::string& type) const = 0;
};

// Who claims: a program as policy knows it.
struct Claimant {
	std::string folder; // of its record: a signature may be another's (LLD-03.5 §4.2)
	std::string signature;
	policy::Place place = policy::Place::Elsewhere;
	std::string path;
	std::vector<std::string> file_types; // of its executable
};

// What says that a file is of `type`.
struct Kind {
	std::string type;
	sniff::Rule rule;                    // without groups: none
	std::vector<std::string> extensions; // lower case, without the dot
	// A confined program says it, and neither the system nor the user.
	bool rule_claimed = false, extensions_claimed = false;
};
// The type of a file by its first bytes and its name. What a confined program claims never takes a
// file that the system or the user has a type for, and its rule only decides about what else would
// be a row of bytes: it could write one that matches everything. Without `start` (null) only the
// name counts.
std::string guess(std::span<const Kind> kinds, std::string_view name,
                  std::span<const std::byte> start);

class Database
{
  public:
	explicit Database(Store& store) : store_(store) {}

	// What everybody sees: the first layer that has it.
	status_t get(const std::string& type, const char* which, Value& out) const;
	// The user's, a trusted tool's, `system:mime`'s.
	status_t set(const std::string& type, const char* which, const Value& value);
	status_t unset(const std::string& type, const char* which);
	status_t install(const std::string& type);
	status_t uninstall(const std::string& type);

	// A confined program's word: B_OK also if another one's counts. B_NOT_ALLOWED: a type it has
	// nothing to do with.
	status_t claim(const Claimant& who, const std::string& type, const char* which,
	               const Value& value);
	status_t withdraw(const Claimant& who, const std::string& type, const char* which);
	// The claims of programs that are gone go too.
	void sweep(const std::function<bool(const std::string& path)>& there);

	// Everything that guess() needs of one type.
	Kind kind(const std::string& type) const;

	// The signature of the program that opens `type`; empty: none.
	std::string preferred(const std::string& type) const;

	status_t to(BMessage& claims) const;
	void from(const BMessage& claims); // what is wrong in it is left out

  private:
	struct Claim {
		std::string folder, path, type;
		const Attribute* which = nullptr;
		policy::Place place = policy::Place::Elsewhere;
		Value value;
	};
	static bool may(const Claimant& who, const std::string& type);
	void show(const std::string& type, const Attribute& which); // writes what counts

	Store& store_;
	std::vector<Claim> claims_; // in the order they came in
};

} // namespace kaos::registrar::mime
