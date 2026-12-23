// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The SD card (LLD-12.3 §3.1, §3.2, §4.4): a GPT, a FAT32 volume written once and in order, and
// the reader that checks what was written. The reader shares no code with the writer but the
// CRC-32 and the numbers' byte order.
#include "image.hpp"

#include <algorithm>
#include <array>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <kaos/bootfs/blake3.hpp>
#include <sstream>

namespace kaos::image {

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u64 kFirst = 2048; // partition 1's first sector
constexpr u32 kEntries = 128;
constexpr u32 kEntrySize = 128;
constexpr u64 kTableSectors = u64{kEntries} * kEntrySize / kSector;
constexpr u32 kClusterSectors = 4;
constexpr u32 kClusterBytes = kClusterSectors * kSector;
constexpr u32 kReserved = 32;
constexpr u32 kFat32Least = 65525; // fewer clusters, and the volume is a FAT16
constexpr u32 kEnd = 0x0FFFFFFF;
constexpr u32 kDirEntry = 32;

// Mixed-endian, as a GPT has them.
constexpr std::array<u8, 16> kTypeBasicData = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
                                               0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};
// 53C270AC-9255-4B9F-B408-55438BAA0F6A
constexpr std::array<u8, 16> kTypeKfs = {0xAC, 0x70, 0xC2, 0x53, 0x55, 0x92, 0x9F, 0x4B,
                                         0xB4, 0x08, 0x55, 0x43, 0x8B, 0xAA, 0x0F, 0x6A};
constexpr u64 kBootable = u64{1} << 2;

template <class T> void put(Data& d, std::size_t at, T v)
{
	for (std::size_t i = 0; i < sizeof(T); i++) {
		d[at + i] = u8(u64{v} >> (8 * i));
	}
}
template <class T> T get(Bytes d, std::size_t at)
{
	u64 v = 0;
	for (std::size_t i = 0; i < sizeof(T); i++) {
		v |= u64{d[at + i]} << (8 * i);
	}
	return T(v);
}

// 16 bytes from the card's name and what they are for: a random GUID's form (RFC 9562, version 4).
std::array<u8, 16> guid(const std::string& card, std::string_view what)
{
	kaos::bootfs::Blake3 h;
	const std::string text = "KaOS card " + card + " " + std::string(what);
	h.update(Bytes(reinterpret_cast<const u8*>(text.data()), text.size()));
	u8 digest[kaos::bootfs::Blake3::kOut];
	h.finish(digest);
	std::array<u8, 16> g{};
	std::copy_n(std::begin(digest), g.size(), g.begin());
	g[7] = u8((g[7] & 0x0FU) | 0x40U);
	g[8] = u8((g[8] & 0x3FU) | 0x80U);
	return g;
}

// ---- The FAT volume ----

struct Stamp {
	u16 date = 0x21; // 1980-01-01, the first there is
	u16 time = 0;
};

Stamp stamp(u32 seconds)
{
	const std::time_t t = seconds;
	std::tm tm{};
	if (gmtime_r(&t, &tm) == nullptr || tm.tm_year < 80) {
		return {};
	}
	return {u16(u32(tm.tm_year - 80) << 9 | u32(tm.tm_mon + 1) << 5 | u32(tm.tm_mday)),
	        u16(u32(tm.tm_hour) << 11 | u32(tm.tm_min) << 5 | u32(tm.tm_sec / 2))};
}

// "bootfs.img" as "BOOTFS  IMG", and the two bits that say it is in small letters. "" if the name
// does not fit.
std::string short_name(std::string_view name, u8& small)
{
	const auto dot = name.find('.');
	const std::string_view base = name.substr(0, dot);
	const std::string_view ext =
	    dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
	if (base.empty() || base.size() > 8 || ext.size() > 3) {
		return "";
	}
	std::string out(11, ' ');
	std::size_t at = 0;
	for (const std::string_view part : {base, ext}) {
		for (std::size_t i = 0; i < part.size(); i++) {
			const char c = part[i];
			const bool letter = c >= 'a' && c <= 'z';
			if (!letter && (c < '0' || c > '9') && c != '-' && c != '_') {
				return "";
			}
			out[at + i] = letter ? char(c - 'a' + 'A') : c;
		}
		at = 8;
	}
	small = 0x08 | 0x10;
	return out;
}

