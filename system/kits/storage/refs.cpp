// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// entry_ref and node_ref: numbers, a name, and a share of what opens them.
#include "../app/message/caps.hpp"

#include <Entry.h>
#include <Node.h>
#include <cstdlib>
#include <cstring>

namespace {

BPrivate::Cap* share(BPrivate::Cap* cap)
{
	return BPrivate::Ref<BPrivate::Cap>::share(cap).leave();
}
void drop(BPrivate::Cap* cap)
{
	if (cap != nullptr) {
		cap->let_go();
	}
}

} // namespace

entry_ref::entry_ref(dev_t device_, ino_t directory_, const char* name_)
    : device(device_), directory(directory_)
{
	(void)set_name(name_);
}
entry_ref::entry_ref(const entry_ref& other)
    : device(other.device), directory(other.directory), cap(share(other.cap))
{
	(void)set_name(other.name);
}
entry_ref::entry_ref(entry_ref&& other) noexcept
    : device(other.device), directory(other.directory), name(std::exchange(other.name, nullptr)),
      cap(std::exchange(other.cap, nullptr))
{
}
entry_ref::~entry_ref()
{
	std::free(name);
	drop(cap);
}
entry_ref& entry_ref::operator=(const entry_ref& other)
{
	return this == &other ? *this : *this = entry_ref(other);
}
entry_ref& entry_ref::operator=(entry_ref&& other) noexcept
{
	device = other.device;
	directory = other.directory;
	std::swap(name, other.name);
	std::swap(cap, other.cap);
	return *this;
}
status_t entry_ref::set_name(const char* to)
{
	char* const copy = to == nullptr ? nullptr : strdup(to);
	if (to != nullptr && copy == nullptr) {
		return B_NO_MEMORY;
	}
	std::free(std::exchange(name, copy));
	return B_OK;
}
bool entry_ref::operator==(const entry_ref& other) const
{
	return device == other.device && directory == other.directory &&
	       (name == other.name ||
	        (name != nullptr && other.name != nullptr && std::strcmp(name, other.name) == 0));
}

node_ref::node_ref(dev_t device_, ino_t node_) : device(device_), node(node_)
{
}
node_ref::node_ref(const node_ref& other)
    : device(other.device), node(other.node), cap(share(other.cap))
{
}
node_ref::~node_ref()
{
	drop(cap);
}
node_ref& node_ref::operator=(const node_ref& other)
{
	if (this != &other) {
		device = other.device;
		node = other.node;
		drop(std::exchange(cap, share(other.cap)));
	}
	return *this;
}
