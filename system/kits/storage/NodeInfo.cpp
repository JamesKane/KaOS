// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// BNodeInfo: a node's type and preferred application, which are attributes (HLD-06 §5.2).
#include <Entry.h>
#include <Node.h>
#include <NodeInfo.h>
#include <Path.h>
#include <TypeConstants.h>
#include <climits>
#include <cstring>
#include <fs_attr.h>
#include <string>

namespace {

constexpr const char* kType = "BEOS:TYPE";
constexpr const char* kPreferred = "BEOS:PREF_APP";
constexpr const char* kHint = "BEOS:PPATH";
constexpr type_code kHintType = 'MPTH';

// A media type as RFC 2045 writes it: one or two tokens, with a slash between them.
bool is_type(const char* text)
{
	const size_t size = std::strlen(text);
	if (size == 0 || size >= B_MIME_TYPE_LENGTH) {
		return false;
	}
	size_t slashes = 0;
	for (size_t i = 0; i < size; i++) {
		const auto c = static_cast<unsigned char>(text[i]);
		if (c == '/') {
			if (i == 0 || i + 1 == size || ++slashes > 1) {
				return false;
			}
		} else if (c <= ' ' || c >= 0x7F || std::strchr("<>@,;:\"()[]?=\\", c) != nullptr) {
			return false;
		}
	}
	return true;
}

status_t get(BNode* node, const char* name, char* text)
{
	if (node == nullptr || text == nullptr) {
		return node == nullptr ? B_NO_INIT : B_BAD_VALUE;
	}
	attr_info info{};
	if (const status_t s = node->GetAttrInfo(name, &info); s != B_OK) {
		return s;
	}
	if (info.type != B_MIME_STRING_TYPE || info.size <= 0 || info.size > B_MIME_TYPE_LENGTH) {
		return B_BAD_VALUE;
	}
	char value[B_MIME_TYPE_LENGTH + 1] = {};
	const ssize_t got = node->ReadAttr(name, B_MIME_STRING_TYPE, 0, value, size_t(info.size));
	if (got < 0) {
		return status_t(got);
	}
	if (!is_type(value)) {
		return B_BAD_VALUE;
	}
	std::memcpy(text, value, std::strlen(value) + 1);
	return B_OK;
}

status_t set(BNode* node, const char* name, const char* text)
{
	if (node == nullptr) {
		return B_NO_INIT;
	}
	if (text == nullptr) {
		const status_t s = node->RemoveAttr(name);
		return s == B_ENTRY_NOT_FOUND ? B_OK : s;
	}
	if (!is_type(text)) {
		return B_BAD_VALUE;
	}
	const size_t size = std::strlen(text) + 1;
	const ssize_t put = node->WriteAttr(name, B_MIME_STRING_TYPE, 0, text, size);
	return put < 0 ? status_t(put) : size_t(put) == size ? B_OK : B_IO_ERROR;
}

} // namespace

BNodeInfo::BNodeInfo() : fNode(nullptr)
{
}
BNodeInfo::BNodeInfo(BNode* node) : fNode(nullptr)
{
	(void)SetTo(node);
}
BNodeInfo::~BNodeInfo() = default;

status_t BNodeInfo::SetTo(BNode* node)
{
	fNode = node != nullptr && node->InitCheck() == B_OK ? node : nullptr;
	return InitCheck();
}

status_t BNodeInfo::InitCheck() const
{
	return fNode != nullptr ? B_OK : B_NO_INIT;
}

status_t BNodeInfo::GetType(char* type) const
{
	return get(fNode, kType, type);
}
status_t BNodeInfo::SetType(const char* type)
{
	return set(fNode, kType, type);
}
status_t BNodeInfo::GetPreferredApp(char* signature, app_verb) const
{
	return get(fNode, kPreferred, signature);
}
status_t BNodeInfo::SetPreferredApp(const char* signature, app_verb)
{
	return set(fNode, kPreferred, signature);
}

status_t BNodeInfo::GetAppHint(entry_ref* app) const
{
	if (fNode == nullptr || app == nullptr) {
		return fNode == nullptr ? B_NO_INIT : B_BAD_VALUE;
	}
	attr_info info{};
	if (const status_t s = fNode->GetAttrInfo(kHint, &info); s != B_OK) {
		return s;
	}
	if (info.type != kHintType || info.size <= 0 || info.size > PATH_MAX) {
		return B_BAD_VALUE;
	}
	std::string path(size_t(info.size), '\0');
	const ssize_t got = fNode->ReadAttr(kHint, kHintType, 0, path.data(), path.size());
	if (got < 0) {
		return status_t(got);
	}
	const BEntry entry(path.c_str());
	return entry.InitCheck() == B_OK ? entry.GetRef(app) : entry.InitCheck();
}
status_t BNodeInfo::SetAppHint(const entry_ref* app)
{
	if (fNode == nullptr) {
		return B_NO_INIT;
	}
	if (app == nullptr) {
		const status_t s = fNode->RemoveAttr(kHint);
		return s == B_ENTRY_NOT_FOUND ? B_OK : s;
	}
	BPath path;
	if (const status_t s = BEntry(app).GetPath(&path); s != B_OK) {
		return s;
	}
	const size_t size = std::strlen(path.Path()) + 1;
	const ssize_t put = fNode->WriteAttr(kHint, kHintType, 0, path.Path(), size);
	return put < 0 ? status_t(put) : size_t(put) == size ? B_OK : B_IO_ERROR;
}