class Fat
{
  public:
	Fat(const Card& card, u64 sectors)
	    : card_(card), sectors_(u32(sectors)), when_(stamp(card.time))
	{
		// Each sector of a FAT has 128 entries; the first two stand for no cluster.
		u32 size = 1;
		while ((data_sectors(size) / kClusterSectors) + 2 > size * (kSector / 4)) {
			size++;
		}
		fat_sectors_ = size;
		clusters_ = data_sectors(size) / kClusterSectors;
	}

	std::string build()
	{
		if (clusters_ < kFat32Least) {
			return "the boot partition is too small for a FAT32";
		}
		fat_ = {0x0FFFFFF8, kEnd};
		const u32 root = add(Data(kClusterBytes, 0));
		Data top;
		entry(top, "KAOS BOOT  ", 0x08, 0, 0, 0);
		std::map<std::string, Data> dirs;
		std::map<std::string, u32> places;
		std::vector<std::string> seen;
		for (const CardFile& f : card_.files) {
			const auto slash = f.name.find('/');
			const std::string dir = slash == std::string::npos ? "" : f.name.substr(0, slash);
			u8 small = 0;
			u8 dir_small = 0;
			const std::string name = short_name(f.name.substr(dir.empty() ? 0 : slash + 1), small);
			const std::string dir_name = dir.empty() ? "-" : short_name(dir, dir_small);
			if (name.empty() || dir_name.empty()) {
				return f.name + ": not an 8.3 name in small letters, one directory deep";
			}
			if (std::ranges::find(seen, f.name) != seen.end()) {
				return f.name + ": twice";
			}
			seen.push_back(f.name);
			if (!dir.empty() && !dirs.contains(dir)) {
				places[dir] = add(Data(kClusterBytes, 0));
				entry(top, dir_name, 0x10, dir_small, places[dir], 0);
				entry(dirs[dir], ".          ", 0x10, 0, places[dir], 0);
				entry(dirs[dir], "..         ", 0x10, 0, 0, 0); // 0: the root
			}
			const u32 at = f.data.empty() ? 0 : add(f.data);
			if (full_) {
				return f.name + ": the boot partition is too small, by " +
				       std::to_string(over_ * kClusterBytes / 1024) + " KiB so far";
			}
			entry(dir.empty() ? top : dirs[dir], name, 0x20, small, at, u32(f.data.size()));
		}
		dirs[""] = top;
		places[""] = root;
		for (const auto& [name, data] : dirs) {
			if (data.size() > kClusterBytes) {
				return "too many files in one directory";
			}
			std::ranges::copy(data, chunks_[places[name]].begin());
		}
		return "";
	}

	// Calls put(sector, bytes) for all that is not zero.
	template <class F> void write(F&& put_at) const
	{
		Data boot(kSector, 0);
		const std::array<u8, 11> head = {0xEB, 0x58, 0x90, 'K', 'a', 'O', 'S', ' ', ' ', ' ', ' '};
		std::ranges::copy(head, boot.begin());
		put<u16>(boot, 11, kSector);
		boot[13] = kClusterSectors;
		put<u16>(boot, 14, kReserved);
		boot[16] = 2; // FATs
		boot[21] = 0xF8;
		put<u16>(boot, 24, 63); // sectors to a track, heads: nobody reads them
		put<u16>(boot, 26, 255);
		put<u32>(boot, 28, u32(kFirst));
		put<u32>(boot, 32, sectors_);
		put<u32>(boot, 36, fat_sectors_);
		put<u32>(boot, 44, 2); // the root's cluster
		put<u16>(boot, 48, 1); // FSInfo
		put<u16>(boot, 50, 6); // the copy of this sector
		boot[64] = 0x80;
		boot[66] = 0x29;
		const auto id = guid(card_.name, "volume");
		std::copy_n(id.begin(), 4, boot.begin() + 67);
		const std::string_view label = "KAOS BOOT  FAT32   ";
		std::ranges::copy(label, boot.begin() + 71);
		boot[510] = 0x55;
		boot[511] = 0xAA;

		Data info(kSector, 0);
		put<u32>(info, 0, 0x41615252);
		put<u32>(info, 484, 0x61417272);
		put<u32>(info, 488, clusters_ + 2 - u32(fat_.size())); // free clusters
		put<u32>(info, 492, u32(fat_.size()));                 // the first that may be free
		put<u32>(info, 508, 0xAA550000);

		Data table(fat_.size() * 4, 0);
		for (std::size_t i = 0; i < fat_.size(); i++) {
			put<u32>(table, i * 4, fat_[i]);
		}
		for (const u64 at : {u64{0}, u64{6}}) {
			put_at(at, Bytes(boot));
			put_at(at + 1, Bytes(info));
		}
		put_at(u64{kReserved}, Bytes(table));
		put_at(u64{kReserved} + fat_sectors_, Bytes(table));
		for (const auto& [cluster, data] : chunks_) {
			put_at(u64{kReserved} + 2 * u64{fat_sectors_} + u64{cluster - 2} * kClusterSectors,
			       Bytes(data));
		}
	}

