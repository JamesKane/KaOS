// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The archive's reader (LLD-06.9 §4.5): pax, ustar, and GNU's long names. What it reads is a
// stranger's: nothing here trusts a length, a number or a name.
#include <kaos/pax/pax.hpp>

namespace kaos::pax {

namespace {

constexpr u64 kMost = 0x7FFF'FFFF'FFFF'FFFF;
constexpr size_t kLongMax = kPathMax + 1; // a long name of GNU's, with its NUL

bool same(Bytes a, const char* b)
{
	const Bytes other = text(b);
	return a.size() == other.size() && __builtin_memcmp(a.data(), other.data(), a.size()) == 0;
}

bool begins(Bytes a, const char* b)
{
	const Bytes other = text(b);
	return a.size() >= other.size() && __builtin_memcmp(a.data(), other.data(), other.size()) == 0;
}

size_t length_in(const u8* field, size_t width)
{
	size_t n = 0;
	while (n < width && field[n] != 0) {
		n++;
	}
	return n;
}

// A header's number: octal digits, or GNU's binary form with the first bit set.
bool number(const u8* field, size_t width, i64& out)
{
	u64 v = 0;
	if ((field[0] & 0x80) != 0) {
		const bool negative = (field[0] & 0x40) != 0;
		v = negative ? ~u64{0} : 0;
		v = (v << 6) | (u64{field[0]} & 0x3F);
		for (size_t i = 1; i < width; i++) {
			if ((v >> 55) != (negative ? 0x1FF : 0)) {
				return false; // it does not fit
			}
			v = (v << 8) | field[i];
		}
		out = i64(v);
		return true;
	}
	size_t i = 0;
	while (i < width && field[i] == ' ') {
		i++;
	}
	for (; i < width && field[i] != 0 && field[i] != ' '; i++) {
		if (field[i] < '0' || field[i] > '7' || v > (kMost >> 3)) {
			return false;
		}
		v = (v << 3) | u64(field[i] - '0');
	}
	out = i64(v);
	return true;
}

bool decimal(Bytes digits, u64& out)
{
	out = 0;
	if (digits.empty()) {
		return false;
	}
	for (const u8 c : digits) {
		if (c < '0' || c > '9' || out > (kMost - 9) / 10) {
			return false;
		}
		out = out * 10 + u64(c - '0');
	}
	return true;
}

// `[-]seconds[.fraction]`.
bool time_of(Bytes value, Time& out)
{
	const bool negative = !value.empty() && value[0] == '-';
	if (negative) {
		value = value.subspan(1);
	}
	size_t dot = 0;
	while (dot < value.size() && value[dot] != '.') {
		dot++;
	}
	u64 whole = 0, part = 0;
	if (!decimal(value.first(dot), whole)) {
		return false;
	}
	u64 unit = 100'000'000;
	for (size_t i = dot + 1; i < value.size(); i++, unit /= 10) {
		if (value[i] < '0' || value[i] > '9') {
			return false;
		}
		part += u64(value[i] - '0') * unit; // digits behind the ninth say nothing here
	}
	if (negative && part != 0) {
		whole += 1;
		part = 1'000'000'000 - part;
	}
	out.seconds = negative ? -i64(whole) : i64(whole);
	out.nanos = u32(part);
	return true;
}

// The record at `at`. False: there is none that is whole.
bool record_at(Bytes all, size_t& at, Bytes& key, Bytes& value)
{
	u64 length = 0;
	size_t i = at;
	for (; i < all.size() && all[i] != ' '; i++) {
		if (all[i] < '0' || all[i] > '9' || i - at >= 10) {
			return false;
		}
		length = length * 10 + u64(all[i] - '0');
	}
	const size_t digits = i - at;
#if defined(KAOS_PAX_FLAW_NO_BOUND)
	const bool fits = true; // the control: the record's own word for its length
#else
	const bool fits = length <= all.size() - at;
#endif
	if (digits == 0 || i >= all.size() || length < digits + 4 || !fits ||
	    all[at + size_t(length) - 1] != '\n') {
		return false;
	}
	const size_t end = at + size_t(length) - 1;
	size_t equals = i + 1;
	while (equals < end && all[equals] != '=') {
		equals++;
	}
	if (equals == end || equals == i + 1) {
		return false;
	}
	key = all.subspan(i + 1, equals - i - 1);
	value = all.subspan(equals + 1, end - equals - 1);
	at = end + 1;
	return true;
}

int hex(u8 c)
{
	return c >= '0' && c <= '9'   ? c - '0'
	       : c >= 'a' && c <= 'f' ? c - 'a' + 10
	       : c >= 'A' && c <= 'F' ? c - 'A' + 10
	                              : -1;
}

constexpr char kAttr[] = "KAOS.attr.";
constexpr char kAttrAt[] = "KAOS.attr-at.";

// `<type>.<name>` behind the prefix. `name`: kNameMax + 1 bytes.
bool attribute_key(Bytes rest, u32& type, u8* name, size_t& size)
{
	if (rest.size() < 10 || rest[8] != '.') {
		return false;
	}
	type = 0;
	for (size_t i = 0; i < 8; i++) {
		const int digit = hex(rest[i]);
		if (digit < 0) {
			return false;
		}
		type = (type << 4) | u32(digit);
	}
	size = 0;
	for (size_t i = 9; i < rest.size(); i++) {
		u8 c = rest[i];
		if (c == '%') {
			const int high = i + 2 < rest.size() ? hex(rest[i + 1]) : -1;
			const int low = high >= 0 ? hex(rest[i + 2]) : -1;
			if (low < 0) {
				return false;
			}
			c = u8(high * 16 + low);
			i += 2;
		}
		if (c == 0 || size == kNameMax) {
			return false;
		}
		name[size++] = c;
	}
	return size != 0;
}

} // namespace

Got Reader::fail(Error e)
{
	error_ = e;
	over_ = true;
	left_ = pad_ = 0;
	return Got::Error;
}

bool Reader::fill(std::span<u8> to)
{
	return source_.read(to) == to.size();
}

bool Reader::skip(u64 count)
{
	u8 scratch[kBlock];
	while (count != 0) {
		const size_t n = count < kBlock ? size_t(count) : kBlock;
		if (!fill({scratch, n})) {
			return false;
		}
		count -= n;
	}
	return true;
}

// What the buffer and the limit leave for one more piece.
size_t Reader::room() const
{
	const size_t mine = buffer_.size() < 2 * kLongMax ? 0 : buffer_.size() - 2 * kLongMax;
	const size_t most = mine < kHeaderMaxRead ? mine : kHeaderMaxRead;
	return records_ < most ? most - records_ : 0;
}

// A header's contents and the rest of their last block.
bool Reader::take(u64 size, std::span<u8> to)
{
	return fill(to) && skip((kBlock - size % kBlock) % kBlock);
}

size_t Reader::read(std::span<u8> to)
{
	const size_t n = to.size() < left_ ? to.size() : size_t(left_);
	if (n == 0 || over_) {
		return 0;
	}
	if (!fill(to.first(n))) {
		(void)fail(Error::Truncated);
		return 0;
	}
	left_ -= n;
	return n;
}

// The extended records of the member. False: error_ is set.
bool Reader::apply(Entry& out)
{
	const Bytes all{buffer_.data() + 2 * kLongMax, records_};
	Bytes key, value;
	for (size_t at = 0; at < all.size();) {
		if (!record_at(all, at, key, value)) {
			error_ = Error::Record;
			return false;
		}
		u64 size = 0;
		bool good = true;
		if (begins(key, kAttr) || begins(key, kAttrAt)) {
			const bool there = begins(key, kAttrAt);
			u32 type = 0;
			size_t n = 0;
			if (!attribute_key(key.subspan(there ? sizeof kAttrAt - 1 : sizeof kAttr - 1), type,
			                   name_, n) ||
			    (there && !(safe_path(value) && begins(value, kValuesDir)))) {
				why_ = Why::Attribute;
			}
			out.attributes++;
		} else if (same(key, "KAOS.created")) {
			good = time_of(value, out.created);
			out.has_created = true;
		} else if (begins(key, "KAOS.")) {
			out.unknown += same(key, "KAOS.version") ? 0 : 1;
		} else if (value.empty()) {
			// POSIX: an empty value takes an earlier record of this key away. Nothing is earlier.
		} else if (same(key, "path")) {
			x_path_ = value;
		} else if (same(key, "linkpath")) {
			x_link_ = value;
		} else if (same(key, "size")) {
			good = decimal(value, size);
			out.size = size;
		} else if (same(key, "mtime")) {
			good = time_of(value, out.mtime);
		} else if (same(key, "atime")) {
			good = time_of(value, out.atime);
			out.has_atime = true;
		}
		if (!good) {
			error_ = Error::Number;
			return false;
		}
	}
	return true;
}

Got Reader::next(Entry& out)
{
	if (over_) {
		return error_ == Error::None ? Got::End : Got::Error;
	}
	if (!skip(left_ + pad_)) {
		return fail(Error::Truncated);
	}
	left_ = pad_ = 0;
	records_ = long_path_ = long_link_ = 0;
	cursor_index_ = 0;
	cursor_at_ = 0;
	x_path_ = x_link_ = {};
	why_ = Why::None;
	out = {};
	u8 h[kBlock];
	for (;;) {
		const size_t got = source_.read(h);
		bool nothing = got == kBlock;
		for (size_t i = 0; nothing && i < kBlock; i++) {
			nothing = h[i] == 0;
		}
		if (got == 0 || nothing) {
			over_ = true; // the end's blocks of 0, or an archive without them
			return Got::End;
		}
		if (got != kBlock) {
			return fail(Error::Truncated);
		}
		i64 said = 0, size = 0;
		u32 sum = 0;
		for (size_t i = 0; i < kBlock; i++) {
			sum += i >= 148 && i < 156 ? u32{' '} : h[i];
		}
		if (!number(h + 148, 8, said) || said != i64(sum)) {
			return fail(Error::Checksum);
		}
		if (!number(h + 124, 12, size) || size < 0) {
			return fail(Error::Number);
		}
		const u8 type = h[156];
		if (type == 'L' || type == 'K') {
			// GNU's long names: each has a place of its own at the buffer's start. The records
			// are behind them, at its end, where a step too far is a step out of it.
			if (u64(size) > kLongMax || buffer_.size() < 2 * kLongMax) {
				return fail(Error::TooLarge);
			}
			const auto n = size_t(size);
			const size_t at = type == 'L' ? 0 : kLongMax;
			if (!take(u64(size), buffer_.subspan(at, n))) {
				return fail(Error::Truncated);
			}
			(type == 'L' ? long_path_ : long_link_) = n;
			continue;
		}
		if (type == 'g' || type == 'x') {
			// A global header says nothing that this reader takes but the version: it is read
			// behind what is kept, and forgotten.
			if (type == 'x') {
				records_ = 0;
			}
			if (u64(size) > room()) {
				return fail(Error::TooLarge);
			}
			const auto n = size_t(size);
			const std::span<u8> to = buffer_.subspan(2 * kLongMax + records_, n);
			if (!take(u64(size), to)) {
				return fail(Error::Truncated);
			}
			Bytes key, value;
			for (size_t at = 0; at < n;) {
				if (!record_at(to, at, key, value)) {
					return fail(Error::Record);
				}
				u64 version = 0;
				if (type == 'g' && same(key, "KAOS.version") && decimal(value, version)) {
					version_ = version < 0xFFFF'FFFF ? u32(version) : 0xFFFF'FFFF;
				}
			}
			records_ = type == 'x' ? n : records_;
			continue;
		}
		// The member itself.
		i64 mode = 0, mtime = 0;
		if (!number(h + 100, 8, mode) || !number(h + 136, 12, mtime)) {
			return fail(Error::Number);
		}
		out.size = u64(size);
		out.mode = u32(mode) & 07777;
		out.mtime = {.seconds = mtime, .nanos = 0};
		if (!apply(out)) {
			return fail(error_);
		}
		if (out.size > kMost) {
			return fail(Error::Number);
		}
		size_t n = 0;
		const bool ustar = __builtin_memcmp(h + 257, "ustar", 5) == 0;
		if (const size_t prefix = ustar ? length_in(h + 345, 155) : 0; prefix != 0) {
			__builtin_memcpy(path_, h + 345, prefix);
			path_[prefix] = '/';
			n = prefix + 1;
		}
		const size_t name = length_in(h, 100);
		__builtin_memcpy(path_ + n, h, name);
		const size_t link = length_in(h + 157, 100);
		__builtin_memcpy(link_, h + 157, link);
		const auto trimmed = [](Bytes long_name) {
			while (!long_name.empty() && long_name.back() == 0) {
				long_name = long_name.first(long_name.size() - 1);
			}
			return long_name;
		};
		out.path = !x_path_.empty()  ? x_path_
		           : long_path_ != 0 ? trimmed({buffer_.data(), long_path_})
		                             : Bytes{path_, n + name};
		out.link = !x_link_.empty()  ? x_link_
		           : long_link_ != 0 ? trimmed({buffer_.data() + kLongMax, long_link_})
		                             : Bytes{link_, link};
		// `./name`, as an archive of `.` has it, is `name`: a member's, and a hard link's.
		const auto from_dot = [](Bytes path) {
			while (path.size() >= 2 && path[0] == '.' && path[1] == '/') {
				path = path.subspan(2);
				while (!path.empty() && path[0] == '/') {
					path = path.subspan(1);
				}
			}
			return path;
		};
		out.path = from_dot(out.path);
		if (type == '1') {
			out.link = from_dot(out.link);
		}
		bool slash = false;
		while (out.path.size() > 1 && out.path.back() == '/') {
			out.path = out.path.first(out.path.size() - 1);
			slash = true;
		}
		// The directory that was packed itself: it is the target, which is there.
		const bool itself = (type == '5' || slash || out.path.empty()) &&
		                    (out.path.empty() || (out.path.size() == 1 && out.path[0] == '.'));
		bool contents = false;
		switch (type) {
		case '0':
		case 0:
		case '7':
			out.kind = slash ? Kind::Directory : Kind::File;
			contents = !slash;
			break;
		case '5':
			out.kind = Kind::Directory;
			break;
		case '2':
			out.kind = Kind::Symlink;
			break;
		case '1':
			out.kind = Kind::HardLink;
			break;
		default:
			why_ = Why::Unsupported; // devices, pipes, sparse files: skipped, with their contents
			contents = true;
		}
		left_ = contents ? out.size : 0;
		pad_ = (kBlock - left_ % kBlock) % kBlock;
		out.size = out.kind == Kind::File ? left_ : 0;
		if (itself && out.kind == Kind::Directory) {
			// Nothing to refuse.
		} else if (!safe_path(out.path) || (out.kind == Kind::HardLink && !safe_path(out.link)) ||
		           out.link.size() > kPathMax) {
			why_ = why_ == Why::None ? Why::Path : why_;
		}
		if (itself && why_ == Why::None && left_ == 0) {
			records_ = long_path_ = long_link_ = 0;
			x_path_ = x_link_ = {};
			out = {};
			continue;
		}
		out.value_member = out.kind == Kind::File && begins(out.path, kValuesDir);
		return why_ == Why::None ? Got::Member : Got::Refused;
	}
}

bool Reader::nth(u32 index, Bytes& key, Bytes& value) const
{
	if (index < cursor_index_) {
		cursor_index_ = 0;
		cursor_at_ = 0;
	}
	const Bytes all{buffer_.data() + 2 * kLongMax, records_};
	for (size_t at = cursor_at_; at < all.size();) {
		const size_t here = at;
		if (!record_at(all, at, key, value)) {
			return false;
		}
		if (!begins(key, kAttr) && !begins(key, kAttrAt)) {
			continue;
		}
		if (cursor_index_ == index) {
			cursor_at_ = here; // the same one again, or the next, costs one step
			return true;
		}
		cursor_index_++;
		cursor_at_ = at;
	}
	return false;
}

bool Reader::attribute(u32 index, Record& out)
{
	Bytes key, value;
	if (over_ || !nth(index, key, value)) {
		return false;
	}
	const bool there = begins(key, kAttrAt);
	size_t n = 0;
	out = {};
	if (!attribute_key(key.subspan(there ? sizeof kAttrAt - 1 : sizeof kAttr - 1), out.type, name_,
	                   n)) {
		return false;
	}
	out.name = {name_, n};
	(there ? out.at : out.value) = value;
	return true;
}

} // namespace kaos::pax
