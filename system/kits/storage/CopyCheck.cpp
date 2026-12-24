// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-06.9 §4.1: the check before a copy. It reads names, types and sizes of attributes, and no
// value but BEOS:TYPE's. Links are looked at themselves and never followed.
#include "private/copy_check.hpp"

#include <Directory.h>
#include <Node.h>
#include <NodeInfo.h>
#include <Volume.h>
#include <cstring>
#include <fs_attr.h>
#include <memory>

namespace BPrivate {

namespace {

// What Tracker keeps of its windows and icons is worth nothing at another place.
constexpr char kTracker[] = "_trk/";

status_t look(BNode& node, const entry_ref& ref, CopyReport& report, CopyProgress* progress)
{
	LossyFile file;
	char name[B_ATTR_NAME_LENGTH + 1] = {};
	status_t s = node.RewindAttrs();
	while (s == B_OK && (s = node.GetNextAttrName(name)) == B_OK) {
		if (std::strncmp(name, kTracker, sizeof kTracker - 1) == 0) {
			continue;
		}
		attr_info info{};
		if (node.GetAttrInfo(name, &info) != B_OK) {
			continue; // it went meanwhile
		}
		char type[B_MIME_TYPE_LENGTH] = {};
		if (progress != nullptr && std::strcmp(name, "BEOS:TYPE") == 0 &&
		    BNodeInfo(&node).GetType(type) == B_OK && progress->guessed(ref.name, node, type)) {
			continue;
		}
		file.lost.push_back({.name = name, .type = info.type, .size = info.size});
		report.bytes += info.size;
	}
	report.files++;
	if (s != B_ENTRY_NOT_FOUND) {
		report.unread++;
	}
	if (!file.lost.empty()) {
		report.lossy++;
		if (report.first.size() < kReportMax) {
			file.ref = ref;
			report.first.push_back(std::move(file));
		}
	}
	return progress == nullptr || progress->go_on(report) ? B_OK : B_CANCELED;
}

// A source with all that is beneath it, by a stack of the directories that are being read.
status_t walk(const entry_ref& source, CopyReport& report, CopyProgress* progress)
{
	BNode node(&source);
	if (const status_t s = node.InitCheck(); s != B_OK) {
		return s;
	}
	if (const status_t s = look(node, source, report, progress); s != B_OK) {
		return s;
	}
	if (!node.IsDirectory()) {
		return B_OK;
	}
	std::vector<std::unique_ptr<BDirectory>> open;
	open.push_back(std::make_unique<BDirectory>(&source));
	if (const status_t s = open.back()->InitCheck(); s != B_OK) {
		return s;
	}
	while (!open.empty()) {
		entry_ref ref;
		if (const status_t s = open.back()->GetNextRef(&ref); s != B_OK) {
			report.unread += s == B_ENTRY_NOT_FOUND ? 0 : 1; // the rest of a directory
			open.pop_back();
			continue;
		}
		BNode child(open.back().get(), ref.name);
		if (const status_t s = child.InitCheck(); s != B_OK) {
			report.unread += s == B_ENTRY_NOT_FOUND ? 0 : 1; // or it was deleted meanwhile
			continue;
		}
		if (const status_t s = look(child, ref, report, progress); s != B_OK) {
			return s;
		}
		if (child.IsDirectory()) {
			auto inner = std::make_unique<BDirectory>(open.back().get(), ref.name);
			if (inner->InitCheck() == B_OK) {
				open.push_back(std::move(inner));
			} else {
				report.unread++;
			}
		}
	}
	return B_OK;
}

} // namespace

status_t check_copy(const std::vector<entry_ref>& sources, const BDirectory& target,
                    CopyReport* report, CopyProgress* progress)
{
	if (report == nullptr) {
		return B_BAD_VALUE;
	}
	*report = {};
	BVolume volume;
	if (const status_t s = target.InitCheck(); s != B_OK) {
		return s;
	}
	if (const status_t s = target.GetVolume(&volume); s != B_OK) {
		return s;
	}
	if (volume.KnowsAttr()) {
		report->target_has_attributes = true;
		return B_OK;
	}
	for (const entry_ref& source : sources) {
		if (const status_t s = walk(source, *report, progress); s != B_OK) {
			return s;
		}
	}
	return B_OK;
}

} // namespace BPrivate