  private:
	u32 data_sectors(u32 fat) const
	{
		return sectors_ > kReserved + 2 * fat ? sectors_ - kReserved - 2 * fat : 0;
	}
	// One run of clusters; its first.
	u32 add(const Data& data)
	{
		const u32 first = u32(fat_.size());
		const u32 n = u32((data.size() + kClusterBytes - 1) / kClusterBytes);
		if (first + n > clusters_ + 2) {
			full_ = true;
			over_ += first + n - (clusters_ + 2);
			return 0;
		}
#ifdef KAOS_IMAGE_FLAW_SHORT_CHAIN
		const u32 last = n > 2 ? n - 2 : n - 1;
#else
		const u32 last = n - 1;
#endif
		for (u32 i = 0; i < n; i++) {
			fat_.push_back(i >= last ? kEnd : first + i + 1);
		}
		chunks_[first] = data;
		return first;
	}
	void entry(Data& dir, std::string_view name, u8 attributes, u8 small, u32 cluster, u32 size)
	{
		const std::size_t at = dir.size();
		dir.resize(at + kDirEntry, 0);
		std::ranges::copy(name, dir.begin() + std::ptrdiff_t(at));
		dir[at + 11] = attributes;
		dir[at + 12] = small;
#ifdef KAOS_IMAGE_FLAW_TIME
		when_.time++;
		static u16 other = 0;
		put<u16>(dir, at + 14, other++);
#else
		put<u16>(dir, at + 14, when_.time);
#endif
		put<u16>(dir, at + 16, when_.date);
		put<u16>(dir, at + 18, when_.date);
		put<u16>(dir, at + 20, u16(cluster >> 16));
		put<u16>(dir, at + 22, when_.time);
		put<u16>(dir, at + 24, when_.date);
		put<u16>(dir, at + 26, u16(cluster));
		put<u32>(dir, at + 28, size);
	}

	const Card& card_;
	u32 sectors_;
	Stamp when_;
	u32 fat_sectors_ = 0;
	u32 clusters_ = 0;
	std::vector<u32> fat_;
	std::map<u32, Data> chunks_; // by first cluster
	bool full_ = false;
	u32 over_ = 0;
};

// ---- The partition tables ----

struct Partition {
	std::array<u8, 16> type;
	std::array<u8, 16> id;
	u64 first;
	u64 last;
	u64 flags;
	std::string_view name;
};

Data table_of(std::span<const Partition> partitions)
{
	Data t(std::size_t{kEntries} * kEntrySize, 0);
	std::size_t at = 0;
	for (const Partition& p : partitions) {
		std::ranges::copy(p.type, t.begin() + std::ptrdiff_t(at));
		std::ranges::copy(p.id, t.begin() + std::ptrdiff_t(at + 16));
		put<u64>(t, at + 32, p.first);
		put<u64>(t, at + 40, p.last);
		put<u64>(t, at + 48, p.flags);
		for (std::size_t i = 0; i < p.name.size(); i++) {
			t[at + 56 + 2 * i] = u8(p.name[i]);
		}
		at += kEntrySize;
	}
	return t;
}

Data header_of(u64 here, u64 other, u64 table, u64 sectors, const std::array<u8, 16>& id,
               Bytes entries)
{
	Data h(kSector, 0);
	std::ranges::copy(std::string_view("EFI PART"), h.begin());
	put<u32>(h, 8, 0x00010000);
	put<u32>(h, 12, 92);
	put<u64>(h, 24, here);
	put<u64>(h, 32, other);
	put<u64>(h, 40, 2 + kTableSectors);
	put<u64>(h, 48, sectors - 2 - kTableSectors);
	std::ranges::copy(id, h.begin() + 56);
	put<u64>(h, 72, table);
	put<u32>(h, 80, kEntries);
	put<u32>(h, 84, kEntrySize);
	put<u32>(h, 88, crc32(entries));
	put<u32>(h, 16, crc32(Bytes(h).first(92)));
	return h;
}

