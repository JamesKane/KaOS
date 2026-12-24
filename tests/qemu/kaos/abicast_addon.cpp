// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `abi.cast`: the add-on.
#include "abicast.hpp"

#include <Looper.h>
#include <Message.h>

// What is thrown must be a class of a kit: that is the test.
// NOLINTBEGIN(bugprone-std-exception-baseclass)
namespace {

class AddonLooper : public BLooper // known to nobody else
{
  public:
	AddonLooper() : BLooper("add-on") {}
};

} // namespace

BHandler* addon_handler()
{
	return new AddonLooper;
}
Plug* addon_plug()
{
	return new Socket;
}
bool addon_knows(BHandler* handler, Plug* plug)
{
	const auto* const socket = dynamic_cast<Socket*>(plug);
	return dynamic_cast<BLooper*>(handler) != nullptr && socket != nullptr && socket->Number() == 7;
}
void addon_throw(int what)
{
	if (what == 0) {
		throw BMessage('thrw');
	}
	throw Socket();
}
int addon_catch(void (*thrower)())
{
	try {
		thrower();
	} catch (const BMessage& m) {
		return m.what == 'thrw' ? 0 : -1;
	} catch (const Plug& plug) {
		return dynamic_cast<const Socket*>(&plug) != nullptr ? 1 : -1;
	} catch (...) {
		return -1;
	}
	return -1;
}
// NOLINTEND(bugprone-std-exception-baseclass)
