// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BMessage's calls over message_data.hpp. No exception leaves here (R-11.3).
#include "message_data.hpp"

#include <Message.h>
#include <StringList.h>
#include <algorithm>
#include <cstdio>

using namespace BPrivate;

MessageData*& MessageAccess::data(BMessage& message)
{
	return message.fData;
}
const MessageData* MessageAccess::data(const BMessage& message)
{
	return message.fData;
}
void MessageAccess::put(BMessage& message, uint32_t what, std::unique_ptr<MessageData> data)
{
	// What was delivered is the object, whatever is put into it.
	if (data == nullptr) {
		(void)message.MakeEmpty();
	} else {
		if (message.fData != nullptr && message.fData->delivery != nullptr) {
			data->delivery = std::move(message.fData->delivery);
		}
		delete std::exchange(message.fData, data.release());
	}
	message.what = what;
}

namespace {

constexpr int kDepth = 32; // kMaxDepth of §2

template <class F> status_t guarded(F&& f)
{
	try {
		return f();
	} catch (const std::bad_alloc&) {
		return B_NO_MEMORY;
	}
}

std::string_view view(const char* text)
{
	return text == nullptr ? std::string_view() : std::string_view(text);
}

status_t add(MessageData*& data, std::string_view name, uint32_t type, bool fixed, Item item,
             Ref<Cap> cap = {}, CapRange nested = {}, int32 expect = 1)
{
	return guarded([&] {
		if (data == nullptr) {
			data = new MessageData;
		}
		return data->add(name, type, fixed, item, std::move(cap), std::move(nested), expect);
	});
}
status_t replace(MessageData* data, std::string_view name, uint32_t type, int32 index, Item item,
                 Ref<Cap> cap = {}, CapRange nested = {})
{
	if (name.data() == nullptr) {
		return B_BAD_VALUE;
	}
	if (data == nullptr) {
		return B_NAME_NOT_FOUND;
	}
	return guarded(
	    [&] { return data->replace(name, type, index, item, std::move(cap), std::move(nested)); });
}
status_t look(const MessageData* data, std::string_view name, uint32_t type, int32 index,
              const Field*& field)
{
	if (name.data() == nullptr) {
		return B_BAD_VALUE;
	}
	if (data == nullptr) {
		return B_NAME_NOT_FOUND;
	}
	return guarded([&] { return data->look(name, type, index, field); });
}

template <class T> Item item_of(const T& value)
{
	return {reinterpret_cast<const std::byte*>(&value), sizeof value};
}
Item item_of(std::string_view text) // with its NUL
{
	return {reinterpret_cast<const std::byte*>(text.data()), uint32_t(text.size() + 1)};
}
bool too_long(std::string_view text)
{
	return text.size() >= kMaxFlatSize;
}

template <class T>
status_t find_value(const MessageData* data, std::string_view name, uint32_t type, int32 index,
                    T* value, T zero)
{
	const Field* field = nullptr;
	const status_t status = look(data, name, type, index, field);
	if (value == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	if (status != B_OK) {
		*value = zero;
		return status;
	}
	std::memcpy(static_cast<void*>(value), data->item(*field, uint32_t(index)).data, sizeof *value);
	return B_OK;
}

} // namespace

BMessage::BMessage() = default;
BMessage::BMessage(uint32 what_) : what(what_)
{
}
BMessage::BMessage(const BMessage& other)
{
	*this = other;
}
BMessage::BMessage(BMessage&& other) noexcept
    : what(std::exchange(other.what, 0)), fData(std::exchange(other.fData, nullptr))
{
}
BMessage::~BMessage()
{
	delete fData;
}
BMessage& BMessage::operator=(const BMessage& other)
{
	if (this != &other) {
		MessageData* copy = nullptr;
		(void)guarded([&] { // without memory it is empty: there is nobody to tell
			copy = other.fData == nullptr ? nullptr : new MessageData(*other.fData);
			return B_OK;
		});
		delete fData;
		fData = copy;
		what = other.what;
	}
	return *this;
}
BMessage& BMessage::operator=(BMessage&& other) noexcept
{
	if (this != &other) {
		delete fData;
		fData = std::exchange(other.fData, nullptr);
		what = std::exchange(other.what, 0);
	}
	return *this;
}

// ---- Which fields -------------------------------------------------------------------------------

status_t BMessage::GetInfo(type_code type, int32 index, char** name, type_code* type_found,
                           int32* count) const
{
	const std::size_t fields = fData == nullptr ? 0 : fData->fields.size();
	int32 seen = 0;
	for (std::size_t i = 0; i < fields && index >= 0; i++) {
		const Field& f = fData->fields[i];
		if (type != B_ANY_TYPE && f.type != type) {
			continue;
		}
		if (seen++ == index) {
			if (name != nullptr) {
				*name = const_cast<char*>(f.name);
			}
			if (type_found != nullptr) {
				*type_found = f.type;
			}
			if (count != nullptr) {
				*count = int32(f.count);
			}
			return B_OK;
		}
	}
	if (count != nullptr) {
		*count = 0;
	}
	return index >= 0 && seen == 0 && type != B_ANY_TYPE ? B_BAD_TYPE : B_BAD_INDEX;
}
status_t BMessage::GetInfo(const char* name, type_code* type, int32* count, bool* fixed_size) const
{
	const Field* field = nullptr;
	const status_t status = look(fData, view(name), B_ANY_TYPE, 0, field);
	if (count != nullptr) {
		*count = status == B_OK ? int32(field->count) : 0;
	}
	if (status == B_OK && type != nullptr) {
		*type = field->type;
	}
	if (status == B_OK && fixed_size != nullptr) {
		*fixed_size = field->fixed();
	}
	return status;
}
status_t BMessage::GetInfo(const char* name, type_code* type, int32* count) const
{
	return GetInfo(name, type, count, nullptr);
}
status_t BMessage::GetInfo(const char* name, type_code* type, bool* fixed_size) const
{
	return GetInfo(name, type, nullptr, fixed_size);
}
int32 BMessage::CountNames(type_code type) const
{
	if (fData == nullptr) {
		return 0;
	}
	return int32(std::count_if(fData->fields.begin(), fData->fields.end(), [&](const Field& f) {
		return type == B_ANY_TYPE || f.type == type;
	}));
}
bool BMessage::IsEmpty() const
{
	return fData == nullptr || fData->fields.empty();
}
bool BMessage::IsSystem() const
{
	return (what >> 24) == '_';
}

status_t BMessage::Rename(const char* from, const char* to)
{
	if (from == nullptr || to == nullptr) {
		return B_BAD_VALUE;
	}
	return fData == nullptr ? B_NAME_NOT_FOUND
	                        : guarded([&] { return fData->rename(view(from), view(to)); });
}
status_t BMessage::RemoveData(const char* name, int32 index)
{
	if (name == nullptr) {
		return B_BAD_VALUE;
	}
	return fData == nullptr ? B_NAME_NOT_FOUND
	                        : guarded([&] { return fData->remove(view(name), index); });
}
status_t BMessage::RemoveName(const char* name)
{
	if (name == nullptr) {
		return B_BAD_VALUE;
	}
	return fData == nullptr ? B_NAME_NOT_FOUND : guarded([&] { return fData->remove(view(name)); });
}
status_t BMessage::MakeEmpty()
{
	if (fData != nullptr && fData->delivery != nullptr) {
		fData->make_empty();
	} else {
		delete std::exchange(fData, nullptr);
	}
	return B_OK;
}
status_t BMessage::Append(const BMessage& message)
{
	if (message.fData == nullptr) {
		return B_OK;
	}
	// Into a copy: all of it, or none.
	return guarded([&] {
		const auto from = std::make_unique<MessageData>(*message.fData);
		auto to = fData == nullptr ? std::make_unique<MessageData>()
		                           : std::make_unique<MessageData>(*fData);
		for (const Field& f : from->fields) {
			for (uint32_t n = 0; n < f.count; n++) {
				const status_t status =
				    to->add(f.name_view(), f.type, f.fixed(), from->item(f, n),
					        (f.flags & kCapability) != 0 ? from->cap(f, n) : Ref<Cap>(),
					        f.type == B_MESSAGE_TYPE ? from->nested_caps(f, n) : CapRange(),
					        int32(f.count));
				if (status != B_OK) {
					return status;
				}
			}
		}
		if (fData != nullptr) {
			to->delivery = std::move(fData->delivery);
			to->next = fData->next;
		}
		delete std::exchange(fData, to.release());
		return B_OK;
	});
}

// ---- The flat form ------------------------------------------------------------------------------

ssize_t BMessage::FlattenedSize() const
{
	FlatPlan plan;
	const status_t status = plan_flat(fData, {}, false, plan);
	return status == B_OK ? ssize_t(plan.size) : status;
}
status_t BMessage::Flatten(char* buffer, ssize_t size) const
{
	FlatPlan plan;
	status_t status = plan_flat(fData, {}, false, plan);
	if (status != B_OK) {
		return status;
	}
	if (buffer == nullptr || size < ssize_t(plan.size)) {
		return buffer == nullptr ? B_BAD_VALUE : B_NO_MEMORY; // as BeOS
	}
	return guarded([&] {
		auto* const to = reinterpret_cast<std::byte*>(buffer);
		if (reinterpret_cast<uintptr_t>(to) % 8 == 0) {
			return write_flat(fData, what, {}, plan, to, nullptr);
		}
		const auto bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(plan.size));
		status = write_flat(fData, what, {}, plan, bytes->data(), nullptr);
		if (status == B_OK) {
			std::memcpy(to, bytes->data(), plan.size);
		}
		return status;
	});
}
status_t BMessage::Flatten(BDataIO* stream, ssize_t* size) const
{
	if (stream == nullptr) {
		return B_BAD_VALUE;
	}
	return guarded([&] {
		FlatPlan plan;
		status_t status = plan_flat(fData, {}, false, plan);
		if (status != B_OK) {
			return status;
		}
		const auto bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(plan.size));
		status = write_flat(fData, what, {}, plan, bytes->data(), nullptr);
		if (status == B_OK) {
			status = stream->WriteExactly(bytes->data(), plan.size);
		}
		if (status == B_OK && size != nullptr) {
			*size = ssize_t(plan.size);
		}
		return status;
	});
}

