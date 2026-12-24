/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The images of rld_test, all in one file: IMAGE says which. They are never run: the test reads the
 * words the linker wrote into them, and is called where they would be. A word that a test looks at
 * is a pointer in the image's data.
 */
#define CAT(a, b) a##b
#define NAME(a, b) CAT(a, b)
#define USE __attribute__((used, retain))

typedef unsigned long word;

#define INIT(name)                                                                                 \
	static void name##_init(void)                                                                  \
	{                                                                                              \
	}                                                                                              \
	static void name##_fini(void)                                                                  \
	{                                                                                              \
	}                                                                                              \
	USE __attribute__((section(".init_array"))) static void (*const name##_i)(void) = name##_init; \
	USE __attribute__((section(".fini_array"))) static void (*const name##_f)(void) = name##_fini; \
	void (*const NAME(name, _init_at))(void) = name##_init;                                        \
	void (*const NAME(name, _fini_at))(void) = name##_fini;

#if defined(IMAGE_prog) /* needs a, b, in this order */
extern int who, only_c, versioned;
__attribute__((weak)) extern int nowhere;
int in_prog = 1;
int* p_who = &who;
int* p_only_c = &only_c;
int* p_nowhere = &nowhere;
int* p_versioned = &versioned;
/* prog.lds puts this before the thread-local block, whose start is then not on its own alignment.
 */
USE __attribute__((section(".ctors"))) char pad[24] = {1};
__thread char t_first = 1;
__thread __attribute__((aligned(64))) int t_prog;
extern __thread int t_a __attribute__((tls_model("initial-exec")));
/* The linker's own idea of t_prog's distance from tp, in two instructions the test decodes. */
__asm__(".option push\n.option norvc\n.globl prog_tls\nprog_tls:\n"
        "lui a0, %tprel_hi(t_prog)\naddi a0, a0, %tprel_lo(t_prog)\nret\n.option pop");
int* prog_tls_a(void)
{
	return &t_a;
}
INIT(prog)
void _start(void)
{
}

#elif defined(IMAGE_a) /* needs c */
extern int who, in_prog;
int only_a;
int* a_who = &who;
int* a_prog = &in_prog;
__thread __attribute__((aligned(256))) int t_a = 0x0a;
INIT(a)

#elif defined(IMAGE_b)
int who = 'b';
__thread char t_b[5] = "bbbb";
INIT(b)

#elif defined(IMAGE_c) /* needs a: a circle */
int who = 'c';
int only_c = 'c';
extern int only_a;
int* c_a = &only_a;
int* c_only = &only_c;
__thread __attribute__((aligned(32))) int t_c[3] = {1, 2, 3};
INIT(c)

#elif defined(IMAGE_v) /* `versioned` in ONE and TWO; the program was linked with TWO */
int v_one = 1, v_two = 2;
__asm__(".symver v_one, versioned@ONE");
__asm__(".symver v_two, versioned@@TWO");
__thread long t_v = 5;

#elif defined(IMAGE_v1) /* an older v, without TWO */
int v_one = 1;
__asm__(".symver v_one, versioned@@ONE");

#elif defined(IMAGE_addon) /* needs helper; also what the program has */
extern int in_prog, in_helper;
static int hidden_answer(void)
{
	return 1;
}
USE static void* choose(void)
{
	return hidden_answer;
}
extern int chosen(void);
__asm__(".globl chosen\n.type chosen, @gnu_indirect_function\n.set chosen, choose");
int* add_prog = &in_prog;
int* add_helper = &in_helper;
int (*add_chosen)(void) = chosen;
int (*add_hidden)(void) = hidden_answer;
int in_addon = 3;
__thread int t_addon = 77;
__thread int* t_pointer = &in_addon;
int* addon_tls(void)
{
	return &t_addon;
}
INIT(addon)

#elif defined(IMAGE_kit) /* a symbol for the system's own programs */
int in_kit = 1;

#elif defined(IMAGE_user)
extern int in_kit;
int* user_kit = &in_kit;

#elif defined(IMAGE_helper)
int in_helper = 4;
__thread int t_helper[1000] = {9};
INIT(helper)

#elif defined(IMAGE_fixed) /* thread-local by initial-exec: needs the surplus */
__thread __attribute__((tls_model("initial-exec"))) int t_fixed[100] = {6};
int* fixed_tls(void)
{
	return t_fixed;
}

#elif defined(IMAGE_large) /* more than the surplus has */
__thread __attribute__((tls_model("initial-exec"))) int t_large[600];
int* large_tls(void)
{
	return t_large;
}

#elif defined(IMAGE_broken) /* needs a symbol nobody has */
extern int missing_symbol;
int* p_missing = &missing_symbol;

#elif defined(IMAGE_orphan) /* needs a library nobody has */
extern int in_ghost;
int* p_ghost = &in_ghost;

#elif defined(IMAGE_self) /* the loader, whose calls the others need */
void* __tls_get_addr(void* index)
{
	return index;
}

#elif defined(IMAGE_ghost)
int in_ghost;
int missing_symbol;
#endif
