// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Queries on a KFS volume through the file protocol's library (LLD-06.5 §8): what the plan
// brings, what a scan brings and what a plain evaluator says are one answer; names whose folding
// changes their length; the floor; the tokens; an index that is built later.
#include "../../../system/servers/kfs/volume.hpp"
#include "client.hpp"
#include "fake_pages.hpp"
#include "harness.hpp"
#include "notices.hpp"

#include <kaos/ktest/ktest.hpp>
#include <kaos/query/query.hpp>
#define REQUIRE_MSG(expr, msg)                                                                     \
	do {                                                                                           \
		const bool require_ok_ = (expr);                                                           \
		CHECK_MSG(require_ok_, msg);                                                               \
		REQUIRE(require_ok_);                                                                      \
	} while (0)
#include <chrono>
#include <cstdlib>
#include <deque>
#include <map>
#include <random>
#include <set>

using namespace kaos::kfs;
using namespace kaos::test;
namespace fss = kaos::fsserver;
namespace query = kaos::query;

namespace {

// A failure's message has to outlive its case.
const char* say(const std::string& text)
{
	static std::deque<std::string> kept;
	return kept.emplace_back(text).c_str();
}

constexpr u64 kUnits = 64 * kMiB / 512;
constexpr uint32_t kRoom = KAOS_FS_AREA_MAX; // of one QUERY_NEXT: a whole step's records

struct World {
	BlockSim disk;
	FakePages kernel;
	TestClock clock;
	std::vector<std::string> lines;

	explicit World(u64 seed, u64 units = kUnits) : disk({.units = units, .seed = seed})
	{
		Fs fs(disk);
		(void)fs.format({.name = "Work"});
	}
	Served::Host host()
	{
		return {.device = &disk,
		        .kernel = &kernel,
		        .clock = &clock,
		        .wait = [] { return true; },
		        .log = [this](const std::string& text) { lines.push_back(text); }};
	}
};
using KfsServer = ServerOf<Served>;
using KfsClient = ClientOf<KfsServer>;

struct Hit {
	u64 directory = 0, ino = 0, token = 0;
	std::string name;
	auto operator<=>(const Hit& o) const
	{
		return std::tie(directory, name, ino) <=> std::tie(o.directory, o.name, o.ino);
	}
	bool operator==(const Hit& o) const
	{
		return directory == o.directory && name == o.name && ino == o.ino;
	}
};
struct Asked {
	int32_t status = 0;
	uint64_t number = 0, place = 0, code = 0;
	bool scan = false;
};

// SCAN allows a scan and does not ask for one. kScan does: a branch that no index has and that
// nothing matches.
constexpr uint32_t kScan = 1u << 31;
Asked open(KfsClient& c, uint32_t fid, std::string_view asked, uint32_t flags = 0)
{
	std::string text(asked);
	if ((flags & kScan) != 0) {
		text = "(" + text + ") || no_such_attribute == 1";
		flags = KAOS_FS_QUERY_SCAN;
	}
	const Answer a = c.ask(KAOS_FS_QUERY_CALL, {fid, flags, 0}, text);
	Asked out;
	out.status = status_of(a);
	if (a.tag == KAOS_FS_DONE) {
		out.number = a.words[0];
		out.scan = (a.words[1] & 1) != 0;
	} else if (a.count >= 3) {
		out.place = a.words[1];
		out.code = a.words[2];
	}
	return out;
}
// One step's records. False: the end has come (and `out` has the last ones).
int32_t step(KfsClient& c, uint64_t number, std::vector<Hit>& out, bool& end)
{
	const Answer a = c.ask(KAOS_FS_QUERY_NEXT, {number, KAOS_FS_PLACE_IN_AREA | kRoom});
	if (a.tag != KAOS_FS_DONE) {
		return status_of(a);
	}
	for (size_t at = 0; at < a.bytes.size();) {
		kaos_fs_dirent d{};
		std::memcpy(&d, a.bytes.data() + at, sizeof d);
		Hit h;
		h.ino = d.ino;
		h.name.assign(reinterpret_cast<const char*>(a.bytes.data()) + at + sizeof d, d.name_length);
		std::memcpy(&h.directory, a.bytes.data() + at + d.size - 16, 8);
		std::memcpy(&h.token, a.bytes.data() + at + d.size - 8, 8);
		out.push_back(h);
		at += d.size;
	}
	end = (a.words[1] & 1) != 0;
	return 0;
}
int32_t all(KfsClient& c, uint64_t number, std::vector<Hit>& out)
{
	out.clear();
	for (bool end = false; !end;) {
		if (const int32_t s = step(c, number, out, end); s != 0) {
			return s;
		}
	}
	(void)c.ask(KAOS_FS_QUERY_NEXT, {number, 0});
	return 0;
}
int32_t ask_all(KfsClient& c, uint32_t fid, std::string_view text, uint32_t flags,
                std::vector<Hit>& out)
{
	const Asked q = open(c, fid, text, flags);
	return q.status != 0 ? q.status : all(c, q.number, out);
}

int32_t set_attr(KfsClient& c, uint32_t fid, std::string_view name, uint32_t type,
                 std::string_view value)
{
	std::string text(name);
	text += value;
	return status_of(c.ask(KAOS_FS_ATTR_WRITE,
	                       {KfsClient::two(fid, type), 0,
	                        KfsClient::two(uint32_t(name.size()), KAOS_FS_ATTR_TRUNCATE)},
	                       text));
}
template <class T> std::string raw(T value)
{
	return std::string(reinterpret_cast<const char*>(&value), sizeof value);
}
int32_t make_index(KfsClient& c, KfsServer& s, std::string_view name, uint32_t type)
{
	const int32_t status = status_of(c.ask(KAOS_FS_INDEX_CREATE, {0, type}, name));
	for (unsigned i = 0; status == 0 && i < 100'000 && s.volume.tend(true); i++) {
	}
	return status;
}

// What the test knows of the volume, and the plain evaluator over it.
struct Model {
	struct Node {
		kaos_node_info info{};
		std::map<std::string, std::pair<uint32_t, std::string>, std::less<>> attributes;
		std::vector<std::pair<u64, std::string>> names; // directory, name
	};
	std::map<u64, Node> nodes;
	std::map<u64, u64> parent; // of directories

