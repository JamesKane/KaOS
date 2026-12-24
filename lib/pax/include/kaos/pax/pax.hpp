// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The pax attribute archive (LLD-06.9; POSIX.1-2017, pax, "pax Interchange Format"): a writer
// and a reader over a sink and a source of bytes. No files and no heap: each works in a buffer
// that its user gives. The reader takes archives from strangers, so every length is checked
// against that buffer and every number against overflow.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace kaos::pax {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;
using Bytes = std::span<const u8>;

inline constexpr size_t kBlock = 512;
inline constexpr size_t kValueInHeader = size_t{64} * 1024; // §2: a larger value is a member
inline constexpr size_t kHeaderMax = size_t{512} * 1024;    // all records of a member, written
inline constexpr size_t kHeaderMaxRead = size_t{1024} * 1024;
inline constexpr u32 kDepthMax = 256; // directories of a path, when reading
inline constexpr size_t kPathMax = 4096;
inline constexpr size_t kNameMax = 255; // of an attribute, and of a path's part
inline constexpr u32 kVersion = 1;
inline constexpr size_t kReadBuffer = kHeaderMaxRead + 2 * (kPathMax + 1);
inline constexpr size_t kWriteBuffer = kHeaderMax + 4096;
// Where values that are too large for a header are (§4.4).
inline constexpr char kValuesDir[] = ".kaos-attributes/";

inline Bytes text(const char* s)
{
	return {reinterpret_cast<const u8*>(s), __builtin_strlen(s)};
}

struct Time {
	i64 seconds = 0;
	u32 nanos = 0; // 0 to 999,999,999: the time is seconds + nanos, also before 1970
	bool operator==(const Time&) const = default;
};

enum class Kind : u8 { File, Directory, Symlink, HardLink };

struct Member {
	Bytes path; // relative, without a `/` at its end
	Kind kind = Kind::File;
	Bytes link;   // a symbolic link's text; a hard link's member
	u64 size = 0; // of a file
	u32 mode = 0644;
	Time mtime;
	bool has_atime = false, has_created = false;
	Time atime, created;
};

struct Attribute {
	u32 type = 0;
	Bytes name;
	Bytes value;
};

class Sink
{
  public:
	virtual bool write(Bytes bytes) = 0; // false: it failed, and the writer stops
  protected:
	~Sink() = default;
};

class Source
{
  public:
	// As many as there are, up to `to`'s size: fewer only at the end.
	virtual size_t read(std::span<u8> to) = 0;

  protected:
	~Source() = default;
};

// True: every part of the path is a name that leads down, and there are at most kDepthMax.
// So not empty, not absolute, no `.` or `..`, no empty part, no NUL.
bool safe_path(Bytes path);
// An attribute's name by LLD-06.3's rules: 1 to 255 bytes, none of them 0.
bool attribute_name_ok(Bytes name);

class Writer
{
  public:
	// `buffer`: for the records of one member; kHeaderMax + 4 KiB is enough for all.
	Writer(Sink& sink, std::span<u8> buffer) : sink_(sink), buffer_(buffer) {}

	bool begin(); // the global header
	// A member's headers, and before them the attributes that are members of their own. A file's
	// contents follow with data(), then end(). False: the sink failed, the path or a name is one
	// that the reader would refuse, or the records do not fit in the buffer.
	bool member(const Member& m, std::span<const Attribute> attributes);
	bool data(Bytes bytes);
	// The file became shorter while it was read: the rest is 0, and short_by() says how much.
	bool end();
	bool finish(); // two blocks of 0
	u64 short_by() const { return short_; }
	bool failed() const { return failed_; }

  private:
	bool put(Bytes bytes);
	bool zeros(u64 count);
	bool header(Bytes name, char type, u64 size, u32 mode, Time mtime, Bytes link);
	bool record(Bytes key, Bytes value);
	bool record_time(const char* key, Time t);
	bool attribute(const Attribute& a, Time mtime);

	Sink& sink_;
	std::span<u8> buffer_;
	size_t used_ = 0; // of the buffer: the records
	u64 left_ = 0;    // of the member's contents
	u64 pad_ = 0;
	u64 short_ = 0;
	u64 values_ = 0;  // members under kValuesDir so far
	u64 headers_ = 0; // extended headers so far
	bool failed_ = false;
};

enum class Got : u8 {
	Member,  // the entry is filled in
	Refused, // a member that must not be unpacked: why() says why; next() goes on behind it
	End,
	Error, // the archive is broken from here on: error()
};
enum class Error : u8 { None, Truncated, Checksum, Number, TooLarge, Record };
enum class Why : u8 { None, Path, Attribute, Unsupported };

struct Entry {
	Bytes path, link; // in the reader's buffer, until the next next()
	Kind kind = Kind::File;
	u64 size = 0;
	u32 mode = 0;
	Time mtime, atime, created;
	bool has_atime = false, has_created = false;
	bool value_member = false; // under kValuesDir: an attribute's value (§4.4)
	u32 attributes = 0;        // records for attribute(): values and places of values
	u32 unknown = 0;           // `KAOS.` records of a kind that this reader does not know
};

// One attribute of the member. Records come in the archive's order: of two with one name the
// later one is the member's (§6).
struct Record {
	u32 type = 0;
	Bytes name;  // decoded, in the reader's own memory until the next call
	Bytes value; // if `at` is empty
	Bytes at;    // the member that holds the value: a safe path under kValuesDir
};

class Reader
{
  public:
	// `buffer`: for the records and long names of one member: kReadBuffer is enough for all
	// that is read. A member whose records do not fit, or that has more than kHeaderMaxRead of
	// them, is an error.
	Reader(Source& source, std::span<u8> buffer) : source_(source), buffer_(buffer) {}

	Got next(Entry& out);
	// The current member's contents; 0 at their end.
	size_t read(std::span<u8> to);
	bool attribute(u32 index, Record& out);
	Error error() const { return error_; }
	Why why() const { return why_; }
	u32 version() const { return version_; } // `KAOS.version` of the global header; 0: none

  private:
	Got fail(Error e);
	bool fill(std::span<u8> to);
	bool skip(u64 count);
	bool take(u64 size, std::span<u8> to);
	bool apply(Entry& out);
	bool nth(u32 index, Bytes& key, Bytes& value) const;
	size_t room() const;

	Source& source_;
	std::span<u8> buffer_;
	size_t records_ = 0;                   // bytes of extended records at the buffer's start
	size_t long_path_ = 0, long_link_ = 0; // GNU's long names behind them: their sizes
	u64 left_ = 0, pad_ = 0;               // of the current member
	u32 version_ = 0;
	Error error_ = Error::None;
	Why why_ = Why::None;
	bool over_ = false;
	u8 path_[257]{}; // of the ustar header: prefix, `/`, name
	u8 link_[101]{};
	u8 name_[kNameMax + 1]{}; // of attribute()
	Bytes x_path_, x_link_;
	mutable u32 cursor_index_ = 0; // attribute(): where the search goes on
	mutable size_t cursor_at_ = 0;
};

} // namespace kaos::pax