namespace {

// What a file says about a delivery is not true: nobody sent it.
void forget_delivery(FlatBuffer& bytes)
{
	auto& h = *reinterpret_cast<FlatHeader*>(bytes.data());
	h.flags &= ~kFlatFlags;
	h.reply_id = 0;
	h.route = 0;
}

} // namespace

status_t BMessage::Unflatten(const void* bytes, size_t size)
{
	MakeEmpty();
	what = 0;
	if (bytes == nullptr) {
		return B_BAD_VALUE;
	}
	if (size < sizeof(FlatHeader)) {
		return B_NOT_A_MESSAGE;
	}
	FlatHeader h{};
	std::memcpy(&h, bytes, sizeof h);
	// As in BeOS the buffer may be longer than the message.
	if (h.magic != kFlatMagic || h.total_size < sizeof h || h.total_size > kMaxFlatSize ||
	    h.total_size > size) {
		return B_NOT_A_MESSAGE;
	}
	return guarded([&] {
		auto flat = Ref<FlatBuffer>::adopt(new FlatBuffer(h.total_size));
		std::memcpy(flat->data(), bytes, h.total_size);
		forget_delivery(*flat);
		std::unique_ptr<MessageData> data;
		const status_t status = read_flat(std::move(flat), {}, 0, data);
		if (status == B_OK) {
			MessageAccess::put(*this, h.what, std::move(data));
		}
		return status;
	});
}
status_t BMessage::Unflatten(BDataIO* stream)
{
	MakeEmpty();
	what = 0;
	if (stream == nullptr) {
		return B_BAD_VALUE;
	}
	return guarded([&] {
		FlatHeader h{};
		status_t status = stream->ReadExactly(&h, sizeof h);
		if (status != B_OK) {
			return status == B_PARTIAL_READ ? B_NOT_A_MESSAGE : status;
		}
		if (h.magic != kFlatMagic || h.version != kFlatVersion || h.total_size < sizeof h ||
		    h.total_size > kMaxFlatSize || h.total_size % 8 != 0) {
			return status_t(B_NOT_A_MESSAGE);
		}
		// Piece by piece: a damaged size must not cost 64 MiB.
		std::vector<std::byte> read(sizeof h);
		std::memcpy(read.data(), &h, sizeof h);
		while (read.size() < h.total_size) {
			const size_t at = read.size();
			const size_t n = std::min<size_t>(h.total_size - at, 64 << 10);
			read.resize(at + n);
			status = stream->ReadExactly(read.data() + at, n);
			if (status != B_OK) {
				return status == B_PARTIAL_READ ? B_NOT_A_MESSAGE : status;
			}
		}
		return Unflatten(read.data(), read.size());
	});
}