	bool beneath(u64 directory, u64 floor) const
	{
		for (unsigned depth = 0; depth < 64; depth++) {
			if (directory == floor) {
				return true;
			}
			const auto it = parent.find(directory);
			if (it == parent.end()) {
				return false;
			}
			directory = it->second;
		}
		return false;
	}
};
class ModelEntry final : public query::Entry
{
  public:
	ModelEntry(const Model::Node& node, std::string_view name) : node_(node), name_(name) {}
	std::string_view name() override { return name_; }
	Got stat(query::u64& size, query::i64& modified, query::i64& created) override
	{
		size = node_.info.size;
		modified = node_.info.modified;
		created = node_.info.created;
		return Have;
	}
	Got attribute(std::string_view name, query::u32& type, std::string& value) override
	{
		const auto it = node_.attributes.find(name);
		if (it == node_.attributes.end()) {
			return Absent;
		}
		type = it->second.first;
		value = it->second.second;
		return Have;
	}

  private:
	const Model::Node& node_;
	std::string name_;
};
class ServedIndexes final : public query::Indexes
{
  public:
	explicit ServedIndexes(Served& v) : volume_(v) {}
	bool index(std::string_view name, query::u32& type, bool& ready) override
	{
		return volume_.index_info(name, type, ready);
	}

  private:
	Served& volume_;
};
bool plain(const Model& m, Served& volume, std::string_view text, u64 floor, std::vector<Hit>& out)
{
	query::Predicate p;
	ServedIndexes indexes(volume);
	if (query::parse(text, p).error != query::kNone ||
	    query::annotate(p, indexes).error != query::kNone) {
		return false;
	}
	out.clear();
	for (const auto& [ino, node] : m.nodes) {
		for (const auto& [directory, name] : node.names) {
			ModelEntry e(node, name);
			if (m.beneath(directory, floor) && query::evaluate(p, e) == query::Truth::True) {
				out.push_back({.directory = directory, .ino = ino, .token = 0, .name = name});
			}
		}
	}
	std::sort(out.begin(), out.end());
	return true;
}

const char* const kWords[] = {"alpha", "Alpha", "beta",        "gamma",      "delta", "Delta",
                              "omega", "zeta",  "alp",         "be",         "x",     "Xylo",
                              "",      "a b",   "caf\xc3\xa9", "CAF\xc3\x89"};

// A volume with directories three deep, files with attributes, and some files with two names.
struct Made {
	Model model;
	std::vector<u64> directories; // the root first
};
void build(KfsServer& server, KfsClient& c, std::mt19937_64& rng, unsigned files, Made& out,
           bool& ok)
{
	const auto pick = [&](size_t n) { return size_t(rng() % n); };
	// Fids: 0 the root; 100.. directories; 10 a file at work.
	std::vector<uint32_t> fids{0};
	out.directories = {kRootIno};
	ok = true;
	for (unsigned i = 0; i < 12; i++) {
		const size_t in = pick(fids.size());
		const std::string name = "dir" + std::to_string(i);
		const Walk w =
		    c.walk(fids[in], name, 100 + i, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR);
		ok = ok && w.status == 0;
		fids.push_back(100 + i);
		out.directories.push_back(w.info.ino);
		out.model.parent[w.info.ino] = out.directories[in];
		out.model.nodes[w.info.ino].names.push_back({out.directories[in], name});
	}
	for (unsigned i = 0; i < files; i++) {
		const size_t in = pick(fids.size());
		static const char* const kEnds[] = {".txt", ".TXT", ".bin", ""};
		const std::string name = std::string(kWords[pick(11)]) + std::to_string(i % 37) + "_" +
		                         std::to_string(i) + kEnds[pick(4)];
		const Walk w = c.walk(fids[in], name, 10, kAll, KAOS_FS_WALK_CREATE);
		ok = ok && w.status == 0;
		Model::Node& n = out.model.nodes[w.info.ino];
		n.names.push_back({out.directories[in], name});
		if (pick(4) != 0) {
			ok = ok && c.write(10, 0, std::string(pick(7) * 100, 'd')) == 0;
		}
		const auto put = [&](const char* attribute, uint32_t type, const std::string& value) {
			ok = ok && set_attr(c, 10, attribute, type, value) == 0;
			n.attributes[attribute] = {type, value};
		};
		if (pick(5) != 0) {
			put("rank", kTypeInt32, raw(int32_t(pick(40)) - 20));
		}
		if (pick(5) != 0) {
			put("tag", kTypeString, std::string(kWords[pick(std::size(kWords))]) + '\0');
		}
		if (pick(3) != 0) {
			put("score", kTypeDouble, raw(double(pick(9)) / 4.0 - 1.0));
		}
		if (pick(3) != 0) {
			put("note", kTypeString, std::string(kWords[pick(std::size(kWords))]) + '\0');
		}
		if (pick(8) == 0) {
			// One of another type than the index has: it is in no index, and matches nothing.
			put("rank", kTypeString, std::string("7") + '\0');
		}
		if (pick(6) == 0) {
			const size_t other = pick(fids.size());
			const std::string second = "link" + std::to_string(i) + (pick(2) != 0 ? ".txt" : "");
			ok = ok && c.link(10, fids[other], second) == 0;
			n.names.push_back({out.directories[other], second});
		}
		ok = ok && c.close(10) == 0;
	}
	// What the volume says of each node now.
	KfsClient by_id(server, kAll, fss::kSessionById);
	for (auto& [ino, n] : out.model.nodes) {
		const Answer a = by_id.ask(KAOS_FS_BY_ID, {KfsClient::two(11, KAOS_FS_READ), ino});
		ok = ok && a.tag == KAOS_FS_DONE && a.bytes.size() >= sizeof n.info;
		if (ok) {
			std::memcpy(&n.info, a.bytes.data(), sizeof n.info);
		}
		ok = ok && by_id.close(11) == 0;
	}
}

std::string quoted(const std::string& value)
{
	std::string out = "\"";
	for (const char ch : value) {
		if (ch == '"' || ch == '\\') {
			out += '\\';
		}
		out += ch;
	}
	return out + '"';
}
std::string term(std::mt19937_64& rng)
{
	const auto pick = [&](size_t n) { return size_t(rng() % n); };
	static const char* const kCompare[] = {"==", "!=", "<", "<=", ">", ">="};
	static const char* const kMatch[] = {"==", "!=", "~=", "!~="};
	const std::string word = kWords[pick(std::size(kWords))];
	static const char* const kShapes[] = {"*",     "?*",   "*a*",   "[a-d]*",
	                                      "*.txt", "*_1?", "[^a]*", "*a"};
	switch (pick(9)) {
	case 0:
		return std::string("rank ") + kCompare[pick(6)] + " " + std::to_string(int(pick(44)) - 22);
	case 1:
		return std::string("score ") + kCompare[pick(6)] + " " +
		       std::to_string(double(pick(11)) / 4.0 - 1.25);
	case 2:
		return std::string("tag ") + kMatch[pick(4)] + " " + quoted(word);
	case 3:
		return std::string("tag ") + kMatch[pick(4)] + " " +
		       quoted(word.substr(0, pick(3)) + kShapes[pick(std::size(kShapes))]);
	case 4:
		return std::string("name ") + kMatch[pick(4)] + " " +
		       quoted(word.substr(0, pick(4)) + kShapes[pick(std::size(kShapes))]);
	case 5:
		return std::string("size ") + kCompare[pick(6)] + " " + std::to_string(pick(8) * 100);
	case 6:
		return std::string("note ") + kMatch[pick(4)] + " " + quoted(word);
	case 7:
		return std::string("name ") + kCompare[pick(6)] + " " + quoted(word);
	default:
		return std::string("tag ") + kCompare[pick(6)] + " " + quoted(word);
	}
}
std::string predicate(std::mt19937_64& rng, unsigned depth)
{
	switch (depth == 0 ? 0 : rng() % 6) {
	case 1:
	case 2:
		return "(" + predicate(rng, depth - 1) + " && " + predicate(rng, depth - 1) + ")";
	case 3:
	case 4:
		return "(" + predicate(rng, depth - 1) + " || " + predicate(rng, depth - 1) + ")";
	case 5:
		return "!(" + predicate(rng, depth - 1) + ")";
	default:
		return term(rng);
	}
}

std::string told(const std::vector<Hit>& hits)
{
	std::string out = std::to_string(hits.size()) + ":";
	for (size_t i = 0; i < hits.size() && i < 6; i++) {
		out += " " + std::to_string(hits[i].directory) + "/" + hits[i].name;
	}
	return out;
}

} // namespace

