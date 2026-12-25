// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Operations as values, so that a test can run the same ones on the engine and on the model,
// print them, and make a failing sequence shorter.
#pragma once

#include "model.hpp"
#include "oracle.hpp"

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <random>
#include <sstream>

namespace kaos::test {

// Letters that only `n` and `seed` say. A Do whose data it is names the seed.
inline std::string filler(std::size_t n, u64 seed)
{
	std::string s(n, '\0');
	u64 x = seed * 0x9E3779B97F4A7C15 + 1;
	for (std::size_t i = 0; i < n; i++) {
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		s[i] = char('A' + x % 26);
	}
	return s;
}

struct Do {
	enum Kind : u8 {
		File,
		Dir,
		Symlink,
		Link,
		Remove,
		Rename,
		Write,
		Append,
		Resize,
		SetAttr,
		RemoveAttr,
		Chmod,
		Hold,
		Release,
		Reserve,   // PREALLOCATE: `b` and `number` are the place and the length
		WriteAttr, // a part of a value, at `b`
		Commit,
		Sync,
		Trim,
		Settle,
		Index, // of the attribute `name`, of type `number`
		Unindex,
		Build // one step of what waits in the background
	} kind = Commit;
	u64 a = 0, b = 0; // nodes, or a directory and a size
	std::string name, other, data;
	u32 number = 0;
	u64 seed = 0; // not 0: `data` is filler(size, seed)

	Do& fill(std::size_t n, u64 from)
	{
		seed = from | 1;
		data = filler(n, seed);
		return *this;
	}

	static constexpr const char* const kNames[] = {
	    "File",   "Dir",     "Symlink",    "Link",   "Remove", "Rename",  "Write",   "Append",
	    "Resize", "SetAttr", "RemoveAttr", "Chmod",  "Hold",   "Release", "Reserve", "WriteAttr",
	    "Commit", "Sync",    "Trim",       "Settle", "Index",  "Unindex", "Build"};

	bool operator==(const Do&) const = default;

	// A line that parse() reads: LLD-12.5 §4.7, a case that is printed is the case that is run.
	std::string text() const
	{
		std::string out = kNames[std::size_t(kind) % std::size(kNames)];
		const auto word = [&out](const char* what, const std::string& value) {
			out += std::string(" ") + what + "=" + value;
		};
		if (a != 0 || b != 0) {
			word("a", std::to_string(a));
			word("b", std::to_string(b));
		}
		if (!name.empty()) {
			word("name", hex(name));
		}
		if (!other.empty()) {
			word("other", hex(other));
		}
		if (number != 0) {
			word("number", std::to_string(number));
		}
		if (seed != 0 && data == filler(data.size(), seed)) {
			word("filler", std::to_string(data.size()) + ":" + std::to_string(seed));
		} else if (!data.empty()) {
			word("data", hex(data));
		}
		return out;
	}
	static std::optional<Do> parse(const std::string& line)
	{
		std::istringstream in(line);
		std::string word;
		in >> word;
		Do d;
		const auto* const it = std::find(std::begin(kNames), std::end(kNames), word);
		if (it == std::end(kNames)) {
			return std::nullopt;
		}
		d.kind = Kind(it - std::begin(kNames));
		while (in >> word) {
			const std::size_t is = word.find('=');
			if (is == std::string::npos) {
				return std::nullopt;
			}
			const std::string what = word.substr(0, is), value = word.substr(is + 1);
			const auto number = [](const std::string& s) {
				return u64(std::strtoull(s.c_str(), nullptr, 10));
			};
			if (what == "a") {
				d.a = number(value);
			} else if (what == "b") {
				d.b = number(value);
			} else if (what == "number") {
				d.number = u32(number(value));
			} else if (what == "name") {
				d.name = unhex(value);
			} else if (what == "other") {
				d.other = unhex(value);
			} else if (what == "data") {
				d.data = unhex(value);
			} else if (what == "filler" && value.find(':') != std::string::npos) {
				d.seed = number(value.substr(value.find(':') + 1));
				d.data = filler(number(value), d.seed);
			} else {
				return std::nullopt;
			}
		}
		return d;
	}

