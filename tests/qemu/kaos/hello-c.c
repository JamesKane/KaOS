/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* The first C program (LLD-10.5 §8 `hello`): its arguments, its environment, malloc, stdio,
 * atexit. */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void at_end(void)
{
	puts("hello-c: atexit");
}

int main(int argc, char** argv)
{
	const char* const test = getenv("KAOS_TEST");
	char* text = malloc(100000);
	int i;

	if (text == NULL || atexit(at_end) != 0) {
		return 2;
	}
	memset(text, 'x', 100000);
	snprintf(text, 100, "%d arguments, KAOS_TEST=%s, sqrt(2)=%.6f", argc,
	         test != NULL ? test : "(none)", sqrt((double)(argc - 1)));
	printf("hello-c: %s\n", text);
	for (i = 0; i < argc; i++) {
		printf("hello-c: argv[%d]=%s\n", i, argv[i]);
	}
	free(text);
	errno = 0;
	if (fopen("/no/such/file", "r") != NULL || errno == 0) {
		return 3;
	}
	fprintf(stderr, "hello-c: stderr: %s\n", strerror(ENOENT));
	return time(NULL) == (time_t)-1 ? 4 : 0;
}