// `query.same`.
KTEST_CASE(kfs_query, same)
{
	// NOLINTNEXTLINE(concurrency-mt-unsafe)
	const bool full = std::getenv("KAOS_QUERY_FULL") != nullptr;
	const unsigned volumes = full ? 40 : 3, asks = full ? 2500 : 400;
	u64 planned = 0, with_hits = 0, branches = 0;
	for (unsigned v = 0; v < volumes; v++) {
		World w(kt_.seed + v);
		KfsServer s(w.host(), fss::CacheOptions{});
		REQUIRE(s.volume.mount(false));
		KfsClient c(s);
		std::mt19937_64 rng(kt_.seed * 7 + v);
		// Two indexes before the files, one after: built from what is there.
		REQUIRE(make_index(c, s, "rank", kTypeInt32) == 0);
		REQUIRE(make_index(c, s, "tag", kTypeString) == 0);
		Made made;
		bool ok = false;
		build(s, c, rng, 300, made, ok);
		REQUIRE(ok);
		REQUIRE(make_index(c, s, "score", kTypeDouble) == 0);
		for (unsigned i = 0; i < asks; i++) {
			const std::string text = predicate(rng, unsigned(rng() % 4));
			const size_t at = size_t(rng() % made.directories.size());
			const uint32_t fid = at == 0 ? 0 : uint32_t(100 + at - 1);
			std::vector<Hit> want, by_plan, by_scan;
			REQUIRE_MSG(plain(made.model, s.volume, text, made.directories[at], want), say(text));
			const Asked whole = open(c, fid, text, kScan);
			REQUIRE_MSG(whole.status == 0 && whole.scan, say(text));
			REQUIRE_MSG(all(c, whole.number, by_scan) == 0, say(text));
			std::sort(by_scan.begin(), by_scan.end());
			CHECK_MSG(by_scan == want,
			          say(text + " by scan " + told(by_scan) + " want " + told(want)));
			const Asked q = open(c, fid, text);
			if (q.status != 0) {
				// Only for want of an index.
				CHECK_MSG(q.status == fss::kBadValue && q.code == query::kNoIndex, say(text));
				continue;
			}
			REQUIRE_MSG(all(c, q.number, by_plan) == 0, say(text));
			std::sort(by_plan.begin(), by_plan.end());
			CHECK_MSG(by_plan == want,
			          say(text + " by plan " + told(by_plan) + " want " + told(want)));
			planned += q.scan ? 0 : 1;
			with_hits += !q.scan && !want.empty() ? 1 : 0;
			branches += text.find("||") != std::string::npos && !q.scan ? 1 : 0;
		}
		CHECK(s.core->queries() == 0);
	}
	// The test asks what it says: most predicates have a plan, with answers, some with branches.
	CHECK(planned > u64{volumes} * asks / 4 && with_hits > planned / 4 && branches > planned / 20);
}