  private:
	// Letters, digits and a few signs as they are, all others as %xx.
	static std::string hex(const std::string& s)
	{
		std::string out;
		for (const char c : s) {
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
			    c == '/' || c == ':' || c == '.' || c == '-' || c == '_') {
				out.push_back(c);
			} else {
				static const char digits[] = "0123456789abcdef";
				out += {'%', digits[u8(c) >> 4], digits[u8(c) & 15]};
			}
		}
		return out;
	}
	static std::string unhex(const std::string& s)
	{
		std::string out;
		for (std::size_t i = 0; i < s.size(); i++) {
			if (s[i] == '%' && i + 2 < s.size()) {
				out.push_back(char(std::strtoul(s.substr(i + 1, 2).c_str(), nullptr, 16)));
				i += 2;
			} else {
				out.push_back(s[i]);
			}
		}
		return out;
	}
};

struct Runner {
	Fs& fs;
	Model model;
	std::vector<Model>
	    after;               // after[n]: the model when n operations had been done; with a sim only
	BlockSim* sim = nullptr; // marks go here
	u64 done = 0;
	std::string wrong; // where engine and model disagreed

	Runner(Fs& f, BlockSim* s) : fs(f), model(f.clock.time), sim(s)
	{
		kfs::Inode root{};
		if (fs.run([&] { return fs.engine.stat(1, root); }).done()) {
			model.nodes[1].modified = root.modified;
			model.nodes[1].created = root.created;
		}
		after.push_back(model);
		fs.events.on_closed = [this](u64 txn, u64 ops) {
			if (sim != nullptr) {
				sim->mark(Promise::closed_mark(txn, ops));
			}
		};
	}