// ---- Reading back ----

struct Reader {
	std::ifstream f;
	u64 size = 0;

	bool read(u64 sector, u64 count, Data& out)
	{
		out.assign(count * kSector, 0);
		f.clear();
		f.seekg(std::streamoff(sector * kSector));
		f.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
		return bool(f);
	}
};

struct Table {
	u64 other = 0;
	u64 last_usable = 0;
	Data entries;
	std::array<u8, 16> id{};
};

std::string read_table(Reader& r, u64 at, Table& t)
{
	Data h;
	const std::string where = "the partition table at sector " + std::to_string(at);
	if (!r.read(at, 1, h) ||
	    !std::equal(h.begin(), h.begin() + 8, std::string_view("EFI PART").begin())) {
		return where + ": there is none";
	}
	const u32 sum = get<u32>(h, 16);
	put<u32>(h, 16, 0);
	if (crc32(Bytes(h).first(92)) != sum) {
		return where + ": a wrong checksum";
	}
	if (get<u64>(h, 24) != at) {
		return where + ": it says that it is somewhere else";
	}
	if (!r.read(get<u64>(h, 72), kTableSectors, t.entries) || crc32(t.entries) != get<u32>(h, 88)) {
		return where + ": its entries have a wrong checksum";
	}
	t.other = get<u64>(h, 32);
	t.last_usable = get<u64>(h, 48);
	std::copy_n(h.begin() + 56, 16, t.id.begin());
	return "";
}

class Volume
{
  public:
	Volume(Reader& r, u64 first) : r_(r), first_(first) {}

	std::string open(u64 sectors)
	{
		Data b;
		Data copy;
		if (!r_.read(first_, 1, b) || b[510] != 0x55 || b[511] != 0xAA ||
		    get<u16>(b, 11) != kSector || b[13] == 0 || b[16] != 2 || get<u32>(b, 32) != sectors ||
		    get<u32>(b, 28) != first_) {
			return "the boot partition is not a FAT volume of its size";
		}
		if (!r_.read(first_ + get<u16>(b, 50), 1, copy) || copy != b) {
			return "the FAT volume's first sector differs from its copy";
		}
		per_cluster_ = b[13];
		const u32 fat = get<u32>(b, 36);
		const u32 reserved = get<u16>(b, 14);
		data_ = first_ + reserved + 2 * u64{fat};
		const u64 clusters = (first_ + sectors - data_) / per_cluster_;
		if (clusters < kFat32Least || u64{fat} * kSector / 4 < clusters + 2) {
			return "the FAT volume's sizes do not fit together";
		}
		Data second;
		if (!r_.read(first_ + reserved, fat, fat_) ||
		    !r_.read(first_ + reserved + fat, fat, second)) {
			return "the image is too short";
		}
		if (fat_ != second) {
			return "the two FATs differ";
		}
		clusters_ = u32(clusters);
		used_.assign(clusters + 2, false);
		return directory("", get<u32>(b, 44));
	}

	std::string finish() // every cluster is a file's or free
	{
		for (u32 c = 2; c < clusters_ + 2; c++) {
			if (!used_[c] && get<u32>(fat_, std::size_t{c} * 4) != 0) {
				return "cluster " + std::to_string(c) + " is taken by no file";
			}
		}
		return "";
	}

	std::vector<CardFile> files;

