/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* A function chosen by the machine's instructions (LLD-10.5 §8 `ifunc`). The resolver reads a
 * table of addresses, which are right only after the image's other relocations. */
#include <kaos/abi/support.h>
#include <stdint.h>
#include <stdio.h>

typedef long Sum(const long* v, size_t n);

static int g_asked, g_vector;

static long sum_scalar(const long* v, size_t n)
{
	long s = 0;

	while (n != 0) {
		s += v[--n];
	}
	return s;
}

static long sum_vector(const long* v, size_t n)
{
	long s = 0;

	g_vector = 1;
	while (n != 0) {
		size_t vl;
		long part;

		__asm__ volatile(".option push\n\t.option arch, +v\n\t"
		                 "vsetvli	%0, %3, e64, m1, ta, ma\n\t"
		                 "vle64.v	v1, (%2)\n\t"
		                 "vmv.s.x	v2, zero\n\t"
		                 "vredsum.vs	v2, v1, v2\n\t"
		                 "vmv.x.s	%1, v2\n\t.option pop"
		                 : "=&r"(vl), "=r"(part)
		                 : "r"(v), "r"(n)
		                 : "v1", "v2", "memory", "vl", "vtype");
		s += part;
		v += vl;
		n -= vl;
	}
	return s;
}

static Sum* const volatile g_choices[2] = {sum_scalar, sum_vector};

static Sum* resolve_sum(uint64_t isa, const struct kaos_support_page* support)
{
	g_asked += isa == support->isa_common ? 1 : 100;
	return g_choices[(isa & KAOS_ISA_V) != 0];
}

long sum(const long* v, size_t n) __attribute__((ifunc("resolve_sum")));

int main(void)
{
	long v[100], want = 0;
	Sum* const volatile f = sum;
	int i, ok;

	for (i = 0; i < 100; i++) {
		v[i] = i * 1000003L;
		want += v[i];
	}
	ok = sum(v, 100) == want && f(v, 100) == want && g_asked >= 1 && g_asked < 100;
	printf("ifunc: vector=%s selftest=%s\n", g_vector ? "yes" : "no", ok ? "ok" : "FAIL");
	return !ok;
}