	// One operation on both. False: they disagree, or the engine failed where it must not.
	bool apply(const Do& d)
	{
		fs.clock.time += 1000;
		const kfs::i64 now = fs.clock.time;
		kfs::Step s;
		Error want = Error::None;
		const auto bytes = [](const std::string& v) {
			return kfs::Bytes{reinterpret_cast<const u8*>(v.data()), v.size()};
		};
		const auto engine = [&]() -> kfs::Step {
			u64 ino = 0;
			switch (d.kind) {
			case Do::File:
				return fs.create(d.a, d.name, kfs::kModeFile | 0644, ino);
			case Do::Dir:
				return fs.create(d.a, d.name, kfs::kModeDir | 0755, ino);
			case Do::Symlink:
				return fs.create(d.a, d.name, kfs::kModeLink | 0777, ino, d.other);
			case Do::Link:
				return fs.run([&] { return fs.engine.link(d.a, d.name, d.b); });
			case Do::Remove:
				return fs.run([&] { return fs.engine.remove(d.a, d.name); });
			case Do::Rename:
				return fs.run([&] { return fs.engine.rename(d.a, d.name, d.b, d.other); });
			case Do::Write:
				return fs.run([&] { return fs.engine.write(d.a, d.b, bytes(d.data)); });
			case Do::Append: {
				kfs::Inode n{};
				const kfs::Step st = fs.run([&] { return fs.engine.stat(d.a, n); });
				return st.done()
				           ? fs.run([&] { return fs.engine.write(d.a, n.size, bytes(d.data)); })
						   : st;
			}
			case Do::Resize:
				return fs.run([&] { return fs.engine.set_size(d.a, d.b); });
			case Do::SetAttr:
				return fs.run(
				    [&] { return fs.engine.set_attr(d.a, d.name, d.number, bytes(d.data)); });
			case Do::WriteAttr:
				return fs.run([&] {
					return fs.engine.attr_write(d.a, d.name, d.number, d.b, bytes(d.data), false);
				});
			case Do::Reserve:
				return fs.run([&] { return fs.engine.preallocate(d.a, d.b, d.number); });
			case Do::RemoveAttr:
				return fs.run([&] { return fs.engine.remove_attr(d.a, d.name); });
			case Do::Index:
				return fs.run([&] { return fs.engine.create_index(d.name, d.number); });
			case Do::Unindex:
				return fs.run([&] { return fs.engine.remove_index(d.name); });
			case Do::Chmod:
				return fs.run([&] {
					return fs.engine.set_stat(d.a,
					                          {.what = kfs::StatChange::Mode, .mode = d.number});
				});
			default:
				return {};
			}
		};
		switch (d.kind) {
		case Do::Commit:
			return fs.commit().done();
		case Do::Sync: {
			if (!fs.commit().done()) {
				return false;
			}
			if (sim != nullptr) {
				sim->mark(Promise::synced_mark(done));
			}
			return true;
		}
		case Do::Trim:
			fs.engine.trim(0);
			fs.pages.forget();
			return true;
		case Do::Settle:
			return fs.settle().done();
		case Do::Build: {
			bool more = false;
			return fs.run([&] { return fs.engine.background_step(more); }).done();
		}
		case Do::Hold:
			if (model.nodes.contains(d.a)) {
				fs.engine.hold(d.a);
				model.hold(d.a);
			}
			return true;
		case Do::Release:
			if (model.open.contains(d.a)) {
				fs.engine.release(d.a);
				model.release(d.a);
				return fs.settle().done();
			}
			return true;
		default:
			break;
		}
		s = engine();
		if (s.error == Error::Full) {
			// A commit or two bring space back (LLD-06.4 §4.8): once.
			if (!fs.commit().done() || !fs.commit().done()) {
				wrong = "a commit failed";
				return false;
			}
			s = engine();
			if (s.error == Error::Full) {
				return true; // full for good: neither has done it
			}
		}
		u64 ino = 0;
		Model next = model;
		switch (d.kind) {
		case Do::File:
			want = next.create(d.a, d.name, kfs::kModeFile | 0644, "", now, ino);
			break;
		case Do::Dir:
			want = next.create(d.a, d.name, kfs::kModeDir | 0755, "", now, ino);
			break;
		case Do::Symlink:
			want = next.create(d.a, d.name, kfs::kModeLink | 0777, d.other, now, ino);
			break;
		case Do::Link:
			want = next.link(d.a, d.name, d.b, now);
			break;
		case Do::Remove:
			want = next.remove(d.a, d.name, now);
			break;
		case Do::Rename:
			want = next.rename(d.a, d.name, d.b, d.other, now);
			break;
		case Do::Write:
			want = next.write(d.a, d.b, d.data, now);
			break;
		case Do::Append:
			want = next.nodes.contains(d.a)
			           ? next.write(d.a, next.nodes[d.a].data.size(), d.data, now)
			           : Error::NoEntry;
			break;
		case Do::Resize:
			want = next.set_size(d.a, d.b, now);
			break;
		case Do::SetAttr:
			want = next.set_attr(d.a, d.name, d.number, d.data);
			break;
		case Do::WriteAttr:
			want = next.write_attr(d.a, d.name, d.number, d.b, d.data);
			break;
		case Do::Reserve:
			want = next.reserve(d.a, d.b, d.number, now);
			break;
		case Do::RemoveAttr:
			want = next.remove_attr(d.a, d.name);
			break;
		case Do::Index:
			want = next.indexes.emplace(d.name, d.number).second ? Error::None : Error::Exists;
			break;
		case Do::Unindex:
			want = next.indexes.erase(d.name) != 0 ? Error::None : Error::NoEntry;
			break;
		case Do::Chmod:
			want = next.nodes.contains(d.a) ? Error::None : Error::NoEntry;
			if (want == Error::None) {
				next.nodes[d.a].mode = (next.nodes[d.a].mode & kfs::kModeType) | d.number;
			}
			break;
		default:
			break;
		}
		if (s.kind == kfs::Step::Miss || s.error != want) {
			wrong = d.text() + ": the engine says '" + kfs::error_name(s.error) + "', the model '" +
			        kfs::error_name(want) + "'";
			return false;
		}
		if (want == Error::None) {
			const bool counted = !(d.kind == Do::Write && d.data.empty()) &&
			                     !(d.kind == Do::Append && d.data.empty());
			model = std::move(next);
			if (counted) {
				done++;
				if (sim != nullptr) {
					after.push_back(model);
				}
			}
			if (fs.engine.ops() != done) {
				wrong = d.text() + ": the engine counts " + std::to_string(fs.engine.ops()) +
				        " operations, the test " + std::to_string(done);
				return false;
			}
		}
		return true;
	}
};

