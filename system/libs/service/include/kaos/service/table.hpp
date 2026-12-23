// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A server's records by koid or badge value: open addressing with a step of one, in memory of the
// heap that doubles. T has `uint64_t key`, 0 for a free place, and may be copied as bytes. A record
// moves when another is added or removed. The caller holds a lock.
#pragma once

#include <stdint.h>
#include <stdlib.h>

namespace kaos::service {

template <class T> class Table
{
  public:
	uint32_t count() const { return count_; }
	uint32_t places() const { return size_; }
	T* place(uint32_t i) { return slots_[i].key != 0 ? &slots_[i] : nullptr; }

	T* find(uint64_t key)
	{
		if (key == 0 || size_ == 0) {
			return nullptr;
		}
		for (uint32_t i = home(key);; i = next(i)) {
			if (slots_[i].key == key) {
				return &slots_[i];
			}
			if (slots_[i].key == 0) {
				return nullptr;
			}
		}
	}
	// `key` is not there yet. Null: no memory.
	T* add(uint64_t key)
	{
		if ((count_ + 1) * 4 > size_ * 3 && !grow()) {
			return nullptr;
		}
		uint32_t i = home(key);
		while (slots_[i].key != 0) {
			i = next(i);
		}
		slots_[i] = T{};
		slots_[i].key = key;
		count_++;
		return &slots_[i];
	}
	void remove(T* record)
	{
		auto hole = static_cast<uint32_t>(record - slots_);
		for (uint32_t i = next(hole); slots_[i].key != 0; i = next(i)) {
			// One that a search would not reach past the hole goes into it.
			if (((i - home(slots_[i].key)) & (size_ - 1)) >= ((i - hole) & (size_ - 1))) {
				slots_[hole] = slots_[i];
				hole = i;
			}
		}
		slots_[hole] = T{};
		count_--;
	}

  private:
	uint32_t home(uint64_t key) const
	{
		return static_cast<uint32_t>(key * 0x9E37'79B9'7F4A'7C15 >> 32) & (size_ - 1);
	}
	uint32_t next(uint32_t i) const { return (i + 1) & (size_ - 1); }
	bool grow()
	{
		Table bigger;
		bigger.size_ = size_ == 0 ? 64 : size_ * 2;
		bigger.slots_ = static_cast<T*>(calloc(bigger.size_, sizeof(T)));
		if (bigger.slots_ == nullptr) {
			return false;
		}
		for (uint32_t i = 0; i < size_; i++) {
			if (slots_[i].key != 0) {
				T* const to = bigger.add(slots_[i].key);
				*to = slots_[i];
			}
		}
		free(slots_);
		*this = bigger;
		return true;
	}

	T* slots_ = nullptr;
	uint32_t size_ = 0, count_ = 0;
};

} // namespace kaos::service
