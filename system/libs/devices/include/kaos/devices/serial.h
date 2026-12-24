/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * Serial ports, class 3 (LLD-05.4 §3): the ops of KAOS_DEV_CONTROL, and a line's format. A port has
 * one reader: the first session that reads, until it is closed. A write of up to KAOS_SERIAL_WHOLE
 * bytes is taken whole or not at all, and nobody else's bytes come between its own.
 */
#ifndef KAOS_DEVICES_SERIAL_H
#define KAOS_DEVICES_SERIAL_H

#include <stdint.h>

enum {
	KAOS_SERIAL_GET_LINE = 0x30001,    /* out: kaos_serial_line */
	KAOS_SERIAL_SET_LINE = 0x30002,    /* in: kaos_serial_line; out: the same, as it is now */
	KAOS_SERIAL_GET_SIGNALS = 0x30003, /* out: u32 KAOS_SERIAL_DTR... */
	KAOS_SERIAL_SET_SIGNALS = 0x30004, /* in: u32 which, u32 values; DTR and RTS */
	KAOS_SERIAL_BREAK = 0x30005,       /* in: u32 on or off */
	KAOS_SERIAL_DRAIN = 0x30006,       /* WOULD_BLOCK while bytes wait to go out */
	KAOS_SERIAL_FLUSH = 0x30007,       /* in: u32 KAOS_SERIAL_INPUT, OUTPUT */
	KAOS_SERIAL_ERRORS = 0x30008,      /* out: kaos_serial_errors, since the driver's start */
};
enum {
	KAOS_SERIAL_DTR = 1 << 0,
	KAOS_SERIAL_RTS = 1 << 1,
	KAOS_SERIAL_CTS = 1 << 2,
	KAOS_SERIAL_DSR = 1 << 3,
	KAOS_SERIAL_DCD = 1 << 4,
	KAOS_SERIAL_RI = 1 << 5,

	KAOS_SERIAL_INPUT = 1 << 0,
	KAOS_SERIAL_OUTPUT = 1 << 1,

	KAOS_SERIAL_NO_PARITY = 0,
	KAOS_SERIAL_ODD = 1,
	KAOS_SERIAL_EVEN = 2,

	KAOS_SERIAL_RTS_CTS = 1 << 0, /* flow */
	KAOS_SERIAL_XON_XOFF = 1 << 1,

	KAOS_SERIAL_WHOLE = 224,
};

struct kaos_serial_line {
	uint32_t baud;     /* what is asked for; an answer has the real one, 0: not known */
	uint8_t data_bits; /* 5 to 8 */
	uint8_t stop_bits; /* 1 or 2 */
	uint8_t parity;
	uint8_t flow;
	uint32_t reserved[2]; /* 0 */
};
struct kaos_serial_errors {
	uint32_t overrun, parity, framing, breaks; /* as the chip tells them */
	uint32_t dropped;                          /* nobody read, and the buffer was full */
};

#ifdef __cplusplus
static_assert(sizeof(struct kaos_serial_line) == 16 && sizeof(struct kaos_serial_errors) == 20);
#endif

#endif