  private:
	std::string chain(const std::string& name, u32 c, Data& out)
	{
		while (c < 0x0FFFFFF8) {
			if (c < 2 || c >= clusters_ + 2 || used_[c]) {
				return name + ": a wrong chain of clusters";
			}
			used_[c] = true;
			Data part;
			if (!r_.read(data_ + u64{c - 2} * per_cluster_, per_cluster_, part)) {
				return "the image is too short";
			}
			out.insert(out.end(), part.begin(), part.end());
			c = get<u32>(fat_, std::size_t{c} * 4) & 0x0FFFFFFF;
		}
		return "";
	}
	std::string directory(const std::string& at, u32 cluster)
	{
		Data d;
		if (std::string e = chain(at + "/", cluster, d); !e.empty()) {
			return e;
		}
		for (std::size_t i = 0; i + kDirEntry <= d.size() && d[i] != 0; i += kDirEntry) {
			const u8 kind = d[i + 11];
			if (d[i] == '.' || (kind & 0x08) != 0) {
				continue;
			}
			std::string name;
			for (std::size_t k = 0; k < 11; k++) {
				if (k == 8 && d[i + 8] != ' ') {
					name += '.';
				}
				const char c = char(d[i + k]);
				if (c != ' ') {
					name += c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
				}
			}
			name.insert(0, at.empty() ? "" : at + "/");
			const u32 first = u32{get<u16>(d, i + 20)} << 16 | get<u16>(d, i + 26);
			const u32 size = get<u32>(d, i + 28);
			if ((kind & 0x10) != 0) {
				if (std::string e = directory(name, first); !e.empty()) {
					return e;
				}
				continue;
			}
			CardFile f{name, {}};
			if (size != 0) {
				if (std::string e = chain(name, first, f.data); !e.empty()) {
					return e;
				}
			}
			const u64 cluster_bytes = u64{per_cluster_} * kSector;
			if (f.data.size() != (size + cluster_bytes - 1) / cluster_bytes * cluster_bytes) {
				return name + ": its chain does not have its size";
			}
			f.data.resize(size);
			files.push_back(std::move(f));
		}
		return "";
	}

	Reader& r_;
	u64 first_;
	u64 data_ = 0;
	u32 per_cluster_ = 0;
	u32 clusters_ = 0;
	Data fat_;
	std::vector<bool> used_;
};

} // namespace

std::string write_card(const Card& card, const std::string& path)
{
	if (card.boot_bytes == 0 || card.boot_bytes % kMiB != 0) {
		return "the boot partition's size is not in MiB";
	}
	const u64 boot = card.boot_bytes / kSector;
	Fat fat(card, boot);
	if (std::string e = fat.build(); !e.empty()) {
		return e;
	}
	u64 root = 0;
	std::ifstream root_file;
	if (!card.root.empty()) {
		std::error_code ec;
		const u64 bytes = std::filesystem::file_size(card.root, ec);
		root_file.open(card.root, std::ios::binary);
		if (ec || !root_file || bytes == 0) {
			return card.root + ": cannot be read, or is empty";
		}
		root = (bytes + kMiB - 1) / kMiB * (kMiB / kSector);
	}
	const u64 end = kFirst + boot + root;
	const u64 sectors = end + kFirst; // 1 MiB for the second table, so that all is in MiB
	std::vector<Partition> parts = {{kTypeBasicData, guid(card.name, "boot"), kFirst,
	                                 kFirst + boot - 1, kBootable, "KaOS boot"}};
	if (root != 0) {
		parts.push_back({kTypeKfs, guid(card.name, "root"), kFirst + boot, end - 1, 0, "KaOS"});
	}
	const Data table = table_of(parts);
	const auto id = guid(card.name, "disk");
	const u64 last = sectors - 1;

	const std::string temporary = path + ".new";
	std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
	const auto put_at = [&](u64 sector, Bytes data) {
		out.seekp(std::streamoff(sector * kSector));
		out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
	};
	Data mbr(kSector, 0);
	mbr[446 + 1] = 0; // one partition, of the kind "there is a GPT", over all
	mbr[446 + 2] = 2;
	mbr[446 + 4] = 0xEE;
	mbr[446 + 5] = mbr[446 + 6] = mbr[446 + 7] = 0xFF;
	put<u32>(mbr, 446 + 8, 1);
	put<u32>(mbr, 446 + 12, u32(std::min<u64>(sectors - 1, 0xFFFFFFFF)));
	mbr[510] = 0x55;
	mbr[511] = 0xAA;
	put_at(0, mbr);
	put_at(1, header_of(1, last, 2, sectors, id, table));
	put_at(2, table);
	fat.write([&](u64 sector, Bytes data) { put_at(kFirst + sector, data); });
	if (root != 0) {
		Data part(kMiB);
		for (u64 at = kFirst + boot; root_file; at += kMiB / kSector) {
			std::ranges::fill(part, 0);
			root_file.read(reinterpret_cast<char*>(part.data()), std::streamsize(part.size()));
			if (std::ranges::any_of(part, [](u8 b) { return b != 0; })) {
				put_at(at, part);
			}
		}
	}
	put_at(last - kTableSectors, table);
#ifdef KAOS_IMAGE_FLAW_SECOND_PLACE
	put_at(last, header_of(1, last, 2, sectors, id, table));
#else
	put_at(last, header_of(last, 1, last - kTableSectors, sectors, id, table));
#endif
	out.close();
	std::error_code ec;
	if (out) {
		std::filesystem::rename(temporary, path, ec);
	}
	if (!out || ec) {
		std::filesystem::remove(temporary, ec);
		return path + ": cannot be written";
	}
	return "";
}