// ---- Data of any type ---------------------------------------------------------------------------

namespace {

// Of the types that these calls are for. A message's bytes are looked at before they are believed.
status_t check_data(uint32_t type, const void* data, ssize_t size)
{
	if (data == nullptr || size <= 0 || size > ssize_t(kMaxFlatSize)) {
		return B_BAD_VALUE;
	}
	if (type_rule(type).capability) {
		return B_BAD_TYPE;
	}
	if (type != B_MESSAGE_TYPE) {
		return B_OK;
	}
	BMessage in;
	const status_t status = in.Unflatten(data, size_t(size));
	if (status != B_OK) {
		return status == B_NO_MEMORY ? status : B_BAD_VALUE;
	}
	FlatHeader h{};
	std::memcpy(&h, data, sizeof h);
	return h.total_size == size && (h.flags | h.reply_id | h.route) == 0 ? B_OK : B_BAD_VALUE;
}

} // namespace

status_t BMessage::AddData(const char* name, type_code type, const void* data, ssize_t size,
                           bool is_fixed_size, int32 count)
{
	const status_t status = check_data(type, data, size);
	return status != B_OK
	           ? status
			   : add(fData, view(name), type, is_fixed_size,
			         {static_cast<const std::byte*>(data), uint32_t(size)}, {}, {}, count);
}
status_t BMessage::FindData(const char* name, type_code type, int32 index, const void** data,
                            ssize_t* size) const
{
	const Field* field = nullptr;
	status_t status = look(fData, view(name), type, index, field);
	if (status == B_OK && (field->flags & kCapability) != 0) {
		status = B_BAD_TYPE;
	}
	const Item item = status == B_OK ? fData->item(*field, uint32_t(index)) : Item();
	if (data != nullptr) {
		*data = item.data;
	}
	if (size != nullptr) {
		*size = ssize_t(item.size);
	}
	return status;
}
status_t BMessage::FindData(const char* name, type_code type, const void** data,
                            ssize_t* size) const
{
	return FindData(name, type, 0, data, size);
}
status_t BMessage::ReplaceData(const char* name, type_code type, int32 index, const void* data,
                               ssize_t size)
{
	const status_t status = check_data(type, data, size);
	return status != B_OK ? status
	                      : replace(fData, view(name), type, index,
	                                {static_cast<const std::byte*>(data), uint32_t(size)});
}
status_t BMessage::ReplaceData(const char* name, type_code type, const void* data, ssize_t size)
{
	return ReplaceData(name, type, 0, data, size);
}
bool BMessage::HasData(const char* name, type_code type, int32 index) const
{
	const Field* field = nullptr;
	return look(fData, view(name), type, index, field) == B_OK;
}

// ---- Values -------------------------------------------------------------------------------------

#define VALUE(N, T, code, zero)                                                                    \
	status_t BMessage::Add##N(const char* name, T value)                                           \
	{                                                                                              \
		return add(fData, view(name), code, true, item_of(value));                                 \
	}                                                                                              \
	status_t BMessage::Add##N(std::string_view name, T value)                                      \
	{                                                                                              \
		return add(fData, name, code, true, item_of(value));                                       \
	}                                                                                              \
	status_t BMessage::Find##N(const char* name, T* value) const                                   \
	{                                                                                              \
		return find_value<T>(fData, view(name), code, 0, value, zero);                             \
	}                                                                                              \
	status_t BMessage::Find##N(const char* name, int32 index, T* value) const                      \
	{                                                                                              \
		return find_value<T>(fData, view(name), code, index, value, zero);                         \
	}                                                                                              \
	status_t BMessage::Find##N(std::string_view name, T* value) const                              \
	{                                                                                              \
		return find_value<T>(fData, name, code, 0, value, zero);                                   \
	}                                                                                              \
	status_t BMessage::Replace##N(const char* name, T value)                                       \
	{                                                                                              \
		return replace(fData, view(name), code, 0, item_of(value));                                \
	}                                                                                              \
	status_t BMessage::Replace##N(const char* name, int32 index, T value)                          \
	{                                                                                              \
		return replace(fData, view(name), code, index, item_of(value));                            \
	}                                                                                              \
	bool BMessage::Has##N(const char* name, int32 index) const                                     \
	{                                                                                              \
		return HasData(name, code, index);                                                         \
	}                                                                                              \
	T BMessage::Get##N(const char* name, T otherwise) const                                        \
	{                                                                                              \
		return Get##N(name, 0, otherwise);                                                         \
	}                                                                                              \
	T BMessage::Get##N(const char* name, int32 index, T otherwise) const                           \
	{                                                                                              \
		T value = otherwise;                                                                       \
		return find_value<T>(fData, view(name), code, index, &value, otherwise) == B_OK            \
		           ? value                                                                         \
				   : otherwise;                                                                    \
	}                                                                                              \
	status_t BMessage::Set##N(const char* name, T value)                                           \
	{                                                                                              \
		return set(*this, fData, name, code, item_of(value));                                      \
	}

