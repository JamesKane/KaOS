// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// flat.fuzz (LLD-04.1 §8): any bytes. What passes the check is read to the last item, changed, and
// written again, to the same bytes.
#include "../../../system/kits/app/message/message_data.hpp"

#include <Message.h>
#include <cstdlib>
#include <string>

using namespace BPrivate;

namespace BPrivate {
status_t copy_handle(kaos_handle_t handle, kaos_handle_t& copy)
{
	copy = handle;
	return B_OK;
}
void close_handle(kaos_handle_t)
{
}
} // namespace BPrivate

namespace {

void require(bool ok)
{
	if (!ok) {
		std::abort();
	}
}

// A random change seldom meets a hash that fits: half of the inputs get theirs put right.
void repair(std::byte* base, uint32_t size)
{
	auto& h = *reinterpret_cast<FlatHeader*>(base);
	h.total_size = size;
	for (uint32_t i = 0; i < h.field_count && 64 + (i + 1) * uint64_t{32} <= size; i++) {
		auto& f = reinterpret_cast<FlatField*>(base + 64)[i];
		if (uint64_t{f.name_off} + f.name_len <= size) {
			f.name_hash = name_hash(reinterpret_cast<const char*>(base + f.name_off), f.name_len);
		}
	}
}

volatile uint64_t g_sum; // so that every byte is read

void read_all(const BMessage& m, int depth)
{
	char* name = nullptr;
	type_code type = 0;
	int32 count = 0;
	for (int32 i = 0; m.GetInfo(B_ANY_TYPE, i, &name, &type, &count) == B_OK; i++) {
		g_sum = g_sum + std::strlen(name);
		for (int32 n = 0; n < count; n++) {
			const void* data = nullptr;
			ssize_t size = 0;
			if (m.FindData(name, type, n, &data, &size) == B_OK) {
				for (ssize_t b = 0; b < size; b++) {
					g_sum = g_sum + static_cast<const uint8_t*>(data)[b];
				}
			}
			entry_ref ref;
			node_ref node;
			uint64 handle = 0;
			const char* text = nullptr;
			require((m.FindRef(name, n, &ref) == B_OK) == (type == B_REF_TYPE));
			require((m.FindNodeRef(name, n, &node) == B_OK) == (type == B_NODE_REF_TYPE));
			require((m.FindString(name, n, &text) == B_OK) == (type == B_STRING_TYPE));
			g_sum = g_sum + std::strlen(text) + (ref.name == nullptr ? 0 : std::strlen(ref.name));
			(void)m.FindHandle(name, n, &handle);
			BMessage in;
			if (depth < 8 && m.FindMessage(name, n, &in) == B_OK) {
				read_all(in, depth + 1);
			}
		}
		require(m.FindData(name, type, count, nullptr, nullptr) == B_BAD_INDEX);
	}
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
	if (size < 1 + sizeof(FlatHeader)) {
		return 0;
	}
	const bool repairs = (data[0] & 1) != 0;
	const auto length = uint32_t((size - 1) & ~size_t{7});
	auto flat = Ref<FlatBuffer>::adopt(new FlatBuffer(length));
	std::memcpy(flat->data(), data + 1, length);
	if (repairs) {
		repair(flat->data(), length);
	}
	const FlatHeader h = header_of(*flat);
	const std::vector<std::byte> bytes(flat->data(), flat->data() + length);
	auto set = Ref<CapSet>::adopt(new CapSet);
	for (uint32_t i = 0; i < h.cap_count; i++) {
		set->caps.push_back(Ref<Cap>::adopt(new SharedHandle(i + 1)));
	}
	std::unique_ptr<MessageData> d;
	if (read_flat(std::move(flat), {.set = set, .first = 0}, h.cap_count, d) != B_OK) {
		return 0;
	}
	BMessage m;
	MessageAccess::put(m, h.what, std::move(d));
	read_all(m, 0);

	const DeliveryOut out{.flags = h.flags,
	                      .reply_id = h.reply_id,
	                      .route = h.route,
	                      .reply_to = h.reply_cap == 0 ? Ref<Cap>() : set->caps[h.reply_cap - 1u]};
	FlatPlan plan;
	std::vector<Ref<Cap>> caps;
	require(plan_flat(MessageAccess::data(m), out, true, plan) == B_OK && plan.size == length);
	const auto again = Ref<FlatBuffer>::adopt(new FlatBuffer(plan.size));
	require(write_flat(MessageAccess::data(m), m.what, out, plan, again->data(), &caps) == B_OK);
	require(std::memcmp(again->data(), bytes.data(), length) == 0);

	BMallocIO file;
	(void)m.Flatten(&file); // a message inside may be broken
	BMessage copy(m);
	require(copy.HasSameData(m) || length > 4096); // nothing deep is compared here
	char* name = nullptr;
	type_code type = 0;
	while (copy.GetInfo(B_ANY_TYPE, 0, &name, &type) == B_OK) {
		const std::string_view text = name;
		if (type == B_STRING_TYPE) {
			require(copy.AddString(name, "one more") == B_OK);
			require(copy.ReplaceString(name, 0, "another, and a longer one") == B_OK);
		}
		const std::string gone(text);
		require(copy.RemoveData(gone.c_str(), 0) == B_OK);
		(void)copy.RemoveName(gone.c_str());
	}
	return 0;
}
