// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// mkimage (HLD-12 §4.3): the images a board or QEMU starts from. `bootfs` (LLD-01.7 §4.7),
// the driver table (LLD-05.3 §4), and an SD card with its boot script (LLD-12.3 §4.4,
// commands.cpp). Its output depends on nothing but the manifest and the files it names.
//
//   mkimage bootfs --manifest <file> --root <dir> --out <image> [--depfile <file>]
//   mkimage bootfs --verify <image>
//   mkimage bootfs --list <image>
//   mkimage drivers --out <table> <manifest>...
//   mkimage script ...
//   mkimage card ...
// Exit 0 done, 1 refused, 2 bad usage.
#include "commands.hpp"
#include "writer.hpp"

#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <kaos/drivertable/drivertable.hpp>
#include <kaos/servicetable/servicetable.hpp>
#include <memory>
#include <span>
#include <string>

using namespace kaos::bootfs;

namespace {

int refuse(const std::string& what)
{
	std::fprintf(stderr, "mkimage: %s\n", what.c_str());
	return 1;
}

int usage()
{
	std::fputs(
	    "usage: mkimage bootfs --manifest <file> --root <dir> --out <image> [--depfile <file>]\n"
	    "       mkimage bootfs --verify <image>\n"
	    "       mkimage bootfs --list <image>\n"
	    "       mkimage drivers --out <table> <manifest>...\n"
	    "       mkimage script ...\n"
	    "       mkimage card ...\n",
	    stderr);
	return 2;
}

bool save(const std::string& path, std::span<const u8> data)
{
	std::ofstream f(path, std::ios::binary | std::ios::trunc);
	f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
	f.close();
	return bool(f);
}

std::string escaped(const std::string& path) // for a make-style dependency file
{
	std::string out;
	for (const char c : path) {
		if (c == ' ' || c == '#') {
			out += '\\';
		}
		out += c;
		if (c == '$') {
			out += c;
		}
	}
	return out;
}

// `init`'s table (LLD-03.2 §3.1), if the image has one: a bad one does not build. "" when it is
// good.
std::string check_services(const std::vector<u8>& image)
{
	namespace table = kaos::servicetable;
	constexpr const char* kName = "system/boot/services";
	Bootfs b;
	if (Bootfs::open(image, b) != BootfsError::Ok) {
		return ""; // a test's, spoiled on purpose (`corrupt`)
	}
	const auto at = b.find(kName);
	if (!at) {
		return "";
	}
	const Bytes text = b.data(*at);
	static table::Entry entries[table::kServicesMax];
	u32 count = 0;
	table::Error error;
	if (!table::parse({reinterpret_cast<const char*>(text.data()), text.size()},
	                  table::Origin::Boot, entries, count, error)) {
		return std::string(kName) + ", line " + std::to_string(error.line) + ": " + error.text;
	}
	for (const table::Entry& e : std::span(entries, count)) {
		const auto file = b.find(e.image);
		if (!file || (b.entry(*file).flags & KAOS_BOOTFS_EXEC) == 0) {
			return std::string(kName) + ", line " + std::to_string(e.line) + ": " +
			       std::string(e.image.data(), e.image.size()) + " is not a program of the image";
		}
	}
	return "";
}

// The driver table (LLD-05.3 §4), if the image has one: each driver is a program of the image.
std::string check_drivers(const std::vector<u8>& image)
{
	namespace table = kaos::drivertable;
	constexpr const char* kName = "system/boot/drivers";
	Bootfs b;
	if (Bootfs::open(image, b) != BootfsError::Ok) {
		return "";
	}
	const auto at = b.find(kName);
	if (!at) {
		return "";
	}
	const Bytes data = b.data(*at);
	std::vector<std::uint64_t> aligned((data.size() + 7) / 8);
	std::memcpy(aligned.data(), data.data(), data.size());
	table::DriverTable t;
	if (const char* e =
	        table::DriverTable::open(std::as_bytes(std::span(aligned)).first(data.size()), t);
	    e != nullptr) {
		return std::string(kName) + ": " + e;
	}
	for (u32 i = 0; i < t.count(); i++) {
		const auto file = b.find(t.image(i));
		if (!file || (b.entry(*file).flags & KAOS_BOOTFS_EXEC) == 0) {
			return std::string(kName) + ": " + t.image(i) + " is not a program of the image";
		}
	}
	return "";
}

int drivers(std::span<char*> args) // --out <table> <manifest>...
{
	namespace table = kaos::drivertable;
	if (args.size() < 2 || std::string_view(args[0]) != "--out") {
		return usage();
	}
	const auto b = std::make_unique<table::Builder>();
	const auto refuse_at = [](const table::Error& e) {
		return refuse(std::string(e.file.data(), e.file.size()) +
		              (e.line != 0 ? ", line " + std::to_string(e.line) : "") + ": " + e.text);
	};
	table::Error error;
	for (const char* file : args.subspan(2)) {
		std::vector<u8> text;
		if (const std::string e = read_file(file, text); !e.empty()) {
			return refuse(e);
		}
		if (!table::parse({reinterpret_cast<const char*>(text.data()), text.size()}, file, *b,
		                  error)) {
			return refuse_at(error);
		}
	}
	std::vector<std::uint64_t> out(KAOS_DRIVERS_SIZE_MAX / 8);
	const u32 size = b->finish(std::as_writable_bytes(std::span(out)), error);
	if (size == 0) {
		return refuse_at(error);
	}
	return save(args[1], {reinterpret_cast<const u8*>(out.data()), size})
	           ? 0
			   : refuse(std::string("cannot write ") + args[1]);
}

int make(const std::string& manifest, const std::string& root, const std::string& to,
         const std::string& depfile)
{
	std::vector<u8> text;
	if (const std::string e = read_file(manifest, text); !e.empty()) {
		return refuse(e);
	}
	Built b;
	if (const std::string e =
	        build({reinterpret_cast<const char*>(text.data()), text.size()}, root, b);
	    !e.empty()) {
		return refuse(manifest + ": " + e);
	}
	if (const std::string e = check_services(b.image); !e.empty()) {
		return refuse(manifest + ": " + e);
	}
	if (const std::string e = check_drivers(b.image); !e.empty()) {
		return refuse(manifest + ": " + e);
	}
	if (!save(to, b.image)) {
		return refuse("cannot write " + to);
	}
	if (!depfile.empty()) {
		std::string d = escaped(to) + ": " + escaped(manifest);
		for (const std::string& s : b.sources) {
			d += " " + escaped(s);
		}
		d += '\n';
		if (!save(depfile, {reinterpret_cast<const u8*>(d.data()), d.size()})) {
			return refuse("cannot write " + depfile);
		}
	}
	return 0;
}

int list(const std::vector<u8>& image)
{
	Bootfs b;
	if (const BootfsError e = Bootfs::open(image, b); e != BootfsError::Ok) {
		return refuse(error_name(e));
	}
	for (u32 i = 0; i < b.count(); i++) {
		const Entry e = b.entry(i);
		const std::string name(b.name(i).data(), b.name(i).size());
		std::printf("%10llu %8llu %c%c%c %s\n", static_cast<unsigned long long>(e.data_offset),
		            static_cast<unsigned long long>(e.size),
		            (e.flags & KAOS_BOOTFS_EXEC) != 0 ? 'x' : '-',
		            (e.flags & KAOS_BOOTFS_CONFIG) != 0 ? 'c' : '-',
		            (e.flags & KAOS_BOOTFS_INIT) != 0 ? 'i' : '-', name.c_str());
		for (u32 n = 0; n < e.attr_count; n++) {
			const AttrView a = b.attr_at(i, n);
			std::printf("%25s%.*s (%c%c%c%c, %zu bytes)\n", "", int(a.name.size()), a.name.data(),
			            char(a.type >> 24), char(a.type >> 16), char(a.type >> 8), char(a.type),
			            a.value.size());
		}
	}
	return 0;
}

int run(std::span<char*> args)
{
	if (args.size() >= 2 && std::string_view(args[1]) == "drivers") {
		return drivers(args.subspan(2));
	}
	if (args.size() >= 2 && std::string_view(args[1]) == "script") {
		return kaos::image::script_command(args.subspan(2));
	}
	if (args.size() >= 2 && std::string_view(args[1]) == "card") {
		return kaos::image::card_command(args.subspan(2));
	}
	if (args.size() < 4 || std::string_view(args[1]) != "bootfs" || args.size() % 2 != 0) {
		return usage();
	}
	std::string manifest;
	std::string root;
	std::string out;
	std::string depfile;
	std::string to_verify;
	std::string to_list;
	for (std::size_t i = 2; i < args.size(); i += 2) {
		const std::string_view o = args[i];
		std::string* const to = o == "--manifest"  ? &manifest
		                        : o == "--root"    ? &root
		                        : o == "--out"     ? &out
		                        : o == "--depfile" ? &depfile
		                        : o == "--verify"  ? &to_verify
		                        : o == "--list"    ? &to_list
		                                           : nullptr;
		if (to == nullptr) {
			return usage();
		}
		*to = args[i + 1];
	}
	if (!manifest.empty() && !root.empty() && !out.empty()) {
		return make(manifest, root, out, depfile);
	}
	if (to_verify.empty() && to_list.empty()) {
		return usage();
	}
	std::vector<u8> image;
	if (const std::string e = read_file(to_list.empty() ? to_verify : to_list, image); !e.empty()) {
		return refuse(e);
	}
	if (!to_list.empty()) {
		return list(image);
	}
	const std::string e = verify(image);
	return e.empty() ? 0 : refuse(e);
}

} // namespace

int main(int argc, char** argv)
{
	try {
		return run({argv, std::size_t(argc)});
	} catch (const std::exception& e) {
		std::fprintf(stderr, "mkimage: %s\n", e.what());
		return 1;
	}
}
