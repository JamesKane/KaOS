// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Before each of LLVM libc's test files: all of them are one program here, and several have a test
// of the same name, so the file is a part of each class's name.
#pragma once
#include "src/__support/CPP/new.h"
#include "test/UnitTest/LibcTest.h"

#undef TEST
#undef TEST_F
#undef TYPED_TEST
#undef TYPED_TEST_F
#define KAOS_JOIN2(a, b, c) a##_##b##_##c
#define KAOS_JOIN(a, b, c) KAOS_JOIN2(a, b, c)
#define KAOS_PLAIN(Class, Base, name)                                                              \
	class Class : public Base                                                                      \
	{                                                                                              \
	  public:                                                                                      \
		Class() { addTest(this); }                                                                 \
		void Run() override;                                                                       \
		const char* getName() const override { return name; }                                      \
	};                                                                                             \
	static Class KAOS_JOIN(Class, the, one);                                                       \
	void Class::Run()
#define KAOS_TYPED(Class, Base, title, TypeList)                                                   \
	template <typename T> class Class : public Base                                                \
	{                                                                                              \
	  public:                                                                                      \
		using ParamType = T;                                                                       \
		char name[256];                                                                            \
		Class()                                                                                    \
		{                                                                                          \
			Base::addTest(this);                                                                   \
			LIBC_NAMESPACE::testing::internal::GenerateName<T>(name, sizeof(name), title);         \
		}                                                                                          \
		void Run() override;                                                                       \
		const char* getName() const override { return name; }                                      \
	};                                                                                             \
	static typename TypeList::Tests<Class>::type KAOS_JOIN(Class, the, one);                       \
	template <typename T> void Class<T>::Run()
#define TEST(Suite, Name)                                                                          \
	KAOS_PLAIN(KAOS_JOIN(Suite, Name, KAOS_FILE), LIBC_NAMESPACE::testing::Test, #Suite "." #Name)
#define TEST_F(Suite, Name) KAOS_PLAIN(KAOS_JOIN(Suite, Name, KAOS_FILE), Suite, #Suite "." #Name)
#define TYPED_TEST(Suite, Name, TypeList)                                                          \
	KAOS_TYPED(KAOS_JOIN(Suite, Name, KAOS_FILE), LIBC_NAMESPACE::testing::Test, #Suite "." #Name, \
	           TypeList)
#define TYPED_TEST_F(Suite, Name, TypeList)                                                        \
	KAOS_TYPED(KAOS_JOIN(Suite, Name, KAOS_FILE), Suite<T>, #Suite "." #Name, TypeList)

#ifdef KAOS_BIG_BUFFER // stdio/sprintf_test.cpp uses the one of another test
static char big_buff[10000];
#endif
