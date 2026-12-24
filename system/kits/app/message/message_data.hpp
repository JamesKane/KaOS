// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a BMessage has behind its one pointer (LLD-04.1 §4.2): fields that point into the received
// bytes until the program changes them. Functions here may throw std::bad_alloc, and then the
// message is as it was; BMessage's own turn that into B_NO_MEMORY.
#pragma once

#include "caps.hpp"
#include "flat.hpp"

#include <memory>
#include <string_view>

class BMessage;

namespace BPrivate {

// Received or read bytes, which nobody changes any more. 8-aligned.
class FlatBuffer final : public Counted
{
  public:
	explicit FlatBuffer(uint32_t size) : words_(new uint64_t[(uint64_t{size} + 7) / 8]), size_(size)
	{
	}
	~FlatBuffer() override;
	std::byte* data() { return reinterpret_cast<std::byte*>(words_.get()); }
	uint32_t size() const { return size_; }

  private:
	std::unique_ptr<uint64_t[]> words_;
	uint32_t size_;
};

struct Item {
	const std::byte* data = nullptr;
	uint32_t size = 0;
};

// The capabilities of a message inside this one: `count` from `first` on.
struct CapRange {
	Ref<CapSet> set;
	uint32_t first = 0;
};

struct Field {
	struct Own {
		std::vector<std::byte> bytes; // the items, each of variable size at a multiple of 8
		std::vector<FlatPair> pairs;  // variable: offsets in `bytes`
		std::vector<Ref<Cap>> caps;   // capability types: one for each item, or null
		std::vector<CapRange> nested; // messages: one for each item
	};

	uint32_t type = 0;
	uint32_t flags = 0;
	uint32_t hash = 0;
	uint32_t count = 0;
	uint32_t size = 0; // of a fixed item
	uint32_t name_length = 0;
	const char* name = nullptr;      // in the received bytes, or `own_name`; with its NUL
	const std::byte* flat = nullptr; // the items in the received bytes; else `own`
	std::unique_ptr<char[]> own_name;
	std::unique_ptr<Own> own;

	bool fixed() const { return (flags & kFixedSize) != 0; }
	std::string_view name_view() const { return {name, name_length}; }
};

// What a delivery writes into the header, and nothing else may.
struct DeliveryOut {
	uint32_t flags = 0;
	uint32_t reply_id = 0;
	uint32_t route = 0;
	Ref<Cap> reply_to;
};

struct FlatPlan {
	uint32_t size = 0;
	uint32_t caps = 0;
};

// Where a message came from: the loopers' business (LLD-04.3 §3.2).
struct Delivery {
	Delivery() = default;
	Delivery(const Delivery&) = delete;
	Delivery& operator=(const Delivery&) = delete;
	virtual ~Delivery();
	virtual std::unique_ptr<Delivery> copy() const = 0; // a copy owes no reply
};

struct MessageData {
	std::vector<Field> fields; // in order of addition
	// Fields by (hash, name) from kIndexFrom of them on: sorted, but for a few new ones at the end.
	mutable std::vector<uint32_t> index;
	mutable uint32_t sorted = 0;
	Ref<FlatBuffer> flat;
	const std::byte* base = nullptr; // this message in `flat`
	CapRange caps;                   // of the received bytes
	int32_t specifier = -1;
	std::unique_ptr<Delivery> delivery;
	BMessage* next = nullptr; // in a queue

	static constexpr uint32_t kIndexFrom = 9;
	static constexpr uint32_t kTail = 64; // at most so many are looked at one by one

	MessageData() = default;
	MessageData(const MessageData& other);
	MessageData& operator=(const MessageData&) = delete;

	int32_t find(std::string_view name) const; // or -1
	Item item(const Field& field, uint32_t n) const;
	Ref<Cap> cap(const Field& field, uint32_t n) const;
	CapRange nested_caps(const Field& field, uint32_t n) const;

	status_t look(std::string_view name, uint32_t type, int32_t n, const Field*& field) const;
	// `cap` and `nested` are for types that have them.
	status_t add(std::string_view name, uint32_t type, bool fixed, Item item, Ref<Cap> cap = {},
	             CapRange nested = {}, int32_t expect = 1);
	status_t replace(std::string_view name, uint32_t type, int32_t n, Item item, Ref<Cap> cap = {},
	                 CapRange nested = {});
	status_t remove(std::string_view name, int32_t n);
	status_t remove(std::string_view name);
	status_t rename(std::string_view from, std::string_view to);

	void make_empty();      // of all but its delivery
	void own(Field& field); // copies its items out of the received bytes
	void sort_index() const;
};

// How large it is in the flat form. `B_BAD_TYPE`: it holds a pointer. `send`: with capabilities.
status_t plan_flat(const MessageData* data, const DeliveryOut& out, bool send, FlatPlan& plan);
// Into plan.size bytes, 8-aligned. The capabilities are put behind `caps`; null: none are sent, and
// each index says so.
status_t write_flat(const MessageData* data, uint32_t what, const DeliveryOut& out,
                    const FlatPlan& plan, std::byte* to, std::vector<Ref<Cap>>* caps);

// Checks `size` bytes of `flat` at `at` and makes a message that points into them. `count`
// capabilities of `caps` belong to it. `B_NOT_A_MESSAGE`: something in it is not right.
status_t read_flat(Ref<FlatBuffer> flat, uint32_t at, uint32_t size, CapRange caps, uint32_t count,
                   uint32_t cap_base, std::unique_ptr<MessageData>& data);
inline status_t read_flat(Ref<FlatBuffer> flat, CapRange caps, uint32_t count,
                          std::unique_ptr<MessageData>& data)
{
	const uint32_t size = flat->size();
	return read_flat(std::move(flat), 0, size, std::move(caps), count, 0, data);
}
inline const FlatHeader& header_of(FlatBuffer& flat)
{
	return *reinterpret_cast<const FlatHeader*>(flat.data());
}

// Libbe's own way into a BMessage.
struct MessageAccess {
	static MessageData*& data(BMessage& message);
	static const MessageData* data(const BMessage& message);
	static void put(BMessage& message, uint32_t what, std::unique_ptr<MessageData> data);
};

} // namespace BPrivate
