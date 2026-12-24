# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# Programs for the shell.
set(CMAKE_SKIP_RPATH ON)
add_executable(hey hey/main.cpp hey/parse.cpp hey/ref.cpp hey/run.cpp)
target_compile_options(hey PRIVATE -Wall -Wextra -Werror -O2 -ffile-prefix-map=${KAOS_SRC}=/kaos)
target_link_libraries(hey PRIVATE be)
set_target_properties(hey PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/files)