std::string read_card(const std::string& path, std::vector<CardFile>* files, std::string* listing)
{
	Reader r;
	r.f.open(path, std::ios::binary);
	r.f.seekg(0, std::ios::end);
	if (!r.f) {
		return path + ": cannot be read";
	}
	r.size = u64(r.f.tellg()) / kSector;
	Table first;
	Table second;
	if (std::string e = read_table(r, 1, first); !e.empty()) {
		return e;
	}
	if (std::string e = read_table(r, first.other, second); !e.empty()) {
		return e;
	}
	if (second.other != 1 || second.entries != first.entries || second.id != first.id ||
	    second.last_usable != first.last_usable || first.other != r.size - 1) {
		return "the two partition tables do not agree";
	}
	Data gap;
	if (!r.read(0, 1, gap) ||
	    std::ranges::any_of(gap.begin(), gap.begin() + 446, [](u8 b) { return b != 0; })) {
		return "sector 0 has a program";
	}
	if (!r.read(2 + kTableSectors, kFirst - 2 - kTableSectors, gap) ||
	    std::ranges::any_of(gap, [](u8 b) { return b != 0; })) {
		return "something is between the table and the first partition";
	}
	std::ostringstream list;
	u64 before = 2 + kTableSectors;
	for (std::size_t i = 0; i < 2; i++) {
		const Bytes e = Bytes(first.entries).subspan(i * kEntrySize, kEntrySize);
		const u64 from = get<u64>(e, 32);
		const u64 to = get<u64>(e, 40);
		if (from == 0 && i == 1) {
			break;
		}
		if (from < before || to < from || to > first.last_usable ||
		    !std::ranges::equal(e.first(16), i == 0 ? kTypeBasicData : kTypeKfs)) {
			return "partition " + std::to_string(i + 1) + ": a wrong place or type";
		}
		before = to + 1;
		list << "partition " << i + 1 << ": sectors " << from << " to " << to << "\n";
		if (i != 0) {
			continue;
		}
		Volume v(r, from);
		if (std::string bad = v.open(to - from + 1); !bad.empty()) {
			return bad;
		}
		if (std::string bad = v.finish(); !bad.empty()) {
			return bad;
		}
		for (const CardFile& f : v.files) {
			list << "  " << f.name << " " << f.data.size() << " bytes\n";
		}
		if (files != nullptr) {
			*files = std::move(v.files);
		}
	}
	if (listing != nullptr) {
		*listing = list.str();
	}
	return "";
}

std::string read_recipe(std::string_view text, const std::string& root, Card& card,
                        std::vector<std::string>& sources)
{
	std::istringstream in{std::string(text)};
	std::string line;
	for (int no = 1; std::getline(in, line); no++) {
		std::istringstream words(line.substr(0, line.find('#')));
		std::string key;
		std::string a;
		std::string b;
		std::string more;
		words >> key >> a >> b >> more;
		if (key.empty()) {
			continue;
		}
		const std::string where = "line " + std::to_string(no) + ": ";
		if (key == "card" && !a.empty() && b.empty()) {
			card.name = a;
		} else if (key == "boot" && b.empty() && a.size() > 1 && a.size() < 6 && a.back() == 'M' &&
		           a.find_first_not_of("0123456789") == a.size() - 1) {
			card.boot_bytes = std::stoull(a) * kMiB;
		} else if (key == "file" && !b.empty() && more.empty()) {
			std::string source = root;
			source.append("/").append(b);
			std::ifstream f(source, std::ios::binary);
			CardFile file{a, {}};
			file.data.assign(std::istreambuf_iterator<char>(f), {});
			if (!f) {
				return where + source + ": cannot be read";
			}
			sources.push_back(source);
			card.files.push_back(std::move(file));
		} else if (key == "root" && !a.empty() && b.empty()) {
			card.root = root;
			card.root.append("/").append(a);
			sources.push_back(card.root);
		} else {
			return where + "not a line of a card's recipe";
		}
	}
	return card.name.empty() ? "no card" : "";
}

} // namespace kaos::image
