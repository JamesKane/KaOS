// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.3 §3.8: index keys. The order of the bytes is the order of the values.
#include <kaos/kfs/key.hpp>

namespace kaos::kfs {

namespace {

void be(u64 v, u8* out)
{
	for (unsigned i = 0; i < 8; i++) {
		out[i] = u8(v >> (8 * (7 - i)));
	}
}

template <class T> T get(Bytes b)
{
	T v{};
	__builtin_memcpy(&v, b.data(), sizeof v);
	return v;
}

std::size_t string_key(const unicode::Tables& t, Bytes text, u8* out, bool end)
{
	std::size_t n = 0;
	while (n < text.size() && text[n] != 0) {
		n++;
	}
	text = text.first(n);
	if (!unicode::utf8_valid(text)) {
		return 0;
	}
	const unicode::Result r = unicode::nfc(t, text, {out, kNameMax}, true);
	if (end) {
		out[r.size] = 0;
	}
	return r.size + (end ? 1 : 0);
}

} // namespace

KeyClass key_class(u32 type)
{
	switch (type) {
	case kTypeInt8:
	case kTypeInt16:
	case kTypeInt32:
	case kTypeInt64:
	case kTypeTime:
	case kTypeOff:
	case kTypeSSize:
		return KeyClass::Int;
	case kTypeUInt8:
	case kTypeUInt16:
	case kTypeUInt32:
	case kTypeUInt64:
	case kTypeSize:
	case kTypeBool:
		return KeyClass::UInt;
	case kTypeFloat:
	case kTypeDouble:
		return KeyClass::Double;
	case kTypeString:
	case kTypeMime:
		return KeyClass::String;
	default:
		return KeyClass::None;
	}
}

std::size_t encode_int(i64 v, u8* out)
{
#if defined(KAOS_KFS_FLAW_SIGN)
	be(u64(v), out);
#else
	be(u64(v) ^ (u64{1} << 63), out);
#endif
	return 8;
}

std::size_t encode_uint(u64 v, u8* out)
{
	be(v, out);
	return 8;
}

std::size_t encode_double(double v, u8* out)
{
	if (v != v) {
		return 0;
	}
	if (v == 0) {
		v = 0; // -0 is +0
	}
	u64 bits;
	__builtin_memcpy(&bits, &v, sizeof bits);
	be((bits >> 63) != 0 ? ~bits : bits ^ (u64{1} << 63), out);
	return 8;
}

std::size_t encode_string(const unicode::Tables& t, Bytes text, u8* out)
{
	return string_key(t, text, out, true);
}

std::size_t encode_prefix(const unicode::Tables& t, Bytes text, u8* out)
{
	return string_key(t, text, out, false);
}

std::size_t encode_index_key(u32 type, Bytes value, u64 ino, const unicode::Tables& t,
                             u8 (&out)[kKeyMax])
{
	std::size_t n = 0;
	const std::size_t size = value.size();
	switch (type) {
	case kTypeInt8:
		n = size == 1 ? encode_int(get<std::int8_t>(value), out) : 0;
		break;
	case kTypeInt16:
		n = size == 2 ? encode_int(get<std::int16_t>(value), out) : 0;
		break;
	case kTypeInt32:
		n = size == 4 ? encode_int(get<std::int32_t>(value), out) : 0;
		break;
	case kTypeTime:
		n = size == 4   ? encode_int(get<std::int32_t>(value), out)
		    : size == 8 ? encode_int(get<i64>(value), out)
		                : 0;
		break;
	case kTypeInt64:
	case kTypeOff:
	case kTypeSSize:
		n = size == 8 ? encode_int(get<i64>(value), out) : 0;
		break;
	case kTypeUInt8:
	case kTypeBool:
		n = size == 1 ? encode_uint(get<u8>(value), out) : 0;
		break;
	case kTypeUInt16:
		n = size == 2 ? encode_uint(get<u16>(value), out) : 0;
		break;
	case kTypeUInt32:
		n = size == 4 ? encode_uint(get<u32>(value), out) : 0;
		break;
	case kTypeUInt64:
	case kTypeSize:
		n = size == 8 ? encode_uint(get<u64>(value), out) : 0;
		break;
	case kTypeFloat:
		n = size == 4 ? encode_double(double{get<float>(value)}, out) : 0;
		break;
	case kTypeDouble:
		n = size == 8 ? encode_double(get<double>(value), out) : 0;
		break;
	case kTypeString:
	case kTypeMime:
		n = encode_string(t, value, out);
		break;
	default:
		break;
	}
	if (n == 0) {
		return 0;
	}
	be(ino, out + n);
	return n + 8;
}

} // namespace kaos::kfs
