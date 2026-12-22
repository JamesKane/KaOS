# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# What the QEMU tests' boot images are made of (LLD-12.6 §4.5): paths in a manifest are relative
# to this sub-build's output tree.
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/hello.txt ${CMAKE_BINARY_DIR}/files/hello.txt COPYONLY)
