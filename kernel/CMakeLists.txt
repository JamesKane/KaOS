# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The kernel images (LLD-12.6 §4.2, §4.4), included by the kernel-rv64 sub-build: kernel.elf,
# kernel.debug and Image (KAOS_DEBUG=1, -O1), and kernel-release.elf, kernel-release.debug and
# Image-release (KAOS_DEBUG=0, -O2), from the same sources. Then the checks on them
# (LLD-01.1 §8, LLD-12.6 §4.6).
set(R ${KAOS_SRC}/kernel/crucible/rv64)

set(KAOS_KERNEL_SOURCES
  ${R}/entry.S
  ${R}/early.cpp
  ${R}/boot.cpp
  ${R}/cache.cpp
  ${R}/kmem.cpp
  ${R}/trap.S
  ${R}/context.S
  ${R}/usercopy.S
  ${R}/trap.cpp
  ${R}/kspace.cpp
  ${R}/console.cpp
  ${R}/trap_selftest.cpp
  ${R}/utest.S
  ${KAOS_SRC}/kernel/core/libc/string.cpp)

# The string functions must not be compiled back into calls to themselves.
set_source_files_properties(${KAOS_SRC}/kernel/core/libc/string.cpp PROPERTIES COMPILE_OPTIONS "-fno-builtin")

