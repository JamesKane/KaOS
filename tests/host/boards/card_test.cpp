// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-12.3 §8.1's host tests of the SD card and the boot script. The reader that checks the cards
// is mkimage's own, written apart from the writer; `card.tools` (CMake) has other programs read
// one.
#include "image.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <kaos/ktest/ktest.hpp>
#include <random>
#include <unistd.h>

using namespace kaos::image;

namespace {

struct Place { // a directory that goes away
	std::filesystem::path dir;
	Place()
	{
		std::string t = (std::filesystem::temp_directory_path() / "kaos-card-XXXXXX").string();
		dir = mkdtemp(t.data());
	}
	~Place() { std::filesystem::remove_all(dir); }
	Place(const Place&) = delete;
	Place& operator=(const Place&) = delete;
	std::string at(const char* name) const { return (dir / name).string(); }
};

Data random_bytes(std::mt19937_64& rng, std::size_t n)
{
	Data d(n);
	std::ranges::generate(d, [&] { return std::uint8_t(rng()); });
	return d;
}

Card sample()
{
	Card c;
	c.name = "sample";
	c.boot_bytes = 256 * kMiB;
	c.time = 1766000000;
	c.files = {{"boot.scr", Data(100, 1)}, {"kaos/kernel", Data(5000, 2)}, {"kaos/empty.env", {}}};
	return c;
}

bool same_bytes(const std::string& a, const std::string& b) // a MiB at a time: cards are large
{
	if (std::filesystem::file_size(a) != std::filesystem::file_size(b)) {
		return false;
	}
	std::ifstream f(a, std::ios::binary);
	std::ifstream g(b, std::ios::binary);
	std::vector<char> x(kMiB);
	std::vector<char> y(kMiB);
	while (f && g) {
		f.read(x.data(), std::streamsize(x.size()));
		g.read(y.data(), std::streamsize(y.size()));
		if (f.gcount() != g.gcount() || !std::equal(x.begin(), x.begin() + f.gcount(), y.begin())) {
			return false;
		}
	}
	return f.eof() && g.eof();
}

void spoil(const std::string& path, std::uint64_t at)
{
	std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
	f.seekg(std::streamoff(at));
	const int b = f.get();
	f.seekp(std::streamoff(at));
	f.put(char(unsigned(b) ^ 1U));
}

bool says(const std::string& e, std::string_view what)
{
	return e.find(what) != std::string::npos;
}

Data slurp(const std::string& path)
{
	std::ifstream f(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(f), {}};
}

// The commands of the script's variable `name`, with those of each `run` in it.
void run(const std::string& text, const std::string& name, std::vector<std::string>& out)
{
	const std::string head = "setenv " + name + " '";
	const auto at = text.find(head);
	if (at == std::string::npos) {
		out.push_back("no " + name);
		return;
	}
	const auto from = at + head.size();
	std::string rest = text.substr(from, text.find('\'', from) - from);
	while (!rest.empty()) {
		const auto end = rest.find("; ");
		const std::string one = rest.substr(0, end);
		rest.erase(0, end == std::string::npos ? rest.size() : end + 2);
		if (one.starts_with("run ")) {
			run(text, one.substr(4), out);
		} else {
			out.push_back(one);
		}
	}
}

ScriptInput script()
{
	ScriptInput in;
	in.names = {{"wdt", "d40800"}, {"board", "b"}};
	in.files["kernel"] = Data{'1', '2', '3', '4', '5', '6', '7', '8', '9'};
	return in;
}

} // namespace

KTEST_CASE(card, files) // any set of files comes back, with sizes around a cluster's end
{
	const Place p;
	std::mt19937_64 rng(kt_.seed + 12);
	for (int round = 0; round < 12; round++) {
		Card c = sample();
		c.files.clear();
		const std::size_t n = rng() % 20;
		for (std::size_t i = 0; i < n; i++) {
			const std::size_t size = 2048 * (rng() % 40) + (rng() % 3) - 1;
			std::string name = (i % 2 != 0 ? "kaos/f" : "f") + std::to_string(i) + ".bin";
			c.files.push_back({std::move(name), random_bytes(rng, size > 100000 ? 0 : size)});
		}
		CHECK(write_card(c, p.at("a")).empty());
		std::vector<CardFile> back;
		CHECK(read_card(p.at("a"), &back, nullptr).empty());
		CHECK(back.size() == c.files.size());
		for (const CardFile& f : c.files) {
			CHECK(std::ranges::any_of(
			    back, [&](const CardFile& b) { return b.name == f.name && b.data == f.data; }));
		}
	}
}

