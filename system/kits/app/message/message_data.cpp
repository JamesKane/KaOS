// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "message_data.hpp"

#include <algorithm>
#include <atomic>

// The controls of the host's tests (LLD-04.1 §8). Each is one mistake.
#ifndef KAOS_BE_FLAW_PADDING // the padding behind an item is left as the heap had it
#define KAOS_BE_FLAW_PADDING 0
#endif
#ifndef KAOS_BE_FLAW_SWAPPED // two fields of the header change places
#define KAOS_BE_FLAW_SWAPPED 0
#endif
#ifndef KAOS_BE_FLAW_NO_INDEX // names are searched in order
#define KAOS_BE_FLAW_NO_INDEX 0
#endif
#ifdef KAOS_BE_FLAW_RULE // a rule of the check is left out
#define KAOS_BE_JUDGE(rule, ok) ((ok) || (rule) == Rule::KAOS_BE_FLAW_RULE)
#else
#define KAOS_BE_JUDGE(rule, ok) ((void)(rule), (ok))
#endif

namespace BPrivate {

#ifdef KAOS_BE_COUNTS // for the test of how often a search looks at a name
std::atomic<uint64_t> g_looked;
#define KAOS_BE_LOOKED() (void)g_looked.fetch_add(1, std::memory_order_relaxed)
#else
#define KAOS_BE_LOOKED() (void)0
#endif

namespace {

constexpr uint32_t kMaxDepth = 32;

template <class T> const T& at(const std::byte* bytes)
{
	return *reinterpret_cast<const T*>(bytes);
}
template <class T> T& at(std::byte* bytes)
{
	return *reinterpret_cast<T*>(bytes);
}

bool before(const Field& a, uint32_t hash, std::string_view name)
{
	KAOS_BE_LOOKED();
	return a.hash != hash ? a.hash < hash : a.name_view() < name;
}

bool inside(const std::vector<std::byte>& bytes, const std::byte* p)
{
	return !std::less<const std::byte*>()(p, bytes.data()) &&
	       std::less<const std::byte*>()(p, bytes.data() + bytes.size());
}

// Is this what an item of the type may be? §2.1.
bool item_ok(uint32_t type, bool fixed, Item item)
{
	const TypeRule rule = type_rule(type);
	const auto text_ok = [&](uint32_t from) {
		return item.size > from && item.data[item.size - 1] == std::byte{0} &&
		       std::memchr(item.data + from, 0, item.size - from - 1) == nullptr;
	};
	switch (type) {
	case B_BOOL_TYPE:
		return item.size == 1 && item.data[0] <= std::byte{1};
	case B_STRING_TYPE:
		return text_ok(0);
	case B_REF_TYPE:
		return text_ok(sizeof(FlatRef));
	case B_MESSAGE_TYPE:
		return item.size >= sizeof(FlatHeader) && item.size % 8 == 0;
	case B_POINTER_TYPE:
	case B_OBJECT_TYPE:
		return item.size == sizeof(void*);
	default:
		break;
	}
	if (rule.kind == TypeRule::fixed) {
		return item.size == rule.size;
	}
	return rule.kind == TypeRule::own && (item.size != 0 || !fixed);
}

} // namespace

FlatBuffer::~FlatBuffer() = default;

Delivery::~Delivery() = default;

void MessageData::make_empty()
{
	fields.clear();
	index.clear();
	sorted = 0;
	flat = {};
	base = nullptr;
	caps = {};
	specifier = -1;
}

MessageData::MessageData(const MessageData& other)
    : index(other.index), sorted(other.sorted), flat(other.flat), base(other.base),
      caps(other.caps), specifier(other.specifier),
      delivery(other.delivery == nullptr ? nullptr : other.delivery->copy())
{
	fields.reserve(other.fields.size());
	for (const Field& f : other.fields) {
		Field& to = fields.emplace_back();
		to.type = f.type;
		to.flags = f.flags;
		to.hash = f.hash;
		to.count = f.count;
		to.size = f.size;
		to.name_length = f.name_length;
		to.name = f.name;
		to.flat = f.flat;
		if (f.own_name != nullptr) {
			to.own_name.reset(new char[size_t{f.name_length} + 1]);
			std::memcpy(to.own_name.get(), f.name, size_t{f.name_length} + 1);
			to.name = to.own_name.get();
		}
		if (f.own != nullptr) {
			to.own = std::make_unique<Field::Own>(*f.own);
		}
	}
}

// ---- Finding ------------------------------------------------------------------------------------

void MessageData::sort_index() const
{
	const auto less = [this](uint32_t a, uint32_t b) {
		return before(fields[a], fields[b].hash, fields[b].name_view());
	};
	const auto middle = index.begin() + sorted;
	std::sort(middle, index.end(), less);
	std::inplace_merge(index.begin(), middle, index.end(), less);
	sorted = uint32_t(index.size());
}

int32_t MessageData::find(std::string_view name) const
{
	const uint32_t hash = name_hash(name.data(), name.size());
	const auto is = [&](uint32_t i) {
		KAOS_BE_LOOKED();
		return fields[i].hash == hash && fields[i].name_view() == name;
	};
	if (fields.size() < kIndexFrom || KAOS_BE_FLAW_NO_INDEX) {
		for (uint32_t i = 0; i < fields.size(); i++) {
			if (is(i)) {
				return int32_t(i);
			}
		}
		return -1;
	}
	if (index.size() != fields.size()) { // fields came, or it was dropped
		index.reserve(fields.capacity());
		for (auto i = uint32_t(index.size()); i < fields.size(); i++) {
			index.push_back(i);
		}
	}
	if (index.size() - sorted > kTail) {
		sort_index();
	}
	const auto end = index.begin() + sorted;
	const auto found = std::lower_bound(index.begin(), end, name, [&](uint32_t i, auto& what) {
		return before(fields[i], hash, what);
	});
	if (found != end && is(*found)) {
		return int32_t(*found);
	}
	for (uint32_t n = sorted; n < index.size(); n++) {
		if (is(index[n])) {
			return int32_t(index[n]);
		}
	}
	return -1;
}

Item MessageData::item(const Field& f, uint32_t n) const
{
	const std::byte* const bytes = f.own != nullptr ? f.own->bytes.data() : f.flat;
	if (f.fixed()) {
		return {bytes + size_t{n} * f.size, f.size};
	}
	if (f.own != nullptr) {
		return {bytes + f.own->pairs[n].offset, f.own->pairs[n].size};
	}
	const FlatPair& pair = reinterpret_cast<const FlatPair*>(f.flat)[n];
	return {base + pair.offset, pair.size};
}

Ref<Cap> MessageData::cap(const Field& f, uint32_t n) const
{
	if (f.own != nullptr) {
		return f.own->caps[n];
	}
	const auto i = at<uint32_t>(item(f, n).data);
	return i == kNoCap ? Ref<Cap>() : caps.set->caps[size_t{caps.first} + i];
}

CapRange MessageData::nested_caps(const Field& f, uint32_t n) const
{
	if (f.own != nullptr) {
		return f.own->nested[n];
	}
	return {caps.set, caps.first + at<FlatHeader>(item(f, n).data).cap_base};
}

status_t MessageData::look(std::string_view name, uint32_t type, int32_t n,
                           const Field*& field) const
{
	const int32_t i = find(name);
	if (i < 0) {
		return B_NAME_NOT_FOUND;
	}
	field = &fields[size_t(i)];
	if (type != B_ANY_TYPE && field->type != type) {
		return B_BAD_TYPE;
	}
	return n < 0 || uint32_t(n) >= field->count ? B_BAD_INDEX : B_OK;
}

// ---- Changing -----------------------------------------------------------------------------------

void MessageData::own(Field& f)
{
	if (f.own != nullptr) {
		return;
	}
	auto own = std::make_unique<Field::Own>();
	const TypeRule rule = type_rule(f.type);
	if (f.fixed()) {
		own->bytes.assign(f.flat, f.flat + size_t{f.count} * f.size);
	} else {
		own->pairs.reserve(f.count);
		for (uint32_t n = 0; n < f.count; n++) {
			const Item it = item(f, n);
			own->pairs.push_back({uint32_t(own->bytes.size()), it.size});
			own->bytes.insert(own->bytes.end(), it.data, it.data + round8(it.size));
		}
	}
	for (uint32_t n = 0; rule.capability && n < f.count; n++) {
		own->caps.push_back(cap(f, n));
	}
	for (uint32_t n = 0; f.type == B_MESSAGE_TYPE && n < f.count; n++) {
		own->nested.push_back(nested_caps(f, n));
	}
	f.own = std::move(own);
	f.flat = nullptr;
}

status_t MessageData::add(std::string_view name, uint32_t type, bool fixed, Item it, Ref<Cap> cap,
                          CapRange nested, int32_t expect)
{
	const TypeRule rule = type_rule(type);
	const bool pointer = type == B_POINTER_TYPE || type == B_OBJECT_TYPE;
	if (rule.kind != TypeRule::own) {
		fixed = rule.kind == TypeRule::fixed || pointer;
	}
	if (name.data() == nullptr || name.size() > kMaxName ||
	    name.find('\0') != std::string_view::npos || it.size > kMaxFlatSize ||
	    !item_ok(type, fixed, it)) {
		return B_BAD_VALUE;
	}
	const int32_t old = find(name);
	Field fresh;
	Field* f = old < 0 ? &fresh : &fields[size_t(old)];
	if (old < 0) {
		f->type = type;
		f->flags = (fixed ? kFixedSize : 0) | (rule.capability ? kCapability : 0);
		f->hash = name_hash(name.data(), name.size());
		f->size = fixed ? it.size : 0;
		f->name_length = uint32_t(name.size());
		f->own_name.reset(new char[name.size() + 1]);
		std::memcpy(f->own_name.get(), name.data(), name.size());
		f->own_name[name.size()] = 0;
		f->name = f->own_name.get();
		f->own = std::make_unique<Field::Own>();
		if (expect > 1) { // the caller's hint, not more than he can have meant
			f->own->bytes.reserve(std::min<size_t>(size_t(expect) * round8(it.size), 1u << 20));
		}
	} else if (f->type != type) {
		return B_BAD_TYPE;
	} else if (f->fixed() != fixed || (fixed && f->size != it.size)) {
		return B_BAD_VALUE;
	} else {
		own(*f);
	}

	Field::Own& o = *f->own;
	const size_t at = o.bytes.size();
	const size_t length = fixed ? it.size : round8(it.size);
	if (at + length > kMaxFlatSize) {
		return B_BAD_VALUE;
	}
	if (inside(o.bytes, it.data)) { // it is one of the field's own
		const std::vector<std::byte> copy(it.data, it.data + it.size);
		return add(name, type, fixed, {copy.data(), it.size}, std::move(cap), std::move(nested));
	}
	// All that can fail comes first, and what is there grows by half at least.
	const auto room = [](auto& v, size_t more) {
		if (v.capacity() - v.size() < more) {
			v.reserve(std::max(v.size() + more, v.size() + v.size() / 2));
		}
	};
	room(o.bytes, length);
	room(o.pairs, fixed ? 0 : 1);
	room(o.caps, rule.capability ? 1 : 0);
	room(o.nested, type == B_MESSAGE_TYPE ? 1 : 0);
	if (old < 0) {
		room(fields, 1);
	}
	o.bytes.insert(o.bytes.end(), it.data, it.data + it.size);
	o.bytes.resize(at + length);
	if (!fixed) {
		o.pairs.push_back({uint32_t(at), it.size});
	}
	if (rule.capability) {
		o.caps.push_back(std::move(cap));
	}
	if (type == B_MESSAGE_TYPE) {
		o.nested.push_back(std::move(nested));
	}
	f->count++;
	if (old < 0) {
		fields.push_back(std::move(fresh));
	}
	return B_OK;
}

status_t MessageData::replace(std::string_view name, uint32_t type, int32_t n, Item it,
                              Ref<Cap> cap, CapRange nested)
{
	const Field* found = nullptr;
	const status_t status = look(name, type, n, found);
	if (status != B_OK) {
		return status;
	}
	Field& f = fields[size_t(found - fields.data())];
	if (it.size > kMaxFlatSize || !item_ok(f.type, f.fixed(), it) ||
	    (f.fixed() && it.size != f.size)) {
		return B_BAD_VALUE;
	}
	own(f);
	Field::Own& o = *f.own;
	const auto i = size_t(n);
	const std::vector<std::byte> copy(it.data, it.data + it.size); // it may be one of the field's
	if (f.fixed()) {
		std::copy(copy.begin(), copy.end(), o.bytes.begin() + ptrdiff_t(i * f.size));
	} else {
		const FlatPair old = o.pairs[i];
		const size_t was = round8(old.size);
		const size_t now = round8(it.size);
		if (o.bytes.size() - was + now > kMaxFlatSize) {
			return B_BAD_VALUE;
		}
		const auto from = ptrdiff_t(old.offset);
		if (now > was) {
			o.bytes.insert(o.bytes.begin() + from, now - was, std::byte{0});
		} else {
			o.bytes.erase(o.bytes.begin() + from, o.bytes.begin() + from + ptrdiff_t(was - now));
		}
		std::fill_n(o.bytes.begin() + from, now, std::byte{0});
		std::copy(copy.begin(), copy.end(), o.bytes.begin() + from);
		o.pairs[i].size = it.size;
		for (size_t later = i + 1; later < o.pairs.size(); later++) {
			o.pairs[later].offset += uint32_t(now - was); // it may count down, modulo 2^32
		}
	}
	if (!o.caps.empty()) {
		o.caps[i] = std::move(cap);
	}
	if (!o.nested.empty()) {
		o.nested[i] = std::move(nested);
	}
	return B_OK;
}

status_t MessageData::remove(std::string_view name, int32_t n)
{
	const Field* found = nullptr;
	const status_t status = look(name, B_ANY_TYPE, n, found);
	if (status != B_OK) {
		return status;
	}
	if (found->count == 1) {
		return remove(name);
	}
	Field& f = fields[size_t(found - fields.data())];
	own(f);
	Field::Own& o = *f.own;
	const ptrdiff_t i = n;
	if (f.fixed()) {
		const auto from = o.bytes.begin() + i * ptrdiff_t(f.size);
		o.bytes.erase(from, from + ptrdiff_t(f.size));
	} else {
		const FlatPair old = o.pairs[size_t(n)];
		const auto gone = uint32_t(round8(old.size));
		const auto from = o.bytes.begin() + ptrdiff_t(old.offset);
		o.bytes.erase(from, from + ptrdiff_t(gone));
		o.pairs.erase(o.pairs.begin() + i);
		for (auto later = size_t(n); later < o.pairs.size(); later++) {
			o.pairs[later].offset -= gone;
		}
	}
	if (!o.caps.empty()) {
		o.caps.erase(o.caps.begin() + i);
	}
	if (!o.nested.empty()) {
		o.nested.erase(o.nested.begin() + i);
	}
	f.count--;
	return B_OK;
}

status_t MessageData::remove(std::string_view name)
{
	const int32_t i = find(name);
	if (i < 0) {
		return B_NAME_NOT_FOUND;
	}
	fields.erase(fields.begin() + i);
	index.clear();
	sorted = 0;
	return B_OK;
}

status_t MessageData::rename(std::string_view from, std::string_view to)
{
	if (to.data() == nullptr || to.size() > kMaxName || to.find('\0') != std::string_view::npos) {
		return B_BAD_VALUE;
	}
	const int32_t i = find(from);
	if (i < 0) {
		return B_NAME_NOT_FOUND;
	}
	if (from == to) {
		return B_OK;
	}
	if (find(to) >= 0) {
		return B_NAME_IN_USE;
	}
	Field& f = fields[size_t(i)];
	std::unique_ptr<char[]> name(new char[to.size() + 1]);
	std::memcpy(name.get(), to.data(), to.size());
	name[to.size()] = 0;
	f.hash = name_hash(to.data(), to.size());
	f.name_length = uint32_t(to.size());
	f.own_name = std::move(name);
	f.name = f.own_name.get();
	index.clear();
	sorted = 0;
	return B_OK;
}

// ---- The flat form ------------------------------------------------------------------------------

namespace {

// Takes the capabilities out of a flat message: every index says that there is none. What came
// from elsewhere is checked first, which its parent's check left to its reader.
status_t strip(std::byte* bytes, uint32_t depth)
{
	auto& h = at<FlatHeader>(bytes);
	h.cap_base = 0;
	if (h.cap_count == 0) {
		return B_OK;
	}
	if (depth > kMaxDepth) {
		return B_BAD_VALUE;
	}
	if (!check_flat({bytes, h.total_size}, h.cap_count, 0, [](Rule, bool ok) { return ok; })) {
		return B_NOT_A_MESSAGE;
	}
	h.cap_count = 0;
	auto* const fields = reinterpret_cast<const FlatField*>(bytes + h.fields_off);
	for (uint32_t i = 0; i < h.field_count; i++) {
		const FlatField& f = fields[i];
		const bool capability = (f.flags & kCapability) != 0;
		if (!capability && f.type != B_MESSAGE_TYPE) {
			continue;
		}
		for (uint32_t n = 0; n < f.count; n++) {
			std::byte* const it =
			    bytes + ((f.flags & kFixedSize) != 0
			                 ? f.data_off + n * (f.data_size / f.count)
			                 : reinterpret_cast<const FlatPair*>(bytes + f.data_off)[n].offset);
			if (capability) {
				at<uint32_t>(it) = kNoCap;
			} else if (const status_t status = strip(it, depth + 1); status != B_OK) {
				return status;
			}
		}
	}
	return B_OK;
}

uint64_t data_size(const MessageData& d, const Field& f)
{
	if (f.fixed()) {
		return uint64_t{f.count} * f.size;
	}
	if (f.own != nullptr) {
		return uint64_t{f.count} * sizeof(FlatPair) + f.own->bytes.size();
	}
	const Item last = d.item(f, f.count - 1);
	return uint64_t(last.data - f.flat) + round8(last.size);
}

} // namespace

status_t plan_flat(const MessageData* d, const DeliveryOut& out, bool send, FlatPlan& plan)
{
	uint64_t names = 0;
	uint64_t data = 0;
	uint64_t caps = 0;
	const size_t count = d == nullptr ? 0 : d->fields.size();
	for (size_t i = 0; i < count; i++) {
		const Field& f = d->fields[i];
		if (type_rule(f.type).kind == TypeRule::never) {
			return B_BAD_TYPE;
		}
		names += f.name_length + 1;
		data += round8(data_size(*d, f));
		for (uint32_t n = 0; send && n < f.count; n++) {
			if ((f.flags & kCapability) != 0) {
				caps += d->cap(f, n) ? 1 : 0;
			} else if (f.type == B_MESSAGE_TYPE) {
				caps += at<FlatHeader>(d->item(f, n).data).cap_count;
			} else {
				break;
			}
		}
	}
	caps += out.reply_to ? 1 : 0;
	const uint64_t size = sizeof(FlatHeader) + count * sizeof(FlatField) + round8(names) + data;
	if (count > kMaxFields || size > kMaxFlatSize || caps > kMaxCaps) {
		return B_BAD_VALUE;
	}
	plan = {.size = uint32_t(size), .caps = uint32_t(caps)};
	return B_OK;
}

status_t write_flat(const MessageData* d, uint32_t what, const DeliveryOut& out,
                    const FlatPlan& plan, std::byte* to, std::vector<Ref<Cap>>* caps)
{
	const auto count = uint32_t(d == nullptr ? 0 : d->fields.size());
	const size_t first = caps == nullptr ? 0 : caps->size();
	const auto have = [&] { return caps == nullptr ? 0 : uint32_t(caps->size() - first); };
	const auto names_off = uint32_t(sizeof(FlatHeader) + count * sizeof(FlatField));
	uint32_t name = names_off;
	for (uint32_t i = 0; i < count; i++) {
		const Field& f = d->fields[i];
		std::memcpy(to + name, f.name, size_t{f.name_length} + 1);
		name += f.name_length + 1;
	}
	const auto data_off = uint32_t(round8(name));
	std::memset(to + name, 0, data_off - name);

	uint32_t data = data_off;
	name = names_off;
	for (uint32_t i = 0; i < count; i++) {
		const Field& f = d->fields[i];
		const auto length = uint32_t(data_size(*d, f));
		at<FlatField>(to + sizeof(FlatHeader) + i * sizeof(FlatField)) = {
		    .type = f.type,
		    .flags = f.flags,
		    .name_off = name,
		    .name_len = f.name_length,
		    .count = f.count,
		    .data_off = data,
		    .data_size = length,
		    .name_hash = f.hash,
		};
		name += f.name_length + 1;
		uint32_t next = data;
		if (f.fixed()) {
			std::memcpy(to + data, d->item(f, 0).data, length);
			next += length;
		} else {
			next += uint32_t(f.count * sizeof(FlatPair));
		}
		const bool looks = !f.fixed() || (f.flags & kCapability) != 0;
		for (uint32_t n = 0; looks && n < f.count; n++) {
			const Item it = d->item(f, n);
			std::byte* place = to + data + size_t{n} * f.size;
			if (!f.fixed()) {
				at<FlatPair>(to + data + n * sizeof(FlatPair)) = {.offset = next, .size = it.size};
				place = to + next;
				std::memcpy(place, it.data, it.size);
				if (!KAOS_BE_FLAW_PADDING) {
					std::memset(place + it.size, 0, round8(it.size) - it.size);
				}
				next += uint32_t(round8(it.size));
			}
			if ((f.flags & kCapability) != 0) {
				Ref<Cap> cap = caps == nullptr ? Ref<Cap>() : d->cap(f, n);
				at<uint32_t>(place) = cap ? have() : kNoCap;
				if (cap) {
					caps->push_back(std::move(cap));
				}
			} else if (f.type == B_MESSAGE_TYPE) {
				auto& in = at<FlatHeader>(place);
				if (caps == nullptr) {
					if (const status_t status = strip(place, 1); status != B_OK) {
						return status;
					}
				} else {
					in.cap_base = uint16_t(have());
					const CapRange its = d->nested_caps(f, n);
					for (uint32_t c = 0; c < in.cap_count; c++) {
						caps->push_back(its.set->caps[size_t{its.first} + c]);
					}
				}
			}
		}
		data += uint32_t(round8(length));
		std::memset(to + next, 0, data - next);
	}
	if (out.reply_to && caps != nullptr) {
		caps->push_back(out.reply_to);
	}
	at<FlatHeader>(to) = {
	    .magic = kFlatMagic,
	    .version = kFlatVersion,
	    .header_size = sizeof(FlatHeader),
	    .total_size = plan.size,
	    .flags = out.flags,
	    .what = what,
	    .field_count = count,
	    .fields_off = sizeof(FlatHeader),
	    .names_off = KAOS_BE_FLAW_SWAPPED ? data_off : names_off,
	    .data_off = KAOS_BE_FLAW_SWAPPED ? names_off : data_off,
	    .data_size = data - data_off,
	    .cap_count = uint16_t(have()),
	    .specifier = uint16_t(d == nullptr ? 0 : d->specifier + 1),
	    .reply_id = out.reply_id,
	    .route = out.route,
	    .reserved0 = 0,
	    .cap_base = 0,
	    .reply_cap = uint16_t(out.reply_to && caps != nullptr ? have() : 0),
	    .reserved1 = 0,
	};
	return B_OK;
}

status_t read_flat(Ref<FlatBuffer> flat, uint32_t from, uint32_t size, CapRange caps,
                   uint32_t count, uint32_t cap_base, std::unique_ptr<MessageData>& data)
{
	const std::byte* const base = flat->data() + from;
	if (!check_flat({base, size}, count, cap_base,
	                [](Rule rule, bool ok) { return KAOS_BE_JUDGE(rule, ok); })) {
		return B_NOT_A_MESSAGE;
	}
	const auto& h = at<FlatHeader>(base);
	auto d = std::make_unique<MessageData>();
	d->base = base;
	d->flat = std::move(flat);
	d->caps = std::move(caps);
	d->specifier = int32_t(h.specifier) - 1;
	d->fields.reserve(h.field_count);
	d->index.reserve(h.field_count);
	for (uint32_t i = 0; i < h.field_count; i++) {
		const auto& f = at<FlatField>(base + sizeof(FlatHeader) + i * sizeof(FlatField));
		Field& to = d->fields.emplace_back();
		to.type = f.type;
		to.flags = f.flags;
		to.hash = f.name_hash;
		to.count = f.count;
		to.size = (f.flags & kFixedSize) != 0 ? f.data_size / f.count : 0;
		to.name_length = f.name_len;
		to.name = reinterpret_cast<const char*>(base + f.name_off);
		to.flat = base + f.data_off;
		d->index.push_back(i);
	}
	// All names are different: neighbours in the sorted list, which is the index at once.
	d->sort_index();
	for (uint32_t i = 1; i < h.field_count; i++) {
		const Field& a = d->fields[d->index[i - 1]];
		const Field& b = d->fields[d->index[i]];
		if (a.hash == b.hash && a.name_view() == b.name_view()) {
			return B_NOT_A_MESSAGE;
		}
	}
	data = std::move(d);
	return B_OK;
}

} // namespace BPrivate
