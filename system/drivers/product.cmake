# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The drivers of the product's boot image: its table (LLD-05.3 §4) is of their manifests. The images
# and the test drivertable.tree read this one list.
set(KAOS_PRODUCT_DRIVERS goldfish_rtc virtio_rng uart16550 virtio_block virtio_net)
list(TRANSFORM KAOS_PRODUCT_DRIVERS PREPEND ${CMAKE_CURRENT_LIST_DIR}/ OUTPUT_VARIABLE KAOS_PRODUCT_MANIFESTS)
list(TRANSFORM KAOS_PRODUCT_MANIFESTS APPEND /manifest)
