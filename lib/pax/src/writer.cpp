// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The archive's writer (LLD-06.9 §4.3, §4.4).
#include <kaos/pax/pax.hpp>

namespace kaos::pax {

namespace {

constexpr u64 kOctal11 = 077777777777; // what 11 octal digits say
constexpr u8 kHex[] = "0123456789abcdef";
constexpr u8 kHexUpper[] = "0123456789ABCDEF";

size_t decimal(u8* to, u64 v)
{
	u8 digits[20];
	size_t n = 0;
	do {
		digits[n++] = u8('0' + v % 10);
		v /= 10;
	} while (v != 0);
	for (size_t i = 0; i < n; i++) {
		to[i] = digits[n - 1 - i];
	}
	return n;
}

// `width` - 1 octal digits and a NUL.
void octal(u8* field, size_t width, u64 v)
{
	field[width - 1] = 0;
	for (size_t i = width - 1; i-- != 0;) {
		field[i] = u8('0' + (v & 7));
		v >>= 3;
	}
}

bool plain(Bytes text, size_t most)
{
	if (text.size() > most) {
		return false;
	}
	for (const u8 c : text) {
		if (c >= 0x80) {
			return false;
		}
	}
	return true;
}

// What a reader without the extended header sees: as much as fits, in ASCII.
void fallback(u8* field, size_t width, Bytes text, bool slash)
{
	size_t n = 0;
	for (; n < text.size() && n < width - (slash ? 1 : 0); n++) {
		field[n] = text[n] < 0x80 ? text[n] : u8('_');
	}
	if (slash) {
		field[n] = '/';
	}
}

struct Key {
	u8 bytes[16 + 9 + kNameMax * 3]{};
	size_t size = 0;
	void add(Bytes more)
	{
		__builtin_memcpy(bytes + size, more.data(), more.size());
		size += more.size();
	}
	// `KAOS.attr.<type>.<name>`: the key ends at the first `=`, so the name has none.
	Key(const char* kind, u32 type, Bytes name)
	{
		add(text(kind));
		for (u32 shift = 32; shift != 0;) {
			shift -= 4;
			bytes[size++] = kHex[(type >> shift) & 15];
		}
		bytes[size++] = '.';
		for (const u8 c : name) {
#if defined(KAOS_PAX_FLAW_RAW_EQUALS)
			const bool escape = c == '%' || c < 0x21; // the control: `=` as it is
#else
			const bool escape = c == '%' || c == '=' || c < 0x21;
#endif
			if (escape) {
				bytes[size++] = '%';
				bytes[size++] = kHexUpper[c >> 4];
				bytes[size++] = kHexUpper[c & 15];
			} else {
				bytes[size++] = c;
			}
		}
	}
	Bytes all() const { return {bytes, size}; }
};

} // namespace

bool safe_path(Bytes path)
{
	if (path.empty() || path.size() > kPathMax) {
		return false;
	}
	u32 parts = 0;
	for (size_t at = 0; at <= path.size();) {
		size_t end = at;
		while (end < path.size() && path[end] != '/') {
			if (path[end++] == 0) {
				return false;
			}
		}
		const size_t n = end - at;
		if (n == 0 || n > kNameMax || (n == 1 && path[at] == '.') ||
		    (n == 2 && path[at] == '.' && path[at + 1] == '.') || ++parts > kDepthMax) {
			return false;
		}
		at = end + 1;
	}
	return true;
}

bool attribute_name_ok(Bytes name)
{
	if (name.empty() || name.size() > kNameMax) {
		return false;
	}
	for (const u8 c : name) {
		if (c == 0) {
			return false;
		}
	}
	return true;
}

bool Writer::put(Bytes bytes)
{
	failed_ = failed_ || !sink_.write(bytes);
	return !failed_;
}

bool Writer::zeros(u64 count)
{
	static constexpr u8 kZeros[kBlock]{};
	while (count != 0 && !failed_) {
		const size_t n = count < kBlock ? size_t(count) : kBlock;
		(void)put({kZeros, n});
		count -= n;
	}
	return !failed_;
}

bool Writer::header(Bytes name, char type, u64 size, u32 mode, Time mtime, Bytes link)
{
	u8 h[kBlock]{};
	fallback(h, 100, name, type == '5' && name.size() < 100);
	octal(h + 100, 8, mode & 07777);
	octal(h + 108, 8, 0); // uid and gid mean nothing on another machine
	octal(h + 116, 8, 0);
	octal(h + 124, 12, size <= kOctal11 ? size : 0);
	octal(h + 136, 12,
	      mtime.seconds < 0                ? 0
	      : u64(mtime.seconds) <= kOctal11 ? u64(mtime.seconds)
	                                       : kOctal11);
	h[156] = u8(type);
	fallback(h + 157, 100, link, false);
	__builtin_memcpy(h + 257, "ustar\00000", 8);
	__builtin_memset(h + 148, ' ', 8);
	u32 sum = 0;
	for (const u8 c : h) {
		sum += c;
	}
	octal(h + 148, 7, sum);
	return put(h);
}

// `length key=value\n`; the length counts itself.
bool Writer::record(Bytes key, Bytes value)
{
	const size_t body = 1 + key.size() + 1 + value.size() + 1;
	u8 digits[20];
	size_t length = body + decimal(digits, body);
	length = body + decimal(digits, length);
	if (length > buffer_.size() - used_) {
		return false;
	}
	u8* to = buffer_.data() + used_;
	to += decimal(to, length);
	*to++ = ' ';
	__builtin_memcpy(to, key.data(), key.size());
	to += key.size();
	*to++ = '=';
	if (!value.empty()) {
		__builtin_memcpy(to, value.data(), value.size());
	}
	to[value.size()] = '\n';
	used_ += length;
	return true;
}

// Seconds with a fraction, as POSIX has times; before 1970 with a sign.
bool Writer::record_time(const char* key, Time t)
{
	u8 value[40];
	size_t n = 0;
	u64 whole = u64(t.seconds), part = t.nanos;
	if (t.seconds < 0) {
		value[n++] = '-';
		whole = ~u64(t.seconds) + 1;
		if (part != 0) {
			whole -= 1;
			part = 1'000'000'000 - part;
		}
	}
	n += decimal(value + n, whole);
	if (part != 0) {
		value[n++] = '.';
		for (u64 unit = 100'000'000; unit != 0; unit /= 10) {
			value[n++] = u8('0' + part / unit % 10);
		}
	}
	return record(text(key), {value, n});
}

// One attribute: a record, or a member of its own and a record that says where (§4.4).
bool Writer::attribute(const Attribute& a, Time mtime)
{
#if defined(KAOS_PAX_FLAW_ALL_IN_HEADER)
	const bool inside = true; // the control: whatever its size
#else
	const bool inside = a.value.size() <= kValueInHeader &&
	                    used_ + a.value.size() + sizeof(Key::bytes) + 32 <= kHeaderMax;
#endif
	if (inside) {
		return record(Key("KAOS.attr.", a.type, a.name).all(), a.value);
	}
	u8 path[sizeof kValuesDir + 20];
	size_t n = sizeof kValuesDir - 1;
	__builtin_memcpy(path, kValuesDir, n);
	n += decimal(path + n, values_++);
	const u64 size = a.value.size();
	return header({path, n}, '0', size, 0600, mtime, {}) && put(a.value) &&
	       zeros((kBlock - size % kBlock) % kBlock) &&
	       record(Key("KAOS.attr-at.", a.type, a.name).all(), {path, n});
}

bool Writer::begin()
{
	used_ = 0;
	if (!record(text("KAOS.version"), text("1"))) {
		return false;
	}
	const size_t size = used_;
	used_ = 0;
	return header(text("pax_global_header"), 'g', size, 0644, {}, {}) &&
	       put({buffer_.data(), size}) && zeros(kBlock - size);
}

bool Writer::member(const Member& m, std::span<const Attribute> attributes)
{
	if (failed_ || left_ != 0 || !safe_path(m.path) ||
	    (m.kind == Kind::HardLink && !safe_path(m.link)) || m.link.size() > kPathMax) {
		return false;
	}
	for (const Attribute& a : attributes) {
		if (!attribute_name_ok(a.name)) {
			return false;
		}
	}
	const bool directory = m.kind == Kind::Directory;
	const u64 size = m.kind == Kind::File ? m.size : 0;
	used_ = 0;
	bool good = true;
	if (!plain(m.path, directory ? 99 : 100)) {
		good = record(text("path"), m.path);
	}
	if (!plain(m.link, 100)) {
		good = good && record(text("linkpath"), m.link);
	}
	if (size > kOctal11) {
		u8 digits[20];
		good = good && record(text("size"), {digits, decimal(digits, size)});
	}
	if (m.mtime.nanos != 0 || m.mtime.seconds < 0 || u64(m.mtime.seconds) > kOctal11) {
		good = good && record_time("mtime", m.mtime);
	}
	good = good && (!m.has_atime || record_time("atime", m.atime)) &&
	       (!m.has_created || record_time("KAOS.created", m.created));
	for (const Attribute& a : attributes) {
		good = good && attribute(a, m.mtime);
	}
	if (!good) {
		failed_ = true; // members may have been written already
		return false;
	}
	if (used_ != 0) {
		u8 name[40] = "PaxHeaders/";
		const size_t n = 11 + decimal(name + 11, headers_++);
		good = header({name, n}, 'x', used_, 0644, m.mtime, {}) && put({buffer_.data(), used_}) &&
		       zeros((kBlock - used_ % kBlock) % kBlock);
	}
	const char type = directory                  ? '5'
	                  : m.kind == Kind::Symlink  ? '2'
	                  : m.kind == Kind::HardLink ? '1'
	                                             : '0';
	good = good && header(m.path, type, size, m.mode, m.mtime, m.link);
	left_ = good ? size : 0;
	pad_ = (kBlock - size % kBlock) % kBlock;
	short_ = 0;
	return good;
}

bool Writer::data(Bytes bytes)
{
	if (bytes.size() > left_) {
		failed_ = true; // more than the header said
		return false;
	}
	left_ -= bytes.size();
	return put(bytes);
}

bool Writer::end()
{
	short_ = left_;
	const u64 rest = left_ + pad_;
	left_ = pad_ = 0;
	return zeros(rest);
}

bool Writer::finish()
{
	return left_ == 0 && zeros(2 * kBlock);
}

} // namespace kaos::pax
