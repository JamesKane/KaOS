// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// `abi.cast` (LLD-11.1 §8): the class of a small kit that the program and its add-on both know. The
// control breaks rule 1 of §4.2: nothing of the class is out of line, so that each image makes its
// own table and type information, and hides it.
#pragma once

#include <Handler.h>

#ifdef KAOS_ABICAST_NO_KEY
class Plug
{
  public:
	virtual ~Plug() = default;
};
class Socket : public Plug
{
  public:
	int Number() const { return 7; }
};
#else
class B_PUBLIC Plug
{
  public:
	virtual ~Plug();
};
class B_PUBLIC Socket : public Plug
{
  public:
	~Socket() override;
	int Number() const { return 7; }
};
#endif

// The add-on's.
extern "C" {
B_PUBLIC BHandler* addon_handler();                       // a BLooper that is not running
B_PUBLIC Plug* addon_plug();                              // a Socket
B_PUBLIC bool addon_knows(BHandler* handler, Plug* plug); // the program's BLooper and Socket
B_PUBLIC void addon_throw(int what);                      // 0: a BMessage, 1: a Socket
B_PUBLIC int addon_catch(void (*thrower)());              // which of the two it was, or -1
}
