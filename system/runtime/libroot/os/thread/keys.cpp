// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// pthread_setspecific and tss_set. A key that is made again after its deletion has a new number, so
// what threads still have under the old one is not seen.
#include "thread.hpp"

#include <limits.h>
#include <stdlib.h>
#include <threads.h>

using namespace kaos::root;

struct KeyValue {
	uint64_t number;
	void* value;
};

namespace {

struct Key {
	uint64_t number = 0; // odd: in use
	void (*destroy)(void*) = nullptr;
};

constinit Lock g_lock; // over making and deleting
constinit Key g_keys[PTHREAD_KEYS_MAX];

uint64_t number_of(unsigned key)
{
	return key < PTHREAD_KEYS_MAX ? __atomic_load_n(&g_keys[key].number, __ATOMIC_ACQUIRE) : 0;
}

bool in_use(uint64_t number)
{
	return number % 2 != 0;
}

int make(unsigned* out, void (*destroy)(void*))
{
	const Hold l(g_lock);
	for (unsigned i = 0; i < PTHREAD_KEYS_MAX; i++) {
		if (Key& k = g_keys[i]; !in_use(k.number)) {
			__atomic_store_n(&k.destroy, destroy, __ATOMIC_RELAXED);
			__atomic_store_n(&k.number, k.number + 1, __ATOMIC_RELEASE);
			*out = i;
			return 0;
		}
	}
	return EAGAIN;
}

int remove(unsigned key)
{
	const Hold l(g_lock);
	const uint64_t n = number_of(key);
	if (!in_use(n)) {
		return EINVAL;
	}
	__atomic_store_n(&g_keys[key].number, n + 1, __ATOMIC_RELEASE);
	return 0;
}

int set(unsigned key, void* value)
{
	const uint64_t n = number_of(key);
	if (!in_use(n)) {
		return EINVAL;
	}
	Thread* const t = self();
	if (t->keys == nullptr) {
		if (value == nullptr) {
			return 0;
		}
		t->keys = static_cast<KeyValue*>(calloc(PTHREAD_KEYS_MAX, sizeof(KeyValue)));
		if (t->keys == nullptr) {
			return ENOMEM;
		}
	}
	t->keys[key] = {.number = n, .value = value};
	return 0;
}

void* get(unsigned key)
{
	const Thread* const t = self();
	if (t->keys == nullptr || key >= PTHREAD_KEYS_MAX) {
		return nullptr;
	}
	const KeyValue& v = t->keys[key];
	return v.number == number_of(key) ? v.value : nullptr;
}

} // namespace

// Destructors may set values again: then once more, but not for ever.
void kaos::root::run_key_destructors(Thread* t)
{
	bool any = t->keys != nullptr;
	for (int round = 0; any && round < PTHREAD_DESTRUCTOR_ITERATIONS; round++) {
		any = false;
		for (unsigned i = 0; i < PTHREAD_KEYS_MAX; i++) {
			void* const value = get(i);
			t->keys[i].value = nullptr;
			auto* const destroy = __atomic_load_n(&g_keys[i].destroy, __ATOMIC_RELAXED);
			if (value != nullptr && destroy != nullptr) {
				any = true;
				destroy(value);
			}
		}
	}
}

extern "C" {

int pthread_key_create(pthread_key_t* out, void (*destroy)(void*)) noexcept
{
	return make(out, destroy);
}

int pthread_key_delete(pthread_key_t key) noexcept
{
	return remove(key);
}

int pthread_setspecific(pthread_key_t key, const void* value) noexcept
{
	return set(key, const_cast<void*>(value));
}

void* pthread_getspecific(pthread_key_t key) noexcept
{
	return get(key);
}

int tss_create(tss_t* out, tss_dtor_t destroy) noexcept
{
	return make(out, destroy) == 0 ? thrd_success : thrd_error;
}

void tss_delete(tss_t key) noexcept
{
	(void)remove(key);
}

int tss_set(tss_t key, void* value) noexcept
{
	return set(key, value) == 0 ? thrd_success : thrd_error;
}

void* tss_get(tss_t key) noexcept
{
	return get(key);
}

} // extern "C"
