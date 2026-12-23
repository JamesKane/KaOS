/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* What a driver says to the drivers it needs, and the device_manager for it (LLD-05.8 §2, §3). */
#ifndef KAOS_DEVICES_PROVIDER_H
#define KAOS_DEVICES_PROVIDER_H

enum {
	/* Kinds of input. */
	KAOS_INPUT_REGULATOR = 1,
	KAOS_INPUT_DOMAIN = 2,
	KAOS_INPUT_PINS = 3,
	KAOS_INPUT_CLOCK = 4,
	KAOS_INPUT_RESET = 5,
	KAOS_INPUT_GPIO = 6,
	KAOS_INPUT_FIELD = 7,
	KAOS_INPUT_I2C = 8,
	KAOS_INPUT_NVMEM = 9,

	/* A GPIO input's third cell. */
	KAOS_GPIO_ACTIVE_LOW = 1 << 0,
	KAOS_GPIO_SUPPLY = 1 << 16,
	KAOS_GPIO_EVENT = 1 << 17,

	/* What else a driver may provide, as bits of a manifest's `provides`; the kinds are bits too.
	 */
	KAOS_PROVIDES_TIME = 1 << 16,
	KAOS_PROVIDES_POWER_OFF = 1 << 17,
	KAOS_PROVIDES_RESET = 1 << 18,

	/* From the manager. */
	KAOS_PROVIDER_FEED = 32,
	KAOS_PROVIDER_POWER = 44,
	KAOS_PROVIDER_TIME = 45,
	/* From a peer; word 0 is the item. */
	KAOS_PROVIDER_RATE = 36,
	KAOS_PROVIDER_VOLTAGE = 37,
	KAOS_PROVIDER_SWITCH = 38,
	KAOS_PROVIDER_PINS = 39,
	KAOS_PROVIDER_FIELD = 40,
	KAOS_PROVIDER_GPIO = 41,
	KAOS_PROVIDER_TRANSFER = 42,
	KAOS_PROVIDER_UNLOCK = 46,

	/* FEED's word 1, and the items after it: two words each. */
	KAOS_FEED_ADOPT = 1 << 0,
	KAOS_FEED_MORE = 1 << 1,
	KAOS_FEED_ITEMS = 14,     /* in one message */
	KAOS_FEED_ITEMS_MAX = 32, /* of one feed */

	/* An item's word 0: bits 0-31 cell 0. */
	KAOS_ITEM_KIND_SHIFT = 32,
	KAOS_ITEM_INSTANCE_SHIFT = 40,
	KAOS_ITEM_CELLS_SHIFT = 48,

	KAOS_POWER_OFF = 0, /* POWER's word 0 */
	KAOS_POWER_RESET = 1,

	KAOS_GPIO_GET = 0, /* GPIO's word 1 */
	KAOS_GPIO_SET = 1,
	KAOS_GPIO_INPUT = 2,
	KAOS_GPIO_OUTPUT = 3,
	KAOS_GPIO_EVENTS = 4,
};

#endif /* KAOS_DEVICES_PROVIDER_H */