KTEST_CASE(card, tables) // both partition tables, with and without a root volume
{
	const Place p;
	Card c = sample();
	CHECK(write_card(c, p.at("a")).empty());
	CHECK(read_card(p.at("a"), nullptr, nullptr).empty());
	CHECK(std::filesystem::file_size(p.at("a")) == 258 * kMiB);

	std::mt19937_64 rng(kt_.seed + 3);
	const Data root = random_bytes(rng, 2 * kMiB + 5);
	std::ofstream(p.at("root"), std::ios::binary)
	    .write(reinterpret_cast<const char*>(root.data()), std::streamsize(root.size()));
	c.root = p.at("root");
	CHECK(write_card(c, p.at("b")).empty());
	std::string list;
	CHECK(read_card(p.at("b"), nullptr, &list).empty());
	CHECK(says(list, "partition 2: sectors 526336 to 532479"));
	std::ifstream f(p.at("b"), std::ios::binary);
	f.seekg(std::streamoff(526336) * kSector);
	Data back(root.size());
	f.read(reinterpret_cast<char*>(back.data()), std::streamsize(back.size()));
	CHECK(back == root);
}

KTEST_CASE(card, same) // the same bytes from the same inputs, wherever they are
{
	const Place p;
	const Place q;
	CHECK(write_card(sample(), p.at("a")).empty());
	CHECK(write_card(sample(), q.at("other")).empty());
	CHECK(same_bytes(p.at("a"), q.at("other")));
}

KTEST_CASE(card, spoiled) // one bit in each of its structures is seen
{
	const Place p;
	const std::uint64_t fat = 2048 + 32;
	struct {
		std::uint64_t at;
		std::string_view what;
	} const cases[] = {
	    {100, "a program"},
	    {512 + 40, "a wrong checksum"},
	    {1024 + 33, "its entries"},
	    {258 * kMiB - 512 + 24, "a wrong checksum"},
	    {std::uint64_t{100} * 512, "between the table"},
	    {std::uint64_t{2048} * 512 + 100, "differs from its copy"},
	    {fat * 512 + 12, "the two FATs differ"},
	};
	for (const auto& c : cases) {
		CHECK(write_card(sample(), p.at("a")).empty());
		spoil(p.at("a"), c.at);
		CHECK(says(read_card(p.at("a"), nullptr, nullptr), c.what));
	}
}

KTEST_CASE(card, refused)
{
	const Place p;
	struct {
		std::string name;
		std::string_view what;
	} const names[] = {
	    {"extlinux.conf.old", "8.3"}, {"a/b/c", "8.3"},         {"Upper", "8.3"}, {"", "8.3"},
	    {"long-names", "8.3"},        {"kaos/kernel", "twice"},
	};
	for (const auto& n : names) {
		Card c = sample();
		c.files.push_back({n.name, {}});
		CHECK(says(write_card(c, p.at("a")), n.what));
	}
	Card small = sample();
	small.boot_bytes = 64 * kMiB;
	CHECK(says(write_card(small, p.at("a")), "too small for a FAT32"));
	Card full = sample();
	full.boot_bytes = 129 * kMiB;
	full.files[1].data.resize(130 * kMiB);
	CHECK(says(write_card(full, p.at("a")), "too small, by"));
	CHECK(!std::filesystem::exists(p.at("a")));

	Card c;
	std::vector<std::string> sources;
	CHECK(says(read_recipe("card a\ncolour blue\n", ".", c, sources), "line 2"));
	Card nameless;
	CHECK(says(read_recipe("boot 256M\n", ".", nameless, sources), "no card"));
	CHECK(says(read_recipe("card a\nfile x there/is/none\n", ".", c, sources), "cannot be read"));
}

KTEST_CASE(script, marks)
{
	const ScriptInput in = script();
	std::string out;
	CHECK(expand("  # nothing\n\nmw.l @wdt@b0 @SIZE:kernel@\nitest 0x@CRC:kernel@\n", in, out)
	          .empty());
	CHECK(out == "mw.l d40800b0 9\nitest 0x2639f4cb\n"); // CRC-32 of 123456789 is cbf43926
	CHECK(expand("@IF:wdt@\na\n@IF:none@\nb\n@END@\nc\n@END@\n@IF:none@\n@IF:wdt@\n@bad@\n@END@\n@"
	             "END@\n",
	             in, out)
	          .empty());
	CHECK(out == "a\nc\n");
	CHECK(says(expand("a\nb @nobody@\n", in, out), "line 2: @nobody@: nobody has set it"));
	CHECK(says(expand("@SIZE:tree@", in, out), "no such --file"));
	CHECK(says(expand("a @wdt", in, out), "without its end"));
	CHECK(says(expand("@IF:wdt@\na\n", in, out), "without its @END@"));
	CHECK(says(expand("@END@\n", in, out), "without its @IF@"));
	ScriptInput bad = script();
	bad.args = "a\"; reset; \"";
	CHECK(says(expand("x \"@ARGS@\"", bad, out), "a character"));
}

