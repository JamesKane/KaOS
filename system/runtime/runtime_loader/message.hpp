// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Why something could not be loaded: for the status page, the log and dlerror().
#pragma once

#include <stdint.h>

namespace kaos::rld {

// BeOS's numbers (LLD-10.1 §2.2): INT32_MIN + 0x1300 on.
inline constexpr int32_t kNoMemory = INT32_MIN, kNotAnExecutable = INT32_MIN + 0x1302,
                         kMissingLibrary = INT32_MIN + 0x1303, kMissingSymbol = INT32_MIN + 0x1304;

class Message
{
  public:
	static constexpr uint32_t kMax = 1024;

	void begin(int32_t code)
	{
		code_ = code;
		size_ = 0;
		text_[0] = 0;
	}
	Message& operator<<(const char* s)
	{
		while (s != nullptr && *s != 0 && size_ < kMax - 1) {
			text_[size_++] = *s++;
		}
		text_[size_] = 0;
		return *this;
	}
	const char* text() const { return text_; }
	uint32_t size() const { return size_; }
	int32_t code() const { return code_; }

  private:
	char text_[kMax]{};
	uint32_t size_ = 0;
	int32_t code_ = 0;
};

} // namespace kaos::rld