namespace {

// Makes it the only item of its field, whatever was there.
status_t set(BMessage& message, MessageData*& data, const char* name, uint32_t code, Item item)
{
	int32 count = 0;
	type_code type = 0;
	if (message.GetInfo(name, &type, &count) == B_OK && type == code && count == 1) {
		return replace(data, view(name), code, 0, item);
	}
	const std::vector<std::byte> copy(item.data, item.data + item.size);
	(void)message.RemoveName(name);
	return add(data, view(name), code, true, {copy.data(), item.size});
}

} // namespace

VALUE(Bool, bool, B_BOOL_TYPE, false)
VALUE(Int8, int8, B_INT8_TYPE, 0)
VALUE(UInt8, uint8, B_UINT8_TYPE, 0)
VALUE(Int16, int16, B_INT16_TYPE, 0)
VALUE(UInt16, uint16, B_UINT16_TYPE, 0)
VALUE(Int32, int32, B_INT32_TYPE, 0)
VALUE(UInt32, uint32, B_UINT32_TYPE, 0)
VALUE(Int64, int64, B_INT64_TYPE, 0)
VALUE(UInt64, uint64, B_UINT64_TYPE, 0)
VALUE(Float, float, B_FLOAT_TYPE, 0)
VALUE(Double, double, B_DOUBLE_TYPE, 0)
VALUE(Point, BPoint, B_POINT_TYPE, BPoint())
VALUE(Rect, BRect, B_RECT_TYPE, BRect())
VALUE(Size, BSize, B_SIZE_TYPE, BSize())
VALUE(Alignment, BAlignment, B_ALIGNMENT_TYPE, BAlignment())
VALUE(Color, rgb_color, B_RGB_COLOR_TYPE, rgb_color())

// ---- Strings ------------------------------------------------------------------------------------