KTEST_CASE(script, words) // §1: nothing that writes to a disk or a flash
{
	const ScriptInput in = script();
	std::string out;
	for (const char* line :
	     {"saveenv", "sf probe", "if true; then mtd erase x; fi", "nand scrub", "mmc write 0 0 1",
	      "setenv a 'mmc  erase 0 1'", "fatwrite mmc 0:1 0 a 1", "env save", "gpt write mmc 0 x"}) {
		CHECK(says(expand(line, in, out), "does not write"));
	}
	for (const char* line : {"mmc dev 0", "echo kaos_sf", "load mmc 0:1 0 sfx"}) {
		CHECK(expand(line, in, out).empty());
	}
}

KTEST_CASE(script,
           order) // LLD-12.3 §4.2: the two keys just before each protected write; the clock first
{
	const Data toml = slurp(KAOS_BOARDS "/opi-rv2/board.toml");
	const Data text = slurp(KAOS_BOARDS "/boot.cmd");
	const auto view = [](const Data& d) {
		return std::string_view(reinterpret_cast<const char*>(d.data()), d.size());
	};
	ScriptInput in;
	REQUIRE(read_board(view(toml), in).empty());
	in.names["card"] = "1";
	in.build = "b";
	for (const char* file : {"kernel", "bootfs", "tree"}) {
		in.files[file] = {1};
	}
	std::string out;
	REQUIRE(expand(view(text), in, out).empty());
	for (const auto& [name, writes] : {std::pair{"kaos_stop", 2}, std::pair{"kaos_arm", 4}}) {
		std::vector<std::string> done;
		run(out, name, done);
#ifdef KAOS_TEST_FLAW_ONE_KEY
		done.erase(std::ranges::find(done, "mw.l d40800b4 eb10"));
#endif
		REQUIRE(done.size() > 3);
		CHECK(done[0].starts_with("setexpr.l v *d4050200") && done[2].starts_with("mw.l d4050200"));
		int seen = 0;
		for (std::size_t i = 0; i < done.size(); i++) {
			if (!done[i].starts_with("mw.l d40800") || done[i].starts_with("mw.l d40800b0") ||
			    done[i].starts_with("mw.l d40800b4")) {
				continue;
			}
			seen++;
			const bool keys =
			    i > 1 && done[i - 2] == "mw.l d40800b0 baba" && done[i - 1] == "mw.l d40800b4 eb10";
			CHECK(keys);
		}
		CHECK(seen == writes);
	}
}

KTEST_CASE(script, image) // the header, from NetBSD's description of it
{
	Data d;
	CHECK(script_image("echo\n", "KaOS b", 7, d).empty());
	CHECK(d.size() == 64 + 8 + 5);
	const Data head = {0x27, 0x05, 0x19, 0x56};
	CHECK(std::equal(head.begin(), head.end(), d.begin()));
	CHECK(d[11] == 7 && d[15] == 13 && d[28] == 5 && d[29] == 26 && d[30] == 6 && d[31] == 0);
	CHECK(d[32] == 'K' && d[67] == 5 && d[71] == 0 && d[72] == 'e');
	Data zeroed(d.begin(), d.begin() + 64);
	std::fill_n(zeroed.begin() + 4, 4, std::uint8_t{0});
	const std::uint32_t sum = crc32(zeroed);
	CHECK(d[4] == std::uint8_t(sum >> 24) && d[7] == std::uint8_t(sum));
	CHECK(!script_image("", "x", 0, d).empty());
}

KTEST_CASE(script, board)
{
	ScriptInput in;
	CHECK(read_board("name = \"b\" # x\nargs=\"q\"\nlimit = 2\n[script]\nwdt = \"d4\"  # "
	                 "y\n[other]\nz = 1\n",
	                 in)
	          .empty());
	CHECK(in.names.at("board") == "b" && in.names.at("wdt") == "d4" && in.args == "q");
	CHECK(in.names.size() == 2);
	CHECK(says(read_board("[script]\nwdt = 5\n", in), "line 2"));
	ScriptInput none;
	CHECK(says(read_board("[script]\n", none), "no name"));
}