// A random operation on what the model has: mostly ones that can work.
inline Do random_do(std::mt19937_64& rng, const Model& m, unsigned names = 6)
{
	std::vector<u64> dirs, files, all;
	for (const auto& [ino, n] : m.nodes) {
		all.push_back(ino);
		if (n.links == 0) {
			if ((n.mode & kfs::kModeType) == kfs::kModeFile) {
				files.push_back(ino);
			}
		} else if (n.dir()) {
			dirs.push_back(ino);
		} else if ((n.mode & kfs::kModeType) == kfs::kModeFile) {
			files.push_back(ino);
		}
	}
	const auto pick = [&](const std::vector<u64>& v) {
		return v.empty() ? 99 : v[rng() % v.size()];
	};
	const auto name = [&] { return "n" + std::to_string(rng() % names); };
	const auto size = [&]() -> u64 {
		switch (rng() % 6) {
		case 0:
			return rng() % 64;
		case 1:
			return rng() % 4000;
		case 2:
			return 4096 * (1 + rng() % 4);
		case 3:
			return rng() % 40000;
		case 4:
			return rng() % 300000;
		default:
			return rng() % 9000;
		}
	};
	Do d;
	const unsigned r = unsigned(rng() % 100);
	const u64 dir = pick(dirs);
	if (r < 12) {
		d = {.kind = Do::File, .a = dir, .name = name()};
	} else if (r < 18) {
		d = {.kind = Do::Dir, .a = dir, .name = name()};
	} else if (r < 21) {
		d = {.kind = Do::Symlink, .a = dir, .name = name(), .other = "to/" + name()};
	} else if (r < 25) {
		d = {.kind = Do::Link, .a = dir, .b = pick(files), .name = name()};
	} else if (r < 35) {
		d = {.kind = Do::Remove, .a = dir, .name = name()};
	} else if (r < 45) {
		d = {.kind = Do::Rename, .a = dir, .b = pick(dirs), .name = name(), .other = name()};
	} else if (r < 60) {
		d = {.kind = Do::Write, .a = pick(files), .b = size()};
		d.fill(size(), rng());
	} else if (r < 68) {
		d = {.kind = Do::Append, .a = pick(files)};
		d.fill(size() % 20000, rng());
	} else if (r < 75) {
		d = {.kind = Do::Resize, .a = pick(files), .b = size()};
	} else if (r < 83) {
		const bool number = rng() % 2 == 0;
		const u32 value = u32(rng() % 50);
		d = {.kind = Do::SetAttr,
		     .a = pick(all),
		     .name = number ? "test:n" : "test:tag",
		     .number = number ? kfs::kTypeInt32 : kfs::kTypeString};
		if (number) {
			d.data = std::string(reinterpret_cast<const char*>(&value), 4);
		} else {
			d.fill(rng() % 5 == 0 ? 3000 + rng() % 9000 : 1 + rng() % 12, rng());
		}
	} else if (r < 87) {
		d = {
		    .kind = Do::RemoveAttr, .a = pick(all), .name = rng() % 2 == 0 ? "test:n" : "test:tag"};
	} else if (r < 88) {
		// Long ones and short ones take turns under one name: from the tree into extents and back.
		d = {.kind = rng() % 3 == 0 ? Do::SetAttr : Do::WriteAttr,
		     .a = pick(all),
		     .name = "test:tag",
		     .number = kfs::kTypeString};
		d.fill(rng() % 3 == 0 ? 60000 + rng() % 90000 : rng() % 9000, rng());
		d.b = d.kind == Do::WriteAttr ? rng() % 100000 : 0;
	} else if (r < 89) {
		d = {.kind = Do::Reserve, .a = pick(files), .b = size(), .number = u32(1 + size())};
	} else if (r < 90) {
		d = {.kind = Do::Chmod, .a = pick(all), .number = u32(rng() % 01000)};
	} else if (r < 93) {
		d = {.kind = Do::Hold, .a = pick(files)};
	} else if (r < 96) {
		d = {.kind = Do::Release, .a = m.open.empty() ? 0 : *m.open.begin()};
	} else if (r < 98) {
		d = {.kind = Do::Commit};
	} else {
		d = {.kind = Do::Trim};
	}
	return d;
}

} // namespace kaos::test