# The code that runs at the load address (.text.head, .text.boot): no stack protector, no jump
# tables, -O2 in both flavours (LLD-01.1 §4.2).
set(KAOS_BOOT_SOURCES ${R}/entry.S ${R}/early.cpp)
set_source_files_properties(${KAOS_BOOT_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-fno-stack-protector;-fno-jump-tables;-O2")

find_program(KAOS_OBJCOPY llvm-objcopy HINTS ${KAOS_LLVM_ROOT}/bin REQUIRED)
find_program(KAOS_READELF llvm-readelf HINTS ${KAOS_LLVM_ROOT}/bin REQUIRED)
find_program(KAOS_NM llvm-nm HINTS ${KAOS_LLVM_ROOT}/bin REQUIRED)
find_program(KAOS_OBJDUMP llvm-objdump HINTS ${KAOS_LLVM_ROOT}/bin REQUIRED)

# kaos_kernel_flavour(<target> <elf stem> <image name> <debug 0|1> <-O> <trap flaws 0|1>)
function(kaos_kernel_flavour target stem image debug opt flaws)
  set(ld ${CMAKE_CURRENT_BINARY_DIR}/${stem}.ld)
  add_custom_command(OUTPUT ${ld}
    COMMAND ${CMAKE_C_COMPILER} -E -P -x c -DKAOS_DEBUG=${debug} ${R}/kernel.ld.in -o ${ld}
    DEPENDS ${R}/kernel.ld.in
    COMMENT "Preprocessing the linker script (KAOS_DEBUG=${debug})"
    VERBATIM)
  add_custom_target(${target}_ld DEPENDS ${ld})

  add_executable(${target} ${KAOS_KERNEL_SOURCES})
  add_dependencies(${target} ${target}_ld)
  set_target_properties(${target} PROPERTIES OUTPUT_NAME ${stem} SUFFIX ".elf" LINK_DEPENDS ${ld})
  target_include_directories(${target} PRIVATE
    ${KAOS_SRC}/kernel/include ${KAOS_SRC}/kernel/core ${KAOS_SRC}/kernel ${R}
    ${KAOS_SRC}/lib/memory/include ${KAOS_SRC}/lib/sync/include ${KAOS_SRC}/lib/fdt/include)
  target_link_libraries(${target} PRIVATE kaos_boot_facts)
  target_compile_definitions(${target} PRIVATE KAOS_DEBUG=${debug} KAOS_CRUCIBLE_DIR=crucible/rv64
    KAOS_TRAP_FLAWS=${flaws} KAOS_VERSION_STR="${KAOS_VERSION}")
  target_compile_options(${target} PRIVATE ${opt})
  target_link_options(${target} PRIVATE
    -Wl,-T,${ld} -Wl,--gc-sections -Wl,--no-undefined -Wl,--error-unresolved-symbols
    -Wl,--emit-relocs -Wl,-z,max-page-size=4096 -Wl,--orphan-handling=error
    -Wl,--sort-section=name)
  set(dir ${CMAKE_CURRENT_BINARY_DIR})
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${KAOS_OBJCOPY} --only-keep-debug $<TARGET_FILE:${target}> ${dir}/${stem}.debug
    COMMAND ${KAOS_OBJCOPY} --strip-debug --add-gnu-debuglink=${dir}/${stem}.debug
            $<TARGET_FILE:${target}> ${dir}/${stem}.stripped.elf
    COMMAND ${KAOS_OBJCOPY} -O binary ${dir}/${stem}.stripped.elf ${dir}/${image}
    BYPRODUCTS ${dir}/${stem}.debug ${dir}/${stem}.stripped.elf ${dir}/${image}
    COMMENT "Splitting ${stem}.elf into ${stem}.debug and ${image}"
    VERBATIM)
endfunction()

kaos_kernel_flavour(kaos_kernel kernel Image 1 -O1 0)
kaos_kernel_flavour(kaos_kernel_release kernel-release Image-release 0 -O2 0)
# The trap test's controls (LLD-01.2 §8): the debug kernel with flaw points that `kaos.flaw=<n>`
# turns on. Never shipped, never checked as an image.
kaos_kernel_flavour(kaos_kernel_flaw kernel-flaw Image-flaw 1 -O1 1)

# ---- The checks on the images (LLD-01.1 §8, LLD-12.6 §4.6) ----
set(F ${KAOS_SRC}/tools/fixtures)
set(C ${KAOS_SRC}/tools/check)
set(K ${CMAKE_CURRENT_BINARY_DIR})

# The control fixtures, compiled with the kernel's flags (object only: they are scanned, not
# linked).
add_library(fixture_jump_table OBJECT ${F}/check-boot-relocs/jump-table/early.cpp)
target_compile_options(fixture_jump_table PRIVATE -O2 -fjump-tables -fno-stack-protector)
add_library(fixture_dynrel_ctor OBJECT ${F}/check-no-dynrel/ctor/a.cpp)
add_library(fixture_symbols_alloc OBJECT ${F}/check-kernel-symbols/alloc/a.cpp)
add_library(fixture_symbols_ctor OBJECT ${F}/check-kernel-symbols/ctor/a.cpp)

foreach(flavour IN ITEMS "kernel;Image" "kernel-release;Image-release")
  list(GET flavour 0 stem)
  list(GET flavour 1 image)
  kaos_add_check(check-image.${stem}
    COMMAND ${Python3_EXECUTABLE} ${C}/check-image --image ${K}/${image} --elf ${K}/${stem}.elf
    CONTROL ${Python3_EXECUTABLE} ${C}/check-image --image ${K}/${image} --elf ${K}/${stem}.elf --control
    CONTROL_REASON "FAIL ${image}: magic2 is 0x5435372, want 0x5435352")
endforeach()

kaos_add_check(check-boot-relocs
  COMMAND ${Python3_EXECUTABLE} ${C}/check-boot-relocs ${K}/kernel.elf ${K}/kernel-release.elf
  CONTROL ${Python3_EXECUTABLE} ${C}/check-boot-relocs $<TARGET_OBJECTS:fixture_jump_table>
  CONTROL_REASON "FAIL early.cpp.obj: absolute relocation R_RISCV_64 in .rodata.* in .text.boot")

kaos_add_check(check-no-dynrel
  COMMAND ${Python3_EXECUTABLE} ${C}/check-no-dynrel --elf ${K}/kernel.elf --elf ${K}/kernel-release.elf
          --objects ${K}/CMakeFiles/kaos_kernel.dir --objects ${K}/CMakeFiles/kaos_kernel_release.dir
  CONTROL ${Python3_EXECUTABLE} ${C}/check-no-dynrel --objects $<TARGET_OBJECTS:fixture_dynrel_ctor>
  CONTROL_REASON "FAIL a.cpp.obj: has input section .init_array")

kaos_add_check(check-kernel-symbols
  COMMAND ${Python3_EXECUTABLE} ${C}/check-kernel-symbols --elf ${K}/kernel.elf --elf ${K}/kernel-release.elf
  CONTROL ${Python3_EXECUTABLE} ${C}/check-kernel-symbols --object $<TARGET_OBJECTS:fixture_symbols_alloc>
  CONTROL_REASON "FAIL a.cpp.obj: references forbidden symbol _Znwm")
add_test(NAME check-kernel-symbols.control-ctor
  COMMAND ${Python3_EXECUTABLE} ${C}/check-kernel-symbols --object $<TARGET_OBJECTS:fixture_symbols_ctor>)
set_tests_properties(check-kernel-symbols.control-ctor PROPERTIES LABELS check
  PASS_REGULAR_EXPRESSION "FAIL a.cpp.obj: has forbidden section .init_array")

# ---- The entry on QEMU, until M1.done's boot-qemu-1 (LLD-01.1 §8) through tools/qemu-run ----
# kernel_main prints where it runs and parks; the test stops QEMU after a few seconds.
find_program(KAOS_QEMU qemu-system-riscv64)
find_program(KAOS_TIMEOUT timeout)
file(STRINGS ${KAOS_SRC}/tools/versions.txt opensbi REGEX "^opensbi-qemu-path ")
string(REGEX REPLACE "^opensbi-qemu-path +" "" opensbi "${opensbi}")
if(KAOS_QEMU AND KAOS_TIMEOUT)
  foreach(flavour IN ITEMS "debug;Image" "release;Image-release")
    list(GET flavour 0 name)
    list(GET flavour 1 image)
    add_test(NAME kernel.entry-qemu.${name}
      COMMAND ${KAOS_TIMEOUT} 5 ${KAOS_QEMU} -M virt -smp 1 -m 256M -nographic -bios ${opensbi}
              -kernel ${K}/${image})
    set_tests_properties(kernel.entry-qemu.${name} PROPERTIES LABELS qemu
      PASS_REGULAR_EXPRESSION "KaOS entry: upper half pc=0xffffffff8[0-9a-f]+ hart=0x0+ load_pa=0x0+80200000 dtb_pa=0x[0-9a-f]+ dtb_va=0xffffffff[0-9a-f]+ dtb_magic=0x00000000d00dfeed lottery=0x0+1")
  endforeach()
  # Boot steps 2-9 (M1.ktables): the direct map, the blob copy and the frame table, checked by
  # kernel_main's self-test, under Sv39 at 3000 MiB (whole and partial gigabytes) and Sv48.
  foreach(run IN ITEMS "debug;Image;sv39;-m;3000M" "release;Image-release;sv39;-m;3000M"
                       "debug-sv48;Image;sv48;-m;3000M;-append;kaos.vm=sv48")
    list(POP_FRONT run name image mode)
    add_test(NAME kernel.memory-qemu.${name}
      COMMAND ${KAOS_TIMEOUT} 8 ${KAOS_QEMU} -M virt -smp 1 -nographic -bios ${opensbi}
              -kernel ${K}/${image} ${run})
    set_tests_properties(kernel.memory-qemu.${name} PROPERTIES LABELS qemu
      PASS_REGULAR_EXPRESSION "KaOS memory: ${mode} dmap=0x[0-9a-f]+ dmap_pa=0x0+80000000 ranges=0x0+1 dmap_bytes=0x0+bb7a0000 .* copy_magic=0x0+d00dfeed selftest=ok"
      FAIL_REGULAR_EXPRESSION "PANIC")
  endforeach()
  # The trap path (M2.trap): utest.S in U-mode, FP, vector at VLEN 256 and 1024 (one external
  # area), Svpbmt on, then the kernel stack overflow (LLD-01.2 §8).
  set(vec256 -cpu rv64,v=true,vlen=256,svpbmt=true)
  set(vec1024 -cpu rv64,v=true,vlen=1024)
  foreach(run IN ITEMS "debug;Image;none;0x0+;0" "release;Image-release;none;0x0+;0"
                       "vec256;Image;ok;0x0+20;1;${vec256}" "vec1024;Image-release;ok;0x0+80;0;${vec1024}")
    list(POP_FRONT run name image vec vlenb svpbmt)
    add_test(NAME kernel.trap-qemu.${name}
      COMMAND ${KAOS_TIMEOUT} 8 ${KAOS_QEMU} -M virt -smp 1 -m 256M -nographic -bios ${opensbi}
              -kernel ${K}/${image} ${run})
    set_tests_properties(kernel.trap-qemu.${name} PROPERTIES LABELS qemu
      PASS_REGULAR_EXPRESSION "KaOS trap: user=ok fp=ok vec=${vec} copy=ok guard=ok vlenb=${vlenb} cbom=0x0+40 cboz=0x0+40 ucbo=11 svpbmt=${svpbmt} selftest=ok"
      FAIL_REGULAR_EXPRESSION "PANIC|FAIL")
  endforeach()
  add_test(NAME kernel.trap-qemu.kstack
    COMMAND ${KAOS_TIMEOUT} 8 ${KAOS_QEMU} -M virt -smp 1 -m 256M -nographic -bios ${opensbi}
            -kernel ${K}/Image-flaw -append kaos.test=kstack)
  set_tests_properties(kernel.trap-qemu.kstack PROPERTIES LABELS qemu
    PASS_REGULAR_EXPRESSION "PANIC kernel stack overflow sepc=0xffffffff8[0-9a-f]+")
  # The controls: each flaw must produce its named failure. Fields: flaw, reason, more of the
  # command line ("-" for none), then QEMU's extra arguments.
  foreach(ctl IN ITEMS
      "1;selftest=FAIL full-exit-x 0x0+9;-"
      "2;selftest=FAIL short-exit-x 0x0+9;-"
      "3;selftest=FAIL fp-initial-f 0x0+;-"
      "4;PANIC kernel trap scause=0x0+d;-"
      "5;PANIC kernel trap scause=0x0+3;kaos.test=kstack"
      "6;selftest=FAIL vec-restore-vl 0x0000000000000000;-;${vec256}"
      "7;selftest=FAIL save-on-dirty 0x0+3e8;-")
    list(POP_FRONT ctl n reason extra)
    set(append "kaos.flaw=${n}")
    if(NOT extra STREQUAL "-")
      string(APPEND append " ${extra}")
    endif()
    add_test(NAME kernel.trap-qemu.control-${n}
      COMMAND ${KAOS_TIMEOUT} 8 ${KAOS_QEMU} -M virt -smp 1 -m 256M -nographic -bios ${opensbi}
              -kernel ${K}/Image-flaw -append ${append} ${ctl})
    set_tests_properties(kernel.trap-qemu.control-${n} PROPERTIES LABELS qemu
      PASS_REGULAR_EXPRESSION "${reason}")
  endforeach()
endif()

# ---- Atomics and barriers (LLD-01.3 §4.4, §8.3) ----
# check-atomics on the images and the RV64 lib/ archive; its controls are the three fixtures.
set(llvm_bin ${KAOS_LLVM_ROOT}/bin)
add_library(fixture_atomics_narrow OBJECT ${F}/check-atomics/narrow/a.cpp)
add_library(fixture_atomics_unconstrained OBJECT ${F}/check-atomics/unconstrained/a.S)
add_library(fixture_atomics_wide OBJECT ${F}/check-atomics/wide/a.cpp)
target_compile_options(fixture_atomics_wide PRIVATE -Wno-atomic-alignment)
kaos_add_check(check-atomics
  COMMAND ${Python3_EXECUTABLE} ${C}/check-atomics --llvm ${llvm_bin}
          ${K}/kernel.elf ${K}/kernel-release.elf $<TARGET_FILE:kaos_boot_facts>
  CONTROL ${Python3_EXECUTABLE} ${C}/check-atomics --llvm ${llvm_bin} $<TARGET_OBJECTS:fixture_atomics_narrow>
  CONTROL_REASON "FAIL a.cpp.obj: .*fetch_add.*: lr.w[.a-z]* at 0x[0-9a-f]+ outside the allowed symbols \\(rule 2\\)")
add_test(NAME check-atomics.control-unconstrained
  COMMAND ${Python3_EXECUTABLE} ${C}/check-atomics --llvm ${llvm_bin}
          --allow ${F}/check-atomics/unconstrained/allow.txt $<TARGET_OBJECTS:fixture_atomics_unconstrained>)
set_tests_properties(check-atomics.control-unconstrained PROPERTIES LABELS check
  PASS_REGULAR_EXPRESSION "fixture_unconstrained: '(c.)?ld' at 0x[0-9a-f]+ inside the lr/sc window")
add_test(NAME check-atomics.control-wide
  COMMAND ${Python3_EXECUTABLE} ${C}/check-atomics --llvm ${llvm_bin} $<TARGET_OBJECTS:fixture_atomics_wide>)
set_tests_properties(check-atomics.control-wide PROPERTIES LABELS check
  PASS_REGULAR_EXPRESSION "FAIL a.cpp.obj: calls __atomic_fetch_add_16 \\(not lock-free; rule 4\\)")

# codegen-atomics: LLD-01.3's tables against the pinned compiler and the kernel's flags.
kaos_add_check(check-codegen
  COMMAND ${Python3_EXECUTABLE} ${C}/check-codegen --flags ${CMAKE_BINARY_DIR}/kernel-cxx-flags.txt
          --work ${K}/codegen
  CONTROL ${Python3_EXECUTABLE} ${C}/check-codegen --flags ${CMAKE_BINARY_DIR}/kernel-cxx-flags.txt
          --work ${K}/codegen --control
  CONTROL_REASON "FAIL atomics-control.table:[0-9]+: load_acquire \\(base -O1\\) is 'ld; fence r, rw', want 'ld; fence rw, rw'")
