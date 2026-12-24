// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `abi.cast` (LLD-11.1 §8): dynamic_cast and catch between a program, two kits and an add-on.
#include "abicast.hpp"

#include <Invoker.h>
#include <Looper.h>
#include <Message.h>
#include <cstdio>
#include <dlfcn.h>
#include <memory>

// What is thrown must be a class of a kit: that is the test.
// NOLINTBEGIN(bugprone-std-exception-baseclass)
namespace {

int g_bad = 0;

void check(bool ok, const char* what)
{
	if (!ok) {
		g_bad++;
		std::printf("abicast: wrong: %s\n", what);
	}
}

template <typename F> F* symbol(void* addon, const char* name)
{
	return reinterpret_cast<F*>(dlsym(addon, name));
}

// libbe calls it, so what it throws goes through libbe's frames.
class Thrower : public BFlattenable
{
  public:
	bool IsFixedSize() const override { return true; }
	type_code TypeCode() const override { return 'thrw'; }
	ssize_t FlattenedSize() const override { return 4; }
	status_t Flatten(void*, ssize_t) const override { throw BMessage('thrw'); }
	status_t Unflatten(type_code, const void*, ssize_t) override { return B_ERROR; }
};

bool through_libbe()
{
	try {
		BMessage m;
		Thrower thrower;
		(void)m.AddFlat("x", &thrower);
	} catch (const BMessage& m) {
		return m.what == 'thrw';
	}
	return false;
}

int caught(decltype(addon_throw)* thrower, int what)
{
	try {
		thrower(what);
	} catch (const BMessage& m) {
		return m.what == 'thrw' ? 0 : -1;
	} catch (const Plug& plug) {
		return dynamic_cast<const Socket*>(&plug) != nullptr ? 1 : -1;
	} catch (...) {
		return -1;
	}
	return -1;
}

} // namespace

int main()
{
	void* const addon = dlopen("libabicast_addon.so", RTLD_NOW | RTLD_LOCAL);
	if (addon == nullptr) {
		std::printf("abicast: wrong: %s\n", dlerror());
		return 1;
	}
	auto* const handler = symbol<decltype(addon_handler)>(addon, "addon_handler");
	auto* const plug = symbol<decltype(addon_plug)>(addon, "addon_plug");
	auto* const knows = symbol<decltype(addon_knows)>(addon, "addon_knows");
	auto* const thrower = symbol<decltype(addon_throw)>(addon, "addon_throw");
	auto* const catcher = symbol<decltype(addon_catch)>(addon, "addon_catch");
	if (handler == nullptr || plug == nullptr || knows == nullptr || thrower == nullptr ||
	    catcher == nullptr) {
		std::printf("abicast: wrong: the add-on lacks a function\n");
		return 1;
	}

	BHandler* const h = handler();
	check(dynamic_cast<BLooper*>(h) != nullptr, "the add-on's BLooper is none in the program");
	check(dynamic_cast<BInvoker*>(h) == nullptr, "the add-on's BLooper is a BInvoker");
	const std::unique_ptr<Plug> p(plug());
	check(dynamic_cast<Socket*>(p.get()) != nullptr, "the add-on's Socket is none in the program");

	Socket socket;
	auto* const looper = new BLooper("program");
	check(knows(looper, &socket), "the program's objects are strange to the add-on");

	check(caught(thrower, 0) == 0, "a BMessage that the add-on throws");
	check(caught(thrower, 1) == 1, "a Socket that the add-on throws");
	check(catcher([] { throw BMessage('thrw'); }) == 0, "a BMessage that the program throws");
	check(catcher([] { throw Socket(); }) == 1, "a Socket that the program throws");
	check(through_libbe(), "what a hook throws through libbe");

	std::printf("abicast: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	(void)std::fflush(stdout);
	return g_bad == 0 ? 0 : 1;
}
// NOLINTEND(bugprone-std-exception-baseclass)