// `query.fold`: names whose folding changes their length, by the index and by a scan.
KTEST_CASE(kfs_query, fold)
{
	World w(kt_.seed + 1);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	const std::string sharp = std::string("Stra\xc3\x9f") + "e.txt"; // \x9fe would be one byte
	const std::vector<std::string> names = {
	    sharp, "STRASSE.TXT",  "strasse.txt", "Strasbourg",   "\xef\xac\x81le",  "FILE",    "File",
	    "fi",  "cafe\xcc\x81", "CAF\xc3\x89", "caf\xc3\xa9s", "\xc4\xb0stanbul", "istanbul"};
	for (const std::string& n : names) {
		REQUIRE(c.walk(0, n, 10, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(c.close(10) == 0);
	}
	struct Case {
		const char* text;
		std::set<std::string> want;
	};
	const Case kCases[] = {
	    {"name ~= \"strasse*\"", {names[0], names[1], names[2]}},
	    {"name ~= \"STRA\xc3\x9f"
		 "E.txt\"",
		 {names[0], names[1], names[2]}},
	    {"name ~= \"stra??e.txt\"", {names[0], names[1], names[2]}},
	    {"name ~= \"stra?e.txt\"", {}},
	    {"name ~= \"*SS*\"", {names[0], names[1], names[2]}},
	    {"name == \"*ss*\"", {names[2]}},
	    {"name ~= \"file\"", {names[4], names[5], names[6]}},
	    {"name ~= \"\xef\xac\x81*\"", {names[4], names[5], names[6], names[7]}},
	    {"name ~= \"f?le\"", {names[4], names[5], names[6]}},
	    {"name ~= \"caf\xc3\xa9\"", {names[8], names[9]}},
	    {"name == \"caf\xc3\xa9\"", {names[8]}},
	    {"name ~= \"CAFE\xcc\x81*\"", {names[8], names[9], names[10]}},
	    {"name ~= \"stras*\"", {names[0], names[1], names[2], names[3]}},
	};
	for (const Case& k : kCases) {
		for (const uint32_t flags : {uint32_t{0}, kScan}) {
			const Asked q = open(c, 0, k.text, flags);
			REQUIRE_MSG(q.status == 0,
			            say(std::string(k.text) + " status " + std::to_string(q.status) + " code " +
			                std::to_string(q.code)));
			// By the index when no scan was asked for: a pattern does not make it one.
			CHECK_MSG(q.scan == (flags != 0), k.text);
			std::vector<Hit> hits;
			REQUIRE(all(c, q.number, hits) == 0);
			std::set<std::string> got;
			for (const Hit& h : hits) {
				got.insert(h.name);
			}
			CHECK_MSG(
			    got == k.want && got.size() == hits.size(),
			    say(std::string(k.text) + (flags != 0 ? " by scan " : " by index ") + told(hits)));
		}
	}
}

// `query.floor`: nothing from outside the query's directory, with directories that move
// between the steps of the reading.
KTEST_CASE(kfs_query, floor)
{
	World w(kt_.seed + 2);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	const auto dir = [&](uint32_t from, const char* name, uint32_t to) {
		const Walk made = c.walk(from, name, to, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR);
		return made.status == 0 ? u64{made.info.ino} : u64{0};
	};
	// in/{a,b}, out/{c}: 400 files in each of a, b and c, with names that alternate, so each
	// step of the reading has some of every directory.
	const u64 in = dir(0, "in", 1), out = dir(0, "out", 2);
	const u64 a = dir(1, "a", 3), b = dir(1, "b", 4), cc = dir(2, "c", 5);
	REQUIRE(in != 0 && out != 0 && a != 0 && b != 0 && cc != 0);
	for (unsigned i = 0; i < 1200; i++) {
		char name[32];
		std::snprintf(name, sizeof name, "f%04u", i);
		REQUIRE(c.walk(3 + i % 3, name, 10, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(c.close(10) == 0);
	}
	// A client with `in` alone: fid 0 of its own, with the floor there.
	const uint64_t exported = c.export_node(1, kAll);
	REQUIRE(exported != 0);
	KfsClient inner(s, s.session());
	REQUIRE(inner.redeem(exported, 0) == 0);
	for (const uint32_t flags : {uint32_t{0}, kScan}) {
		// Where a, b and c are now.
		std::map<u64, bool> inside{{in, true}, {a, true}, {b, true}, {cc, false}};
		const Asked q = open(inner, 0, "name == \"f*\"", flags);
		REQUIRE(q.status == 0 && q.scan == (flags != 0));
		std::map<u64, unsigned> from;
		unsigned steps = 0, outside = 0;
		for (bool end = false; !end; steps++) {
			std::vector<Hit> hits;
			REQUIRE(step(inner, q.number, hits, end) == 0);
			for (const Hit& h : hits) {
				outside += inside[h.directory] ? 0 : 1;
				from[h.directory]++;
			}
			if (steps == 0) {
				// b leaves, c comes: what the first step knew of them is not true any more.
				REQUIRE(c.rename(1, "b", 2, "b") == 0);
				REQUIRE(c.rename(2, "c", 1, "c") == 0);
				inside[b] = false;
				inside[cc] = true;
			}
		}
		CHECK_MSG(outside == 0, "an entry from outside the query's directory");
		CHECK(steps > 2);
		// All of a; of b what the first step had; of c what came after it.
		CHECK(from[a] == 400 && from[b] > 0 && from[b] < 400 && from[cc] > 0 && from[cc] < 400);
		// And back for the second round.
		REQUIRE(c.rename(2, "b", 1, "b") == 0);
		REQUIRE(c.rename(1, "c", 2, "c") == 0);
	}
	// A query needs QUERY on a directory.
	REQUIRE(c.walk(3, "f0000", 11).status == 0);
	CHECK(open(c, 11, "name == \"f*\"").status == fss::kNotADirectory);
	REQUIRE(c.dup(1, 12, kAll & ~uint32_t{KAOS_FS_QUERY}) == 0);
	CHECK(open(c, 12, "name == \"f*\"").status == kRefused);
}

// `query.token`: a fid for what a query returned, and for nothing else.
KTEST_CASE(kfs_query, token)
{
	World w(kt_.seed + 3);
	KfsServer s(w.host(), fss::CacheOptions{});
	const uint8_t secret[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
	s.core->set_secret(secret);
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	REQUIRE(c.walk(0, "box", 1, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR).status == 0);
	for (const char* name : {"one", "two", "three"}) {
		REQUIRE(c.walk(1, name, 10, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(c.write(10, 0, name) == 0);
		REQUIRE(c.close(10) == 0);
	}
	REQUIRE(c.dup(1, 2, KAOS_FS_READ | KAOS_FS_QUERY) == 0);
	const Asked q = open(c, 2, "name == \"t*\""), other = open(c, 2, "name == \"one\"");
	REQUIRE(q.status == 0 && other.status == 0);
	std::vector<Hit> hits, ones;
	bool end = false;
	REQUIRE(step(c, q.number, hits, end) == 0 && hits.size() == 2);
	REQUIRE(step(c, other.number, ones, end) == 0 && ones.size() == 1);
	const auto redeem = [&](KfsClient& who, uint64_t number, const Hit& h, uint64_t token,
	                        uint32_t to, uint32_t rights = 0) {
		return status_of(
		    who.ask(KAOS_FS_REDEEM, {KfsClient::two(to, rights), token, number, h.ino}));
	};
	// The token opens the node, with the rights of the query's fid at most.
	REQUIRE(redeem(c, q.number, hits[0], hits[0].token, 20) == 0);
	std::string text;
	CHECK(c.read(20, 0, 10, text) == 0 && text == hits[0].name);
	const int32_t wrote = c.write(20, 0, "x");
	CHECK_MSG(wrote == fss::kNotAllowed, say("write " + std::to_string(wrote)));
	CHECK(redeem(c, q.number, hits[1], hits[1].token, 21, KAOS_FS_READ | KAOS_FS_WRITE) ==
	      kRefused);
	CHECK(redeem(c, q.number, hits[1], hits[1].token, 21, KAOS_FS_READ) == 0);
	// Made up; of another node; of another query; from another session.
	CHECK(redeem(c, q.number, hits[1], hits[1].token ^ 1, 22) == fss::kBadValue);
	CHECK(redeem(c, q.number, hits[1], hits[0].token, 22) == fss::kBadValue);
	CHECK(hits[0].token != hits[1].token && hits[0].token != ones[0].token);
	CHECK(redeem(c, q.number, ones[0], ones[0].token, 22) == fss::kBadValue);
	CHECK(redeem(c, other.number, hits[0], hits[0].token, 22) == fss::kBadValue);
	KfsClient stranger(s);
	CHECK(redeem(stranger, q.number, hits[0], hits[0].token, 22) == fss::kBadValue);
	const Asked theirs = open(stranger, 0, "name == \"t*\"");
	REQUIRE(theirs.status == 0);
	CHECK(redeem(stranger, theirs.number, hits[0], hits[0].token, 22) == fss::kBadValue);
	// A closed query's tokens are worth nothing.
	CHECK(status_of(c.ask(KAOS_FS_QUERY_NEXT, {q.number, 0})) == 0);
	CHECK(redeem(c, q.number, hits[0], hits[0].token, 22) == fss::kBadValue);
	// A session has 32 queries at most, and its end closes them.
	unsigned opened = 0;
	while (open(stranger, 0, "name == \"t*\"").status == 0 && opened < 100) {
		opened++;
	}
	CHECK(opened == 31);
	CHECK(open(stranger, 0, "name == \"t*\"").status == fss::kNoMemory);
	const uint32_t before = s.core->queries();
	s.core->badge_gone(stranger.badge());
	CHECK(s.core->queries() == before - 32);
}

// What the disk still has to bring changes no answer: a query right after the mount, whose every
// step misses, finds what the same query finds again.
KTEST_CASE(kfs_query, cold)
{
	constexpr unsigned kFiles = 3000;
	World w(kt_.seed + 9);
	{
		KfsServer s(w.host(), fss::CacheOptions{});
		REQUIRE(s.volume.mount(false));
		KfsClient c(s);
		for (unsigned f = 0; f < kFiles; f++) {
			REQUIRE(c.walk(0, "file-" + std::to_string(f), 10, kAll, KAOS_FS_WALK_CREATE).status ==
			        0);
			REQUIRE(c.close(10) == 0);
		}
		REQUIRE(s.volume.unmount());
	}
	for (const char* const text : {"name == file-*", "name == *", "size == 0"}) {
		KfsServer s(w.host(), fss::CacheOptions{});
		REQUIRE(s.volume.mount(false));
		KfsClient c(s);
		std::vector<Hit> first, again;
		REQUIRE(ask_all(c, 0, text, 0, first) == 0 && ask_all(c, 0, text, 0, again) == 0);
		CHECK_MSG(first.size() >= kFiles && first == again, "a query loses what was not in memory");
	}
}

// HLD-06-D11: a live query is judged at the commit. What a power cut could undo is told to nobody,
// and what changed there and back in one transaction neither.
KTEST_CASE(kfs_query, live_commit)
{
	World w(kt_.seed + 10);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	REQUIRE(make_index(c, s, "rank", kTypeInt32) == 0);
	NoticeEnd ring;
	REQUIRE(ring.open(*s.core, c.badge()));
	const Asked q = open(c, 0, "rank == 1", KAOS_FS_QUERY_LIVE);
	REQUIRE(q.status == 0);
	std::vector<Hit> hits;
	for (bool end = false; !end;) {
		REQUIRE(step(c, q.number, hits, end) == 0);
	}
	u64 now = 1;
	const auto told = [&] {
		for (unsigned i = 0; i < 100; i++) {
			s.core->tick(++now);
		}
		std::vector<Told> got;
		CHECK(ring.drain(got));
		return got;
	};
	const auto rank = [&](int32_t to) { return set_attr(c, 10, "rank", kTypeInt32, raw(to)) == 0; };
	REQUIRE(c.walk(0, "one", 10, kAll, KAOS_FS_WALK_CREATE).status == 0 && rank(1));
	CHECK_MSG(told().empty(), "a live query is told of what a power cut can undo");
	(void)s.volume.tend(true);
	std::vector<Told> got = told();
	CHECK(got.size() == 1 && got[0].opcode == KAOS_FS_NOTE_CREATED && got[0].name == "one");
	REQUIRE(rank(2) && rank(1));
	(void)s.volume.tend(true);
	CHECK_MSG(told().empty(), "a live query is told of a state between two commits");
	// It changes again before anybody has looked at the commit: both are told, in their order.
	REQUIRE(rank(2));
	(void)s.volume.tend(true);
	REQUIRE(rank(1));
	got = told();
	CHECK(got.size() == 1 && got[0].opcode == KAOS_FS_NOTE_REMOVED);
	(void)s.volume.tend(true);
	got = told();
	CHECK(got.size() == 1 && got[0].opcode == KAOS_FS_NOTE_CREATED);
	// Another name of the same node, and one of its two names less.
	REQUIRE(c.link(10, 0, "two") == 0);
	(void)s.volume.tend(true);
	got = told();
	CHECK(got.size() == 1 && got[0].opcode == KAOS_FS_NOTE_CREATED && got[0].name == "two");
	REQUIRE(c.remove(0, "one") == 0);
	(void)s.volume.tend(true);
	got = told();
	CHECK(got.size() == 1 && got[0].opcode == KAOS_FS_NOTE_REMOVED && got[0].name == "one");
	// More nodes than are remembered: the query is told to ask again, once.
	for (unsigned i = 0; i < 17'000; i++) {
		REQUIRE(c.walk(0, "m" + std::to_string(i), 11, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(c.close(11) == 0);
	}
	(void)s.volume.tend(true);
	got = told();
	CHECK(got.size() == 1 && got[0].opcode == KAOS_FS_NOTE_OVERFLOW);
}

// `query.time` on the host: 100,000 files, and everything that the query needs in memory.
KTEST_CASE(kfs_query, time)
{
	constexpr unsigned kDirs = 100, kFiles = 1000;
	World w(kt_.seed + 8, 8 * kUnits);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	for (unsigned d = 0; d < kDirs; d++) {
		REQUIRE(
		    c.walk(0, "d" + std::to_string(d), 1, kAll, KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR)
		        .status == 0);
		for (unsigned f = 0; f < kFiles; f++) {
			const std::string name = "file-" + std::to_string(d * kFiles + f) + ".txt";
			REQUIRE(c.walk(1, name, 10, kAll, KAOS_FS_WALK_CREATE).status == 0);
			REQUIRE(c.close(10) == 0);
		}
		REQUIRE(c.close(1) == 0);
		(void)s.volume.tend(true);
	}
	const auto took = [&](const std::string& text, size_t want, unsigned times) {
		double best = 1e9;
		for (unsigned i = 0; i < times; i++) {
			std::vector<Hit> hits;
			const auto start = std::chrono::steady_clock::now();
			const int32_t status = ask_all(c, 0, text, 0, hits);
			const std::chrono::duration<double, std::milli> ms =
			    std::chrono::steady_clock::now() - start;
			CHECK(status == 0 && hits.size() == want);
			best = std::min(best, ms.count());
		}
		return best;
	};
	const double one = took("name == file-77777.txt", 1, 20);
	const double part = took("name == *7777*", 19, 5);
	const double none = took("name == *nowhere*", 0, 5);
	std::printf("query.time: one name %.3f ms, a part of the name %.1f ms, no hit %.1f ms\n", one,
	            part, none);
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
	constexpr double kSlower = 10;
#else
	constexpr double kSlower = 1;
#endif
	CHECK_MSG(one < 1 * kSlower, "a name takes more than 1 ms");
	CHECK_MSG(part < 100 * kSlower && none < 100 * kSlower,
	          "a part of a name takes more than 100 ms");
}

// The calls for indexes, an index that is built from what is there, and the text's errors.
KTEST_CASE(kfs_query, indexes)
{
	World w(kt_.seed + 4);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	for (unsigned i = 0; i < 500; i++) {
		REQUIRE(c.walk(0, "n" + std::to_string(i), 10, kAll, KAOS_FS_WALK_CREATE).status == 0);
		REQUIRE(set_attr(c, 10, "count", kTypeInt32, raw(int32_t(i % 50))) == 0);
		REQUIRE(c.close(10) == 0);
	}
	std::vector<Hit> hits, scanned;
	CHECK(open(c, 0, "count == 7").code == query::kNoIndex);
	REQUIRE(ask_all(c, 0, "count == 7", KAOS_FS_QUERY_SCAN, scanned) == 0);
	CHECK(scanned.size() == 10);
	// MANAGE is needed.
	REQUIRE(c.dup(0, 1, kAll & ~uint32_t{KAOS_FS_MANAGE}) == 0);
	CHECK(status_of(c.ask(KAOS_FS_INDEX_CREATE, {1, kTypeInt32}, "count")) == kRefused);
	REQUIRE(status_of(c.ask(KAOS_FS_INDEX_CREATE, {0, kTypeInt32}, "count")) == 0);
	CHECK(status_of(c.ask(KAOS_FS_INDEX_CREATE, {0, kTypeInt32}, "count")) == fss::kFileExists);
	// While it is built, a query that needs it waits for nobody: BUSY, or a scan.
	CHECK(open(c, 0, "count == 7").status == fss::kBusy);
	REQUIRE(ask_all(c, 0, "count == 7", KAOS_FS_QUERY_SCAN, hits) == 0);
	CHECK(hits.size() == 10);
	for (unsigned i = 0; i < 100'000 && s.volume.tend(true); i++) {
	}
	const Asked q = open(c, 0, "count == 7");
	REQUIRE(q.status == 0 && !q.scan);
	REQUIRE(all(c, q.number, hits) == 0);
	std::sort(hits.begin(), hits.end());
	std::sort(scanned.begin(), scanned.end());
	CHECK(hits == scanned);
	// The list: the four that every volume has, and this one.
	std::map<std::string, std::pair<uint32_t, uint64_t>> listed;
	for (uint64_t cookie = 0;;) {
		const Answer a = c.ask(KAOS_FS_INDEX_LIST, {cookie});
		REQUIRE(a.tag == KAOS_FS_DONE);
		if (a.words[0] == 0) {
			break;
		}
		CHECK(a.words[1] >> 32 == 0 && a.words[3] == 1000);
		listed[std::string(a.bytes.begin(), a.bytes.end())] = {uint32_t(a.words[1]), a.words[2]};
		cookie = a.words[0];
	}
	CHECK(listed.size() == 5 && listed.count("name") == 1 && listed.count("size") == 1 &&
	      listed.count("last_modified") == 1 && listed.count("created") == 1);
	CHECK(listed["count"].first == kTypeInt32 && listed["count"].second == 500);
	CHECK(status_of(c.ask(KAOS_FS_INDEX_REMOVE, {0}, "name")) == fss::kNotAllowed);
	CHECK(status_of(c.ask(KAOS_FS_INDEX_REMOVE, {1}, "count")) == kRefused);
	CHECK(status_of(c.ask(KAOS_FS_INDEX_REMOVE, {0}, "count")) == 0);
	CHECK(open(c, 0, "count == 7").code == query::kNoIndex);
	// The text's errors come with their place; PARSE_ONLY opens nothing.
	const Asked bad = open(c, 0, "name == \"a\" &&");
	CHECK(bad.status == fss::kBadValue && bad.code == query::kAttributeExpected && bad.place == 14);
	const uint32_t open_before = s.core->queries();
	CHECK(open(c, 0, "name == \"a\"", KAOS_FS_QUERY_PARSE_ONLY).status == 0);
	CHECK(open(c, 0, "name @ \"a\"", KAOS_FS_QUERY_PARSE_ONLY).status == fss::kBadValue);
	CHECK(s.core->queries() == open_before);
	CHECK(open(c, 0, "name == \"a\"", 1u << 9).status == 1000 + KAOS_FS_BAD_REQUEST);
}

// `query.live`: random work while a program reads a live query's first answer in pieces. The
// first answer and the updates together are what a new query answers.
KTEST_CASE(kfs_query, live)
{
	// NOLINTNEXTLINE(concurrency-mt-unsafe)
	const bool full = std::getenv("KAOS_QUERY_FULL") != nullptr;
	const unsigned changes = full ? 60'000 : 5'000;
	World w(kt_.seed + 6);
	KfsServer s(w.host(), fss::CacheOptions{});
	REQUIRE(s.volume.mount(false));
	KfsClient c(s);
	std::mt19937_64 rng(kt_.seed + 9);
	const auto pick = [&](size_t n) { return size_t(rng() % n); };
	REQUIRE(make_index(c, s, "rank", kTypeInt32) == 0);
	const uint32_t kMakeDir = KAOS_FS_WALK_CREATE | KAOS_FS_WALK_MAKE_DIR;
	// Fids: 1 top, 2 top/x, 3 top/y, 4 out; x moves between top and out.
	REQUIRE(c.walk(0, "top", 1, kAll, kMakeDir).status == 0);
	REQUIRE(c.walk(1, "x", 2, kAll, kMakeDir).status == 0);
	REQUIRE(c.walk(1, "y", 3, kAll, kMakeDir).status == 0);
	REQUIRE(c.walk(0, "out", 4, kAll, kMakeDir).status == 0);
	bool x_inside = true;
	std::vector<std::pair<uint32_t, std::string>> files; // directory fid, name
	uint32_t made = 0;
	const auto set_rank = [&](uint32_t dir, const std::string& name, int32_t rank) {
		return c.walk(dir, name, 10).status == 0 &&
		       set_attr(c, 10, "rank", kTypeInt32, raw(rank)) == 0 && c.close(10) == 0;
	};
	const auto create = [&](uint32_t dir) {
		const std::string name = "f" + std::to_string(made++);
		if (c.walk(dir, name, 10, kAll, KAOS_FS_WALK_CREATE).status != 0 || c.close(10) != 0) {
			return false;
		}
		files.emplace_back(dir, name);
		return set_rank(dir, name, int32_t(pick(1000)));
	};
	for (unsigned i = 0; i < 900; i++) {
		REQUIRE(create(uint32_t(2 + pick(3))));
	}

	NoticeEnd ring;
	// A live query's updates need the ring.
	const char* const kText = "rank >= 100";
	CHECK(open(c, 1, kText, KAOS_FS_QUERY_LIVE).status == 1000 + KAOS_FS_BAD_REQUEST);
	REQUIRE(ring.open(*s.core, c.badge()));
	using Entry = std::tuple<u64, std::string, u64>; // directory, name, node
	std::set<Entry> have;
	Asked q;
	bool end = true, opened = false;
	unsigned asked_again = 0, read_while = 0, compared = 0, told = 0, tokens = 0;
	const auto begin = [&] {
		if (opened) {
			(void)c.ask(KAOS_FS_QUERY_NEXT, {q.number, 0});
		}
		q = open(c, 1, kText, KAOS_FS_QUERY_LIVE);
		opened = q.status == 0;
		end = false;
		have.clear();
		return opened && !q.scan;
	};
	bool ok = true;
	u64 now = 1;
	const auto tick = [&] { // until nothing is left to be told
		s.core->tick(++now);
		for (unsigned i = 0; i < 10'000 && s.core->next_tick() != 0; i++) {
			s.core->tick(++now);
		}
	};
	const auto take = [&] {
		tick();
		std::vector<Told> got;
		ok = ok && ring.drain(got);
		for (const Told& t : got) {
			ok = ok && t.kind == KAOS_FS_NOTE_QUERY && t.cookie == 0;
			told++;
			if (t.opcode == KAOS_FS_NOTE_CREATED) {
				have.insert({t.directory, t.name, t.ino});
				if (tokens < 20) { // the notice's token opens the node
					tokens++;
					ok = ok &&
					     status_of(c.ask(KAOS_FS_REDEEM,
					                     {KfsClient::two(20, 0), t.to, q.number, t.ino})) == 0 &&
					     c.close(20) == 0;
				}
			} else if (t.opcode == KAOS_FS_NOTE_REMOVED) {
				have.erase({t.directory, t.name, t.ino});
			} else if (t.opcode == KAOS_FS_NOTE_OVERFLOW) {
				// A directory changed sides: ask again.
				asked_again++;
				ok = ok && begin();
			} else {
				ok = false;
			}
		}
	};
	REQUIRE(begin());
	for (unsigned i = 0; i < changes && ok; i++) {
		const size_t what = pick(100);
		const size_t at = files.empty() ? 0 : pick(files.size());
		if (what < 20 || files.size() < 300) {
			REQUIRE(create(uint32_t(2 + pick(3))));
		} else if (what < 60) {
			// A new value: an entry may move over the place where the program reads.
			REQUIRE(set_rank(files[at].first, files[at].second, int32_t(pick(1000))));
		} else if (what < 75) {
			REQUIRE(c.remove(files[at].first, files[at].second) == 0);
			files.erase(files.begin() + ptrdiff_t(at));
		} else if (what < 95) {
			const uint32_t to = uint32_t(2 + pick(3));
			const std::string name = "m" + std::to_string(made++);
			REQUIRE(c.rename(files[at].first, files[at].second, to, name) == 0);
			files[at] = {to, name};
		} else if (what < 97) {
			const std::string name = "l" + std::to_string(made++);
			const uint32_t to = uint32_t(2 + pick(3));
			REQUIRE(c.walk(files[at].first, files[at].second, 10).status == 0);
			REQUIRE(c.link(10, to, name) == 0 && c.close(10) == 0);
			files.emplace_back(to, name);
		} else if (what == 97) {
			// x leaves the query's directory, or comes back, with all that is in it.
			REQUIRE(c.rename(x_inside ? 1 : 4, "x", x_inside ? 4 : 1, "x") == 0);
			x_inside = !x_inside;
		} else if (end && what == 98) {
			REQUIRE(begin()); // a new first answer, read in pieces again
		}
		take();
		if (!end && pick(25) == 0) {
			std::vector<Hit> hits;
			REQUIRE(step(c, q.number, hits, end) == 0);
			read_while++;
			for (const Hit& h : hits) {
				have.insert({h.directory, h.name, h.ino});
			}
		}
		// What is told is what a commit has brought; the query may then have to ask again.
		if (i % 20 == 0) {
			(void)s.volume.tend(true);
			take();
		} else if (pick(40) == 0) {
			(void)s.volume.tend(true); // and so the nodes change again that are not judged yet
			continue;
		}
		if (end && i % 20 == 0) {
			std::vector<Hit> fresh;
			REQUIRE(ask_all(c, 1, kText, 0, fresh) == 0);
			std::set<Entry> want;
			for (const Hit& h : fresh) {
				want.insert({h.directory, h.name, h.ino});
			}
			compared++;
			if (have != want) {
				std::string missing, extra;
				for (const Entry& e : want) {
					missing += have.contains(e) ? "" : " " + std::get<1>(e);
				}
				for (const Entry& e : have) {
					extra += want.contains(e) ? "" : " " + std::get<1>(e);
				}
				CHECK_MSG(false, say("the live answer at change " + std::to_string(i) +
				                     " lacks:" + missing.substr(0, 200) +
				                     " has too much:" + extra.substr(0, 200)));
				break;
			}
		}
	}
	CHECK(ok);
	// The test asks what it says.
	CHECK(asked_again > 5 && read_while > 30 && compared > 50 && told > changes / 10);

	// The query's directory is removed: the query is told that it has ended.
	REQUIRE(c.walk(0, "brief", 30, kAll, kMakeDir).status == 0);
	const Asked brief = open(c, 30, kText, KAOS_FS_QUERY_LIVE);
	REQUIRE(brief.status == 0);
	(void)s.volume.tend(true);
	take();
	REQUIRE(c.remove(0, "brief") == 0);
	std::vector<Told> last;
	tick();
	CHECK(ring.drain(last) && last.empty()); // a power cut could still undo it
	(void)s.volume.tend(true);
	tick();
	CHECK(ring.drain(last));
	CHECK(last.size() == 1 && last[0].opcode == KAOS_FS_NOTE_QUERY_END &&
	      last[0].kind == KAOS_FS_NOTE_QUERY);
	// Live queries end with their ring.
	const uint32_t before = s.core->queries();
	s.core->notices_close(c.badge());
	CHECK(s.core->queries() == before - 2);
}