status_t BMessage::AddString(const char* name, const char* string)
{
	return string == nullptr || too_long(string)
	           ? B_BAD_VALUE
			   : add(fData, view(name), B_STRING_TYPE, false, item_of(std::string_view(string)));
}
status_t BMessage::AddString(const char* name, const BString& string)
{
	return AddString(name, string.String());
}
status_t BMessage::AddString(std::string_view name, std::string_view string)
{
	if (string.data() == nullptr || too_long(string) ||
	    string.find('\0') != std::string_view::npos) {
		return B_BAD_VALUE;
	}
	// It has no NUL behind it that could be copied too.
	return guarded([&] {
		std::vector<char> text(string.size() + 1);
		std::copy(string.begin(), string.end(), text.begin());
		return add(fData, name, B_STRING_TYPE, false,
		           item_of(std::string_view(text.data(), string.size())));
	});
}
status_t BMessage::AddStrings(const char* name, const BStringList& strings)
{
	int32 before = 0;
	type_code type = 0;
	(void)GetInfo(name, &type, &before);
	for (int32 i = 0, count = strings.CountStrings(); i < count; i++) {
		const BString string = strings.StringAt(i);
		const status_t status = AddString(view(name), std::string_view(string));
		if (status != B_OK) {
			for (; i > 0; i--) {
				(void)RemoveData(name, before + i - 1);
			}
			return status;
		}
	}
	return B_OK;
}
status_t BMessage::FindStrings(const char* name, BStringList* strings) const
{
	if (strings == nullptr) {
		return B_BAD_VALUE;
	}
	strings->MakeEmpty();
	const char* text = nullptr;
	status_t status = FindString(name, 0, &text);
	BStringList found;
	for (int32 i = 0; status == B_OK; status = FindString(name, ++i, &text)) {
		const BString string(text);
		if ((string.IsEmpty() && *text != 0) || !found.Add(string)) {
			return B_NO_MEMORY;
		}
	}
	if (status == B_BAD_INDEX) { // behind the last one
		*strings = std::move(found);
		return B_OK;
	}
	return status;
}
status_t BMessage::FindString(const char* name, int32 index, const char** string) const
{
	const void* data = nullptr;
	const status_t status = FindData(name, B_STRING_TYPE, index, &data, nullptr);
	if (string == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	*string = status == B_OK ? static_cast<const char*>(data) : "";
	return status;
}
status_t BMessage::FindString(const char* name, const char** string) const
{
	return FindString(name, 0, string);
}
status_t BMessage::FindString(const char* name, int32 index, BString* string) const
{
	const char* text = "";
	const status_t status = FindString(name, index, &text);
	if (string == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	string->SetTo(text);
	return status == B_OK && *text != 0 && string->IsEmpty() ? B_NO_MEMORY : status;
}
status_t BMessage::FindString(const char* name, BString* string) const
{
	return FindString(name, 0, string);
}
status_t BMessage::FindString(std::string_view name, std::string_view* string) const
{
	const Field* field = nullptr;
	const status_t status = look(fData, name, B_STRING_TYPE, 0, field);
	if (string == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	*string = "";
	if (status == B_OK) {
		const Item item = fData->item(*field, 0);
		*string = {reinterpret_cast<const char*>(item.data), item.size - 1};
	}
	return status;
}
status_t BMessage::ReplaceString(const char* name, int32 index, const char* string)
{
	return string == nullptr || too_long(string) ? B_BAD_VALUE
	                                             : replace(fData, view(name), B_STRING_TYPE, index,
	                                                       item_of(std::string_view(string)));
}
status_t BMessage::ReplaceString(const char* name, const char* string)
{
	return ReplaceString(name, 0, string);
}
status_t BMessage::ReplaceString(const char* name, const BString& string)
{
	return ReplaceString(name, 0, string.String());
}
status_t BMessage::ReplaceString(const char* name, int32 index, const BString& string)
{
	return ReplaceString(name, index, string.String());
}
bool BMessage::HasString(const char* name, int32 index) const
{
	return HasData(name, B_STRING_TYPE, index);
}
const char* BMessage::GetString(const char* name, int32 index, const char* otherwise) const
{
	const char* text = nullptr;
	return FindString(name, index, &text) == B_OK ? text : otherwise;
}
const char* BMessage::GetString(const char* name, const char* otherwise) const
{
	return GetString(name, 0, otherwise);
}
status_t BMessage::SetString(const char* name, const char* string)
{
	if (string == nullptr || too_long(string)) {
		return B_BAD_VALUE;
	}
	return guarded(
	    [&] { return set(*this, fData, name, B_STRING_TYPE, item_of(std::string_view(string))); });
}
status_t BMessage::SetString(const char* name, const BString& string)
{
	return SetString(name, string.String());
}

// ---- Messages -----------------------------------------------------------------------------------

namespace {

template <class F> status_t with_flat(const BMessage* message, F&& f)
{
	if (message == nullptr) {
		return B_BAD_VALUE;
	}
	return guarded([&] {
		const MessageData* const data = MessageAccess::data(*message);
		FlatPlan plan;
		status_t status = plan_flat(data, {}, true, plan);
		if (status != B_OK) {
			return status;
		}
		const auto bytes = Ref<FlatBuffer>::adopt(new FlatBuffer(plan.size));
		const auto caps = Ref<CapSet>::adopt(new CapSet);
		status = write_flat(data, message->what, {}, plan, bytes->data(), &caps->caps);
		return status != B_OK ? status : f(Item{bytes->data(), plan.size}, CapRange{caps, 0});
	});
}

} // namespace

status_t BMessage::AddMessage(const char* name, const BMessage* message)
{
	return with_flat(message, [&](Item item, CapRange caps) {
		return add(fData, view(name), B_MESSAGE_TYPE, false, item, {}, std::move(caps));
	});
}
status_t BMessage::ReplaceMessage(const char* name, int32 index, const BMessage* message)
{
	return with_flat(message, [&](Item item, CapRange caps) {
		return replace(fData, view(name), B_MESSAGE_TYPE, index, item, {}, std::move(caps));
	});
}
status_t BMessage::ReplaceMessage(const char* name, const BMessage* message)
{
	return ReplaceMessage(name, 0, message);
}
status_t BMessage::FindMessage(const char* name, int32 index, BMessage* message) const
{
	const Field* field = nullptr;
	status_t status = look(fData, view(name), B_MESSAGE_TYPE, index, field);
	if (message == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	std::unique_ptr<MessageData> data;
	uint32 its_what = 0;
	if (status == B_OK) {
		status = guarded([&] {
			const Item item = fData->item(*field, uint32_t(index));
			const auto& h = *reinterpret_cast<const FlatHeader*>(item.data);
			its_what = h.what;
			Ref<FlatBuffer> flat = fData->flat;
			uint32_t at = 0;
			if (field->own != nullptr) { // the field can change: its reader gets a copy
				flat = Ref<FlatBuffer>::adopt(new FlatBuffer(item.size));
				std::memcpy(flat->data(), item.data, item.size);
			} else {
				at = uint32_t(item.data - flat->data());
			}
			return read_flat(std::move(flat), at, item.size,
			                 fData->nested_caps(*field, uint32_t(index)), h.cap_count, h.cap_base,
			                 data);
		});
	}
	// Last: `message` may be this one.
	MessageAccess::put(*message, status == B_OK ? its_what : 0, std::move(data));
	return status;
}
status_t BMessage::FindMessage(const char* name, BMessage* message) const
{
	return FindMessage(name, 0, message);
}
bool BMessage::HasMessage(const char* name, int32 index) const
{
	return HasData(name, B_MESSAGE_TYPE, index);
}

// ---- Objects that flatten themselves ------------------------------------------------------------

namespace {

template <class F> status_t with_bytes(const BFlattenable* object, F&& f)
{
	const ssize_t size = object == nullptr ? 0 : object->FlattenedSize();
	if (size <= 0) {
		return size == 0 ? B_BAD_VALUE : status_t(size);
	}
	return guarded([&] {
		std::vector<uint64_t> bytes((size_t(size) + 7) / 8);
		const status_t status = object->Flatten(bytes.data(), size);
		return status != B_OK ? status : f(bytes.data(), size);
	});
}

} // namespace

status_t BMessage::AddFlat(const char* name, const BFlattenable* object, int32 count)
{
	return with_bytes(object, [&](const void* bytes, ssize_t size) {
		return AddData(name, object->TypeCode(), bytes, size, object->IsFixedSize(), count);
	});
}
status_t BMessage::ReplaceFlat(const char* name, int32 index, const BFlattenable* object)
{
	return with_bytes(object, [&](const void* bytes, ssize_t size) {
		return ReplaceData(name, object->TypeCode(), index, bytes, size);
	});
}
status_t BMessage::ReplaceFlat(const char* name, const BFlattenable* object)
{
	return ReplaceFlat(name, 0, object);
}
status_t BMessage::FindFlat(const char* name, int32 index, BFlattenable* object) const
{
	if (object == nullptr) {
		return B_BAD_VALUE;
	}
	const void* bytes = nullptr;
	ssize_t size = 0;
	const status_t status = FindData(name, B_ANY_TYPE, index, &bytes, &size);
	if (status != B_OK) {
		return status;
	}
	type_code type = 0;
	(void)GetInfo(name, &type);
	return object->AllowsTypeCode(type) ? object->Unflatten(type, bytes, size) : B_BAD_TYPE;
}
status_t BMessage::FindFlat(const char* name, BFlattenable* object) const
{
	return FindFlat(name, 0, object);
}
bool BMessage::HasFlat(const char* name, int32 index, const BFlattenable* object) const
{
	return object != nullptr && HasData(name, object->TypeCode(), index);
}
bool BMessage::HasFlat(const char* name, const BFlattenable* object) const
{
	return HasFlat(name, 0, object);
}

// ---- Pointers, refs, handles --------------------------------------------------------------------

status_t BMessage::AddPointer(const char* name, const void* pointer)
{
	return add(fData, view(name), B_POINTER_TYPE, true, item_of(pointer));
}
status_t BMessage::FindPointer(const char* name, int32 index, void** pointer) const
{
	return find_value<void*>(fData, view(name), B_POINTER_TYPE, index, pointer, nullptr);
}
status_t BMessage::FindPointer(const char* name, void** pointer) const
{
	return FindPointer(name, 0, pointer);
}
status_t BMessage::ReplacePointer(const char* name, int32 index, const void* pointer)
{
	return replace(fData, view(name), B_POINTER_TYPE, index, item_of(pointer));
}
status_t BMessage::ReplacePointer(const char* name, const void* pointer)
{
	return ReplacePointer(name, 0, pointer);
}
bool BMessage::HasPointer(const char* name, int32 index) const
{
	return HasData(name, B_POINTER_TYPE, index);
}
void* BMessage::GetPointer(const char* name, const void* otherwise) const
{
	void* pointer = nullptr;
	return FindPointer(name, &pointer) == B_OK ? pointer : const_cast<void*>(otherwise);
}

namespace {

template <class F> status_t with_ref(const entry_ref* ref, F&& f)
{
	if (ref == nullptr) {
		return B_BAD_VALUE;
	}
	return guarded([&] {
		const std::string_view name = ref->name == nullptr ? std::string_view("") : ref->name;
		if (too_long(name)) {
			return status_t(B_BAD_VALUE);
		}
		std::vector<uint64_t> words((sizeof(FlatRef) + name.size() + 8) / 8);
		auto* const bytes = reinterpret_cast<std::byte*>(words.data());
		*reinterpret_cast<FlatRef*>(bytes) = {
		    .cap = kNoCap, .device = int32_t(ref->device), .directory = int64_t(ref->directory)};
		std::memcpy(bytes + sizeof(FlatRef), name.data(), name.size());
		return f(Item{bytes, uint32_t(sizeof(FlatRef) + name.size() + 1)},
		         Ref<Cap>::share(ref->cap));
	});
}
FlatNodeRef flat_of(const node_ref& ref)
{
	return {.cap = kNoCap, .device = int32_t(ref.device), .node = int64_t(ref.node)};
}

} // namespace

status_t BMessage::AddRef(const char* name, const entry_ref* ref)
{
	return with_ref(ref, [&](Item item, Ref<Cap> cap) {
		return add(fData, view(name), B_REF_TYPE, false, item, std::move(cap));
	});
}
status_t BMessage::ReplaceRef(const char* name, int32 index, const entry_ref* ref)
{
	return with_ref(ref, [&](Item item, Ref<Cap> cap) {
		return replace(fData, view(name), B_REF_TYPE, index, item, std::move(cap));
	});
}
status_t BMessage::ReplaceRef(const char* name, const entry_ref* ref)
{
	return ReplaceRef(name, 0, ref);
}
status_t BMessage::FindRef(const char* name, int32 index, entry_ref* ref) const
{
	const Field* field = nullptr;
	const status_t status = look(fData, view(name), B_REF_TYPE, index, field);
	if (ref == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	entry_ref found;
	if (status == B_OK) {
		const Item item = fData->item(*field, uint32_t(index));
		const auto& flat = *reinterpret_cast<const FlatRef*>(item.data);
		found.device = dev_t(flat.device);
		found.directory = ino_t(flat.directory);
		const auto* const text = reinterpret_cast<const char*>(item.data + sizeof flat);
		if (*text != 0 && found.set_name(text) != B_OK) {
			return B_NO_MEMORY;
		}
		found.cap = fData->cap(*field, uint32_t(index)).leave();
	}
	*ref = std::move(found);
	return status;
}
status_t BMessage::FindRef(const char* name, entry_ref* ref) const
{
	return FindRef(name, 0, ref);
}
bool BMessage::HasRef(const char* name, int32 index) const
{
	return HasData(name, B_REF_TYPE, index);
}
status_t BMessage::AddNodeRef(const char* name, const node_ref* ref)
{
	return ref == nullptr ? B_BAD_VALUE
	                      : add(fData, view(name), B_NODE_REF_TYPE, true, item_of(flat_of(*ref)),
	                            Ref<Cap>::share(ref->cap));
}
status_t BMessage::ReplaceNodeRef(const char* name, int32 index, const node_ref* ref)
{
	return ref == nullptr ? B_BAD_VALUE
	                      : replace(fData, view(name), B_NODE_REF_TYPE, index,
	                                item_of(flat_of(*ref)), Ref<Cap>::share(ref->cap));
}
status_t BMessage::ReplaceNodeRef(const char* name, const node_ref* ref)
{
	return ReplaceNodeRef(name, 0, ref);
}
status_t BMessage::FindNodeRef(const char* name, int32 index, node_ref* ref) const
{
	const Field* field = nullptr;
	const status_t status = look(fData, view(name), B_NODE_REF_TYPE, index, field);
	if (ref == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	node_ref found;
	if (status == B_OK) {
		const auto& flat =
		    *reinterpret_cast<const FlatNodeRef*>(fData->item(*field, uint32_t(index)).data);
		found.device = dev_t(flat.device);
		found.node = ino_t(flat.node);
		found.cap = fData->cap(*field, uint32_t(index)).leave();
	}
	*ref = found;
	return status;
}
status_t BMessage::FindNodeRef(const char* name, node_ref* ref) const
{
	return FindNodeRef(name, 0, ref);
}
bool BMessage::HasNodeRef(const char* name, int32 index) const
{
	return HasData(name, B_NODE_REF_TYPE, index);
}

status_t BMessage::AddHandle(const char* name, uint64 handle)
{
	kaos_handle_t copy = 0;
	const status_t status = copy_handle(handle, copy);
	if (status != B_OK) {
		return status;
	}
	auto* const shared = new (std::nothrow) SharedHandle(copy);
	if (shared == nullptr) {
		close_handle(copy);
		return B_NO_MEMORY;
	}
	return add(fData, view(name), B_HANDLE_TYPE, true, item_of(kNoCap), Ref<Cap>::adopt(shared));
}
status_t BMessage::FindHandle(const char* name, int32 index, uint64* handle) const
{
	const Field* field = nullptr;
	const status_t status = look(fData, view(name), B_HANDLE_TYPE, index, field);
	if (handle == nullptr) {
		return status == B_OK ? B_BAD_VALUE : status;
	}
	*handle = 0;
	if (status == B_OK) {
		const Ref<Cap> cap = fData->cap(*field, uint32_t(index));
		*handle = cap ? cap->handle() : 0;
		return *handle == 0 ? B_BAD_VALUE : B_OK; // it was read from a file, or taken
	}
	return status;
}
status_t BMessage::FindHandle(const char* name, uint64* handle) const
{
	return FindHandle(name, 0, handle);
}
status_t BMessage::TakeHandle(const char* name, int32 index, uint64* handle)
{
	const status_t status = FindHandle(name, index, handle);
	if (status != B_OK) {
		return status;
	}
	*handle = 0;
	return guarded([&] {
		// Out of the field first; then nobody but the received set may have it.
		Field& f = fData->fields[size_t(fData->find(view(name)))];
		const auto n = uint32_t(index);
		Ref<Cap> cap = fData->cap(f, n);
		if (f.own == nullptr) {
			if (!fData->caps.set->alone()) {
				return status_t(B_BUSY);
			}
			const auto i = *reinterpret_cast<const uint32_t*>(fData->item(f, n).data);
			fData->caps.set->caps[size_t{fData->caps.first} + i] = {};
		} else {
			f.own->caps[n] = {};
		}
		if (!cap->alone()) { // put it back
			if (f.own == nullptr) {
				const auto i = *reinterpret_cast<const uint32_t*>(fData->item(f, n).data);
				fData->caps.set->caps[size_t{fData->caps.first} + i] = std::move(cap);
			} else {
				f.own->caps[n] = std::move(cap);
			}
			return status_t(B_BUSY);
		}
#ifdef KAOS_BE_FLAW_TAKE
		*handle = cap->handle();
#else
		*handle = static_cast<SharedHandle*>(cap.get())->take();
#endif
		return status_t(B_OK);
	});
}
status_t BMessage::TakeHandle(const char* name, uint64* handle)
{
	return TakeHandle(name, 0, handle);
}
bool BMessage::HasHandle(const char* name, int32 index) const
{
	return HasData(name, B_HANDLE_TYPE, index);
}

// ---- Comparing and printing ---------------------------------------------------------------------

namespace {

// The message that item `n` is; false: its bytes are not right.
bool nested(const MessageData& d, const Field& f, uint32_t n, BMessage& to)
{
	const auto& h = *reinterpret_cast<const FlatHeader*>(d.item(f, n).data);
	auto flat = Ref<FlatBuffer>::adopt(new FlatBuffer(h.total_size));
	std::memcpy(flat->data(), &h, h.total_size);
	std::unique_ptr<MessageData> data;
	const status_t status = read_flat(std::move(flat), 0, h.total_size, d.nested_caps(f, n),
	                                  h.cap_count, h.cap_base, data);
	MessageAccess::put(to, h.what, std::move(data));
	return status == B_OK;
}

bool same(const BMessage& a, const BMessage& b, bool any_order, bool deep, int depth);

bool same_item(const MessageData& a, const Field& f, const MessageData& b, const Field& g,
               uint32_t n, bool any_order, bool deep, int depth)
{
	const Item x = a.item(f, n);
	const Item y = b.item(g, n);
	const bool capability = (f.flags & kCapability) != 0;
	if (capability && a.cap(f, n).get() != b.cap(g, n).get()) {
		return false;
	}
	if (f.type == B_MESSAGE_TYPE && deep) {
		BMessage in[2];
		return nested(a, f, n, in[0]) && nested(b, g, n, in[1]) &&
		       same(in[0], in[1], any_order, deep, depth + 1);
	}
	if (x.size != y.size) {
		return false;
	}
	// Where an item says which capability is its own, two messages may count differently.
	uint32_t from = capability ? uint32_t(sizeof(uint32_t)) : 0;
	if (f.type == B_MESSAGE_TYPE) {
		constexpr uint32_t kBase = offsetof(FlatHeader, cap_base);
		if (std::memcmp(x.data, y.data, kBase) != 0) {
			return false;
		}
		from = kBase + sizeof(uint16_t);
		const CapRange p = a.nested_caps(f, n);
		const CapRange q = b.nested_caps(g, n);
		const uint32_t count = reinterpret_cast<const FlatHeader*>(x.data)->cap_count;
		for (uint32_t i = 0; i < count; i++) {
			if (p.set->caps[size_t{p.first} + i].get() != q.set->caps[size_t{q.first} + i].get()) {
				return false;
			}
		}
	}
	return std::memcmp(x.data + from, y.data + from, x.size - from) == 0;
}

bool same(const BMessage& a, const BMessage& b, bool any_order, bool deep, int depth)
{
	if (a.what != b.what || a.CountNames(B_ANY_TYPE) != b.CountNames(B_ANY_TYPE) ||
	    depth > kDepth) {
		return false;
	}
	if (a.IsEmpty()) {
		return true;
	}
	const MessageData& p = *MessageAccess::data(a);
	const MessageData& q = *MessageAccess::data(b);
	for (std::size_t i = 0; i < p.fields.size(); i++) {
		const Field& f = p.fields[i];
		const int32_t other = any_order ? q.find(f.name_view()) : int32_t(i);
		if (other < 0) {
			return false;
		}
		const Field& g = q.fields[size_t(other)];
		if (f.name_view() != g.name_view() || f.type != g.type || f.flags != g.flags ||
		    f.count != g.count) {
			return false;
		}
		for (uint32_t n = 0; n < f.count; n++) {
			if (!same_item(p, f, q, g, n, any_order, deep, depth)) {
				return false;
			}
		}
	}
	return true;
}

void print_code(uint32 code)
{
	char text[5] = {char(code >> 24), char(code >> 16), char(code >> 8), char(code), 0};
	const bool word = std::all_of(text, text + 4, [](char c) { return c >= ' ' && c < 127; });
	word ? std::printf("'%s'", text) : std::printf("0x%" B_PRIx32, code);
}

void print(const BMessage& message, int depth);

void print_item(const MessageData& d, const Field& f, uint32_t n, int depth)
{
	const Item item = d.item(f, n);
	const auto value = [&]<class T>(T v) {
		std::memcpy(static_cast<void*>(&v), item.data, sizeof v);
		return v;
	};
	switch (f.type) {
	case B_BOOL_TYPE:
		std::printf("%s", value(uint8()) != 0 ? "true" : "false");
		break;
	case B_INT8_TYPE:
		std::printf("%d", int(value(int8())));
		break;
	case B_UINT8_TYPE:
		std::printf("%u", unsigned(value(uint8())));
		break;
	case B_INT16_TYPE:
		std::printf("%d", int(value(int16())));
		break;
	case B_UINT16_TYPE:
		std::printf("%u", unsigned(value(uint16())));
		break;
	case B_INT32_TYPE:
		std::printf("%" B_PRId32, value(int32()));
		break;
	case B_UINT32_TYPE:
		std::printf("%" B_PRIu32, value(uint32()));
		break;
	case B_TIME_TYPE:
	case B_OFF_T_TYPE:
	case B_INT64_TYPE:
		std::printf("%" B_PRId64, value(int64()));
		break;
	case B_UINT64_TYPE:
		std::printf("%" B_PRIu64, value(uint64()));
		break;
	case B_FLOAT_TYPE:
		std::printf("%g", double(value(float())));
		break;
	case B_DOUBLE_TYPE:
		std::printf("%g", value(double()));
		break;
	case B_POINT_TYPE: {
		const BPoint p = value(BPoint());
		std::printf("(%g, %g)", double(p.x), double(p.y));
		break;
	}
	case B_RECT_TYPE: {
		const BRect r = value(BRect());
		std::printf("(%g, %g) to (%g, %g)", double(r.left), double(r.top), double(r.right),
		            double(r.bottom));
		break;
	}
	case B_RGB_COLOR_TYPE: {
		const rgb_color c = value(rgb_color());
		std::printf("#%02x%02x%02x, alpha %u", c.red, c.green, c.blue, unsigned(c.alpha));
		break;
	}
	case B_STRING_TYPE:
		std::printf("\"%s\"", reinterpret_cast<const char*>(item.data));
		break;
	case B_REF_TYPE:
		std::printf("\"%s\"%s", reinterpret_cast<const char*>(item.data + sizeof(FlatRef)),
		            d.cap(f, n) ? "" : ", opens nothing");
		break;
	case B_MESSAGE_TYPE: {
		BMessage in;
		if (depth >= kDepth || !nested(d, f, n, in)) {
			std::printf("(a message, %u bytes)", item.size);
			break;
		}
		print(in, depth + 1);
		break;
	}
	default:
		if ((f.flags & kCapability) != 0) {
			std::printf("%s", d.cap(f, n) ? "(there)" : "(none)");
		} else {
			std::printf("(%u bytes)", item.size);
		}
	}
}

void print(const BMessage& message, int depth)
{
	std::printf("BMessage(");
	print_code(message.what);
	std::printf(") {\n");
	const MessageData* const d = MessageAccess::data(message);
	for (std::size_t i = 0; d != nullptr && i < d->fields.size(); i++) {
		const Field& f = d->fields[i];
		for (uint32_t n = 0; n < f.count; n++) {
			std::printf("%*s%s[%u] (", depth * 4 + 4, "", f.name, n);
			print_code(f.type);
			std::printf(") = ");
			print_item(*d, f, n, depth);
			std::printf("\n");
		}
	}
	std::printf("%*s}", depth * 4, "");
}

} // namespace

bool BMessage::HasSameData(const BMessage& other, bool ignore_field_order, bool deep) const
{
	bool is = false;
	(void)guarded([&] {
		is = same(*this, other, ignore_field_order, deep, 0);
		return B_OK;
	});
	return is;
}
void BMessage::PrintToStream() const
{
	(void)guarded([&] {
		print(*this, 0);
		std::printf("\n");
		return B_OK;
	});
}
