# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The `host` sub-build (LLD-12.6 §4.1): the libraries built for the host, the model checker,
# its own tests and the model tests. Driven by the superbuild with toolchain-host.cmake; reads
# the source tree at KAOS_SRC.
cmake_minimum_required(VERSION 3.28)
project(KaOS-host LANGUAGES C CXX ASM)

if(NOT KAOS_SRC)
  message(FATAL_ERROR "The host sub-build is driven by the top-level CMakeLists.txt (KAOS_SRC unset)")
endif()
if(NOT EXISTS "${KAOS_LLVM_ROOT}/include/c++/v1/__config")
  message(FATAL_ERROR "The pinned LLVM's libc++ is not installed under ${KAOS_LLVM_ROOT}/include/c++/v1 "
                      "(Fedora: libcxx-devel libcxxabi-devel; LLD-12.6 §2.1)")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-ffile-prefix-map=${CMAKE_BINARY_DIR}=/kaos-build)

set(KAOS_HOST_SANITIZE "" CACHE STRING "Sanitizers for the host build: address;undefined, or thread")
if(KAOS_HOST_SANITIZE)
  list(JOIN KAOS_HOST_SANITIZE "," san)
  add_compile_options(-fsanitize=${san} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${san})
endif()

if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  message(FATAL_ERROR "lib/check has a fiber switch for x86-64 hosts only so far (LLD-02.8 §4.1)")
endif()

enable_testing()
include(${KAOS_SRC}/cmake/KaosCommon.cmake)
include(${KAOS_SRC}/cmake/KaosModel.cmake)
set(S ${KAOS_SRC})

# Regime K libraries: header-only templates over a world.
add_library(kaos_abi INTERFACE)
target_include_directories(kaos_abi INTERFACE ${S}/kernel/include)
add_library(kaos_sync INTERFACE)
target_include_directories(kaos_sync INTERFACE ${S}/lib/sync/include ${S}/lib/sync/host/include)
add_library(kaos_ring INTERFACE)
target_include_directories(kaos_ring INTERFACE ${S}/lib/ring/include)
target_link_libraries(kaos_ring INTERFACE kaos_sync kaos_abi)
add_library(kaos_pipe INTERFACE)
target_include_directories(kaos_pipe INTERFACE ${S}/lib/pipe/include)
target_link_libraries(kaos_pipe INTERFACE kaos_sync)
add_library(kaos_object INTERFACE)
target_include_directories(kaos_object INTERFACE ${S}/lib/object/include)
target_link_libraries(kaos_object INTERFACE kaos_sync kaos_abi)
add_library(kaos_hwlife INTERFACE)
target_include_directories(kaos_hwlife INTERFACE ${S}/lib/hwlife/include)
target_link_libraries(kaos_hwlife INTERFACE kaos_object)

# Regime H: the checker.
add_library(kaos_check STATIC
  ${S}/lib/check/src/checker.cpp ${S}/lib/check/src/fiber.cpp ${S}/lib/check/src/fingerprint_set.cpp
  ${S}/lib/check/src/fiber_x86_64.S)
target_include_directories(kaos_check PUBLIC ${S}/lib/check/include)
target_link_libraries(kaos_check PUBLIC kaos_sync)

# The checker's own tests (LLD-02.8 §8.3): fibers, the visited set, replay; and determinism.
add_executable(check_unit ${S}/lib/check/tests/check_unit.cpp)
target_link_libraries(check_unit PRIVATE kaos_check)
target_include_directories(check_unit PRIVATE ${S}/lib/check/src)
kaos_model_launcher(check_launch "${KAOS_MODEL_MEMORY_MAX}")
file(STRINGS ${S}/lib/check/tests/check_unit.cpp check_lines REGEX "^    {\"[a-z.-]+\", &")
foreach(line IN LISTS check_lines)
  string(REGEX REPLACE "^    {\"([a-z.-]+)\".*" "check.\\1" name "${line}")
  string(REGEX REPLACE "^check\\." "" arg "${name}")
  add_test(NAME ${name} COMMAND ${check_launch} $<TARGET_FILE:check_unit> ${arg})
  set_tests_properties(${name} PROPERTIES LABELS check-unit)
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${S}/lib/check/tests/check_unit.cpp)

kaos_add_model(check_litmus LITMUS SOURCES ${S}/lib/check/litmus/litmus.cpp)
kaos_add_model(model_s1 SOURCES ${S}/tests/model/ring/s1.cpp LIBS kaos_ring
  FLAWS s1.r7-no-deadline.control
        s1.full-1slot.flaw.no-producer-fence s1.full-1slot.flaw.no-consumer-fence
        s1.full-1slot.flaw.no-recheck s1.full-1slot.flaw.relaxed-publish
        s1.full-1slot.flaw.relaxed-cursor-load
        s1.consumer-only-4slot.flaw.no-producer-fence s1.consumer-only-4slot.flaw.no-consumer-fence
        s1.consumer-only-4slot.flaw.no-recheck
        s1.wide-16byte-plain.flaw.relaxed-publish s1.wide-16byte-plain.flaw.relaxed-cursor-load
        s1.hostile.flaw.no-bound-check
  TIMEOUT 10)  # 3x the last recorded time (2026-12-21, plain: all under 0.3 s), 10 s at least
add_test(NAME check.determinism
  COMMAND ${CMAKE_COMMAND} "-DLAUNCH=${check_launch}" -DEXE=$<TARGET_FILE:model_s1>
          -DCASE=s1.full-1slot -P ${S}/lib/check/tests/same_twice.cmake)
set_tests_properties(check.determinism PROPERTIES LABELS check-unit)
# s2.counted.flaw.free-ignoring-pins needs 2.25 M states to be caught: model-full (§8.4).
kaos_add_model(model_s2 SOURCES ${S}/tests/model/object/s2.cpp LIBS kaos_object
  FLAWS s2.counted.flaw.check-then-count s2.counted.flaw.free-ignoring-pins
        s2.locked.flaw.free-ignoring-pins s2.locked.flaw.uncounted-pins
        s2.counted.flaw.drain-in-part1 s2.locked.flaw.drain-in-part1
        s2.counted.flaw.skip-part2-on-last-unpin s2.counted.flaw.plain-claim-flag
        s2.counted.flaw.resume-by-index s2.locked.flaw.resume-by-index
        s2.d8-retire.flaw.never-retire s2.d8-overflow.flaw.no-pin-guard
        s2.d8-overflow.flaw.short-headroom s2.two-deaths.flaw.equality-claim
        s2.two-deaths.flaw.plain-claim-flag s2.scrub.flaw.scrub-in-part1
        s2.weak.flaw.relaxed-create s2.weak.flaw.relaxed-pin-acquire
  FULL_ONLY s2.counted.flaw.free-ignoring-pins
  # 3x the last recorded time (2026-12-21, plain), 10 s at least
  TIMEOUT 10 s2.two-deaths=18)

# LLD-01.4 §8's ipi.kinds on the core's ipi_post and ipi_collect.
kaos_add_model(model_ipi SOURCES ${S}/tests/model/intc/ipi.cpp LIBS kaos_sync
  FLAWS ipi.kinds.flaw.exchange-then-clear TIMEOUT 10)
target_include_directories(model_ipi PRIVATE ${S}/kernel/core)

# LLD-05.4 §8's device.block on libdriver's look_and_arm.
kaos_add_model(model_bells SOURCES ${S}/tests/model/driver/bells.cpp LIBS kaos_sync
  FLAWS device.block.flaw.no-lock TIMEOUT 10)
target_include_directories(model_bells PRIVATE ${S}/system/libs/driver/include)

# LLD-04.4 §8's models on libroot's sync objects.
kaos_add_model(model_sync SOURCES ${S}/tests/model/sync/sync.cpp LIBS kaos_sync
  FLAWS sync.benaphore.flaw.wake-forgotten sync.sem.flaw.part-lost sync.sem.flaw.jumps-queue
        sync.sem_t.flaw.no-fence sync.table.flaw.freed-twice
        spawn.wait.flaw.looks-late sig.child-vs-wait.flaw.told-first sig.kill-vs-listen.flaw.asks-early
  TIMEOUT 300)
target_include_directories(model_sync PRIVATE ${S}/system/runtime/libroot/os)

# LLD-10.4 §8's models of a pipe.
kaos_add_model(model_pipe SOURCES ${S}/tests/model/pipe/pipe.cpp LIBS kaos_pipe
  FLAWS pipe.order.flaw.copy-unproved pipe.laps.flaw.no-lap-test pipe.sleep.flaw.no-fence
        pipe.two-halves.flaw.gives-back-dumb pipe.eof.flaw.gone-late pipe.kill.flaw.tail-waits
        pipe.kill-unrung.flaw.sleeps-for-ever poll.lost.flaw.no-second-look TIMEOUT 300)
target_include_directories(model_pipe PRIVATE ${S}/system/runtime/libroot/os)

# LLD-04.3 §8's looper.sleep and wait.walk on libbe's loopers.
kaos_add_model(model_loopers SOURCES ${S}/tests/model/kits/loopers.cpp LIBS kaos_sync
  FLAWS looper.sleep.flaw.late looper.sleep.flaw.one-look wait.walk-handed.flaw.blind
        wait.walk-handed.flaw.no-detached TIMEOUT 300)
target_include_directories(model_loopers PRIVATE ${S}/system/kits)

# LLD-01.5 §8's tlb.order and asid.fastpath on core::mm::Tlb.
kaos_add_model(model_tlb SOURCES ${S}/tests/model/mm/tlb.cpp LIBS kaos_core_host_checked
  FLAWS tlb.order.flaw.clear-mark-first tlb.order.flaw.mask-without-fence
        tlb.order.flaw.free-before-flush tlb.order.flaw.table-by-address
        tlb.order.flaw.link-without-release asid.fastpath.flaw.exchange TIMEOUT 60)

# LLD-02.5 §8's models on the kernel's Scheduler and load words.
kaos_add_model(model_sched SOURCES ${S}/tests/model/sched/sched.cpp LIBS kaos_core_host_checked
  FLAWS sched.load-words.flaw.plain-sequence sched.timer-cancel.flaw.unchecked
        sched.timer-cancel.flaw.expire-dead
        sched.early-wake.flaw.ignore-on-core sched.slice-budget.flaw.give-back-blind
        sched.refill-vs-throttle.flaw.throttle-blind TIMEOUT 60)

# LLD-01.8 §4.10's checked build: kernel/core is templates over a platform and a world, so this is
# what its models compile with; the world is each one's own, over kaos::check::CheckedWorld.
add_library(kaos_core_host_checked INTERFACE)
target_include_directories(kaos_core_host_checked INTERFACE ${S}/kernel/core ${S}/kernel
  ${S}/kernel/include ${S}/kernel/crucible/rv64 ${S}/lib/memory/include)
target_compile_definitions(kaos_core_host_checked INTERFACE KAOS_CRUCIBLE_DIR=crucible/host)
target_link_libraries(kaos_core_host_checked INTERFACE kaos_check kaos_hwlife kaos_object kaos_sync)

# LLD-02.2 §8.2's models, LLD-02.3's O-9, LLD-02.8's obj.badge-last-close and
# wait.deadline-vs-wake on the kernel's calls, its object kernel and its scheduler.
kaos_add_model(model_ipc SOURCES ${S}/tests/model/ipc/ipc.cpp LIBS kaos_core_host_checked
  FLAWS ipc.take-vs-expire.flaw.expire-unchecked
        ipc.take-vs-expire.flaw.serial-kept
        ipc.bounded.flaw.expire-unchecked
        ipc.take-vs-kill.flaw.kill-unchecked
        ipc.reply-vs-kill.flaw.revoked-keeps-caps
        ipc.token-unanswered.flaw.token-unchecked
        ipc.dead-enqueue.flaw.dead-unchecked
        ipc.limit-bypass.flaw.kernel-limited
        ipc.badge-notice.flaw.on-refs
        ipc.badge-notice.flaw.session-early
        obj.badge-last-close.flaw.read-apart
        ipc.revoke-vs-call.flaw.revoke-passes
        ipc.revoke-vs-close.flaw.revoke-unmarked
        ipc.revoke-walks.flaw.walk-stays
        ipc.fifo.flaw.lifo
        ipc.wake-before-block.flaw.ignore-on-core
        wait.deadline-vs-wake.flaw.expire-unlocked
        obj.o9.flaw.side-kept
        obj.o9.flaw.ends-on-refs
  SMOKE_BOUND ipc.fifo=1
  TIMEOUT 300)  # the full runs are not yet recorded: a release candidate's

# LLD-02.7 §8's models and LLD-02.2's ipc.k59-read, on the kernel's scheduler.
kaos_add_model(model_dbg SOURCES ${S}/tests/model/dbg/dbg.cpp LIBS kaos_core_host_checked
  FLAWS dbg.stop-vs-waits.flaw.stop-unsettled
        dbg.stop-late-reply.flaw.stop-ends-calls
        dbg.two-holders.flaw.resume-blind
        dbg.kill-parked.flaw.leaves-parked
        dbg.rewind-once.flaw.rewind-blind
        dbg.domain-stop.flaw.resume-alone
        dbg.born-stopped.flaw.stop-early
        dbg.debugger-dies.flaw.record-late
        dbg.frame-read.flaw.ref-trusted
        ipc.k59-read.flaw.frame-unlocked
        dbg.set-fault-wait.flaw.frame-unlocked
  TIMEOUT 300)  # the full runs are not yet recorded: a release candidate's

# LLD-02.9 §8.2's models on the kernel's signals, wait sets, doorbells, address waits and calls.
kaos_add_model(model_wait SOURCES ${S}/tests/model/wait/wait.cpp LIBS kaos_core_host_checked kaos_ring
  FLAWS sig.raise-vs-wait.flaw.bits-unlocked
        sig.two-waiters.flaw.raise-to-all
        ws.post-vs-wait.flaw.wake-forgotten
        ws.watch-vs-raise.flaw.initial-unseen
        ws.watch-vs-raise.flaw.attach-drops
        ws.unwatch-vs-post.flaw.post-unpinned
        ws.source-death.flaw.death-frees
        ws.unwatch-vs-death.flaw.ends-unheld
        ws.copy-fail-requeue.flaw.copy-fail-drops
        db.peer-gone-vs-sleeper.flaw.post-before-gone
        db.late-watch.flaw.gone-unkept
        db.ring-vs-signal-death.flaw.ring-any
        obj.doorbell-last-ringer.flaw.manager-rings
        s1.sticky-bell.flaw.edge
        ring.peer-death.flaw.signal-only
        aw.wait-vs-wake.flaw.compare-unlocked
        aw.wait-vs-unmap.flaw.key-without-gen
        aw.wait-vs-unmap.flaw.space-unlocked
        aw.wake-all-steps.flaw.resume-blind
        ipc.readable-lost.flaw.posted-early
  TIMEOUT 300)  # the full runs are not yet recorded: a release candidate's

# LLD-02.3 §8.2's O-11 to O-13: the ends of domains, on the kernel's reap.
kaos_add_model(model_reap SOURCES ${S}/tests/model/domain/reap.cpp LIBS kaos_core_host_checked
  FLAWS obj.o11.flaw.life-unlocked obj.o11.flaw.linked-unborn obj.o12.flaw.owner-unheld obj.o13.flaw.kick-lost
  TIMEOUT 300)  # not yet recorded: a release candidate's

# LLD-02.6 §8.2's H-3 to H-6, on the kernel's leases.
kaos_add_model(model_hw SOURCES ${S}/tests/model/hw/hw.cpp LIBS kaos_core_host_checked
  FLAWS hw.line.flaw.ack-unmasks hw.line.reuse.flaw.fire-unpinned hw.window.flaw.clear-early
        hw.window.map.flaw.unpinned hw.attach.flaw.loan-unheld hw.attach.sever.flaw.clear-early
        hw.lease-end.flaw.sever-twice hw.lease-end.child.flaw.parent-first
  TIMEOUT 300)  # not yet recorded: a release candidate's

# LLD-02.6 §8.2's H-1 and H-2, spikes S6 and S8, on lib/hwlife.
kaos_add_model(model_quarantine SOURCES ${S}/tests/model/hw/quarantine.cpp LIBS kaos_hwlife
  FLAWS hw.quarantine.flaw.free-at-death hw.quarantine.flaw.stale-stop
        hw.quarantine.flaw.begun-ignored hw.quarantine.flaw.taken-twice
        hw.quarantine.flaw.unacknowledged hw.quarantine.flaw.end-ignored
  SMOKE_BOUND 3 hw.quarantine.early-and-after=2 hw.quarantine.two=2
  TIMEOUT 300)  # not yet recorded: a release candidate's
kaos_add_model(model_supply SOURCES ${S}/tests/model/hw/supply.cpp LIBS kaos_hwlife
  FLAWS hw.supply.flaw.take-unwaited hw.supply.flaw.take-unwaited.bus
        hw.supply.flaw.over-before-take hw.supply.flaw.dependents-skipped
        hw.supply.flaw.dependents-skipped.bus hw.supply.flaw.binds-ending hw.supply.flaw.cut-pinned
        hw.supply.flaw.dependent-unwaited hw.supply.flaw.dependent-unwaited.bus
        hw.supply.flaw.severed-refused hw.supply.flaw.token-late hw.supply.flaw.stop-at-end
  SMOKE_BOUND 3 hw.supply.deadline=2 hw.supply.diamond=2
  TIMEOUT 300)

# LLD-02.4 §8.2's M-7 on the kernel's buddy and magazines.
kaos_add_model(model_frames SOURCES ${S}/tests/model/mm/frames.cpp LIBS kaos_sync
  FLAWS mm.m7.flaw.refill-unlocked mm.m7.flaw.flush-drops-last TIMEOUT 60)
target_include_directories(model_frames PRIVATE ${S}/lib/memory/include)

# LLD-02.4 §8.2's M-5 and M-6 on the frames' units, M-8 to M-10 on the kernel's Vm.
kaos_add_model(model_units SOURCES ${S}/tests/model/mm/units.cpp LIBS kaos_sync
  FLAWS mm.m5.flaw.unit-late mm.m5.flaw.map-unlocked mm.m5.loan.flaw.unlocked mm.m6.flaw.no-undo
  TIMEOUT 60)
target_include_directories(model_units PRIVATE ${S}/lib/memory/include)
kaos_add_model(model_memory SOURCES ${S}/tests/model/mm/memory.cpp LIBS kaos_core_host_checked
  FLAWS mm.m8.flaw.fault-past-shrink mm.m8.unmap.flaw.cursor-stays mm.m9.flaw.early-free
        mm.m9.flaw.free-before-flush mm.m10.flaw.no-pin mm.m10.shrink.flaw.no-end-check
  TIMEOUT 60 mm.m8=300 mm.m10=300 mm.m10.shrink=300)  # not yet recorded: a release candidate's

# LLD-02.3 §8.2's O-1 to O-8, O-10 and obj.handle-table on kernel.hpp at the production layout.
kaos_add_model(model_objects SOURCES ${S}/tests/model/object/objects.cpp LIBS kaos_object
  FLAWS obj.o1.flaw.check-then-count obj.o1.flaw.free-ignoring-pins obj.o1.flaw.drain-in-part1
        obj.o1.flaw.skip-part2-on-last-unpin obj.o1.flaw.scrub-in-part1
        obj.o1.flaw.resume-by-index obj.o2.flaw.plain-claim-flag obj.o2.flaw.equality-claim
        obj.o3.retire.flaw.never-retire obj.o3.overflow.flaw.no-pin-guard
        obj.o3.overflow.flaw.short-headroom obj.o4.weak.flaw.relaxed-create
        obj.o4.weak.flaw.relaxed-pin-acquire obj.o5.flaw.add-ref-revives
        obj.o5.weak.flaw.release-ref-relaxed obj.o6.flaw.no-kill-claim
        obj.o6.flaw.equality-kill-claim obj.o6.flaw.kill-claim-after-add
        obj.o7.flaw.lookup-no-reread obj.o7.flaw.install-w0-first
        obj.o7.weak.flaw.no-reader-acquire obj.o8.flaw.close-releases-unpinned
        obj.o10.flaw.help-leaves-queued obj.o10.flaw.pushed-twice
        obj.handle-table.flaw.close-keeps-generation
  SMOKE_BOUND 2 obj.o6=1
  # 3x the last recorded time (2026-12-21, plain), 10 s at least
  TIMEOUT 10 obj.o1=25 obj.o2=10 obj.o6=50 obj.handle-table=15 obj.handle-table.weak=35)

# ---- M1.dt: the devicetree reader, boot facts and the platform report (LLD-01.6) ----
include(${S}/cmake/KaosKtest.cmake)

add_library(kaos_fdt STATIC ${S}/lib/fdt/src/fdt.cpp)
target_include_directories(kaos_fdt PUBLIC ${S}/lib/fdt/include)
target_link_libraries(kaos_fdt PUBLIC kaos_abi)

set(KAOS_FACTS_SOURCES
  ${S}/kernel/crucible/rv64/facts/isa.cpp ${S}/kernel/crucible/rv64/facts/parse.cpp
  ${S}/kernel/crucible/rv64/facts/report.cpp)
add_library(kaos_boot_facts STATIC ${KAOS_FACTS_SOURCES})
target_include_directories(kaos_boot_facts PUBLIC ${S}/kernel/crucible/rv64)
target_link_libraries(kaos_boot_facts PUBLIC kaos_fdt)

kaos_add_ktest(boot_test
  SOURCES ${S}/tests/host/boot/boot_test.cpp ${S}/tests/host/boot/facts_dump.cpp
  LIBS kaos_boot_facts
  LABELS h1)
target_compile_definitions(boot_test PRIVATE
  KAOS_TEST_DTB_DIR="${S}/tests/data/dtb" KAOS_GOLDEN_DIR_DEFAULT="${S}/tests/host/boot/golden")
# The golden control (LLD-01.6 §8): a golden file edited to expect the vendor K3's A100 harts
# usable must make the comparison fail, and say which line.
add_test(NAME boot_test.fdt_reader.control COMMAND $<TARGET_FILE:boot_test> --suite fdt_reader --case k3_vendor)
set_tests_properties(boot_test.fdt_reader.control PROPERTIES LABELS "ktest;h1"
  ENVIRONMENT "KAOS_GOLDEN_DIR=${S}/tests/host/boot/control"
  PASS_REGULAR_EXPRESSION "FAIL .*k3-vendor-pico-itx.dtb line [0-9]+: want 'hart 8 .*usable=1")

# fdt_fuzz: libFuzzer with ASan and UBSan, not under ThreadSanitizer.
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  set(fuzz_flags -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  foreach(variant fdt_fuzz fdt_fuzz_flaw)
    add_executable(${variant} ${S}/tests/host/boot/fdt_fuzz.cpp ${S}/lib/fdt/src/fdt.cpp ${KAOS_FACTS_SOURCES})
    target_include_directories(${variant} PRIVATE ${S}/lib/fdt/include ${S}/kernel/crucible/rv64)
    target_link_libraries(${variant} PRIVATE kaos_abi)
    target_compile_options(${variant} PRIVATE ${fuzz_flags})
    target_link_options(${variant} PRIVATE ${fuzz_flags})
  endforeach()
  target_compile_definitions(fdt_fuzz_flaw PRIVATE KAOS_FDT_FLAW_NO_STRUCT_BOUND=1)
  kaos_model_launcher(fuzz_launch "${KAOS_MODEL_MEMORY_MAX}")
  set(fuzz_args -max_len=40000 -timeout=1 -rss_limit_mb=2048 -print_final_stats=1)
  foreach(t smoke full control)
    set(corpus ${CMAKE_BINARY_DIR}/fuzz/${t})
    file(MAKE_DIRECTORY ${corpus})
    set(exe fdt_fuzz)
    set(runs 200000)
    set(cap "")
    if(t STREQUAL "full")
      # Capped in time as well as runs: 2 minutes, where 10 M runs took over 10 under ASan.
      set(runs 10000000)
      set(cap -max_total_time=120)
    elseif(t STREQUAL "control")
      set(exe fdt_fuzz_flaw)
    endif()
    add_test(NAME fdt_fuzz.${t}
      COMMAND ${fuzz_launch} $<TARGET_FILE:${exe}> ${fuzz_args} ${cap} -runs=${runs} -seed=1
              -artifact_prefix=${corpus}/ ${corpus} ${S}/tests/data/dtb ${S}/tests/data/fuzz/fdt)
  endforeach()
  set_tests_properties(fdt_fuzz.smoke PROPERTIES LABELS "fuzz;h1")
  set_tests_properties(fdt_fuzz.full PROPERTIES LABELS "fuzz-full" RESOURCE_LOCK kaos_model_full)
  set_tests_properties(fdt_fuzz.control PROPERTIES LABELS "fuzz;h1"
    PASS_REGULAR_EXPRESSION "ERROR: AddressSanitizer")
endif()

# ---- M1.bootfs: the boot image's reader, writer and mkimage (LLD-01.7) ----
set(KAOS_BOOTFS_SOURCES ${S}/lib/bootfs/src/boot.cpp ${S}/lib/bootfs/src/elf.cpp ${S}/lib/bootfs/src/tables.cpp)
set(KAOS_BOOTFS_WRITER ${S}/lib/bootfs/writer/writer.cpp ${S}/lib/bootfs/writer/manifest.cpp)
add_library(kaos_bootfs STATIC ${KAOS_BOOTFS_SOURCES})
target_include_directories(kaos_bootfs PUBLIC ${S}/lib/bootfs/include)
target_link_libraries(kaos_bootfs PUBLIC kaos_abi)
add_library(kaos_bootfs_writer STATIC ${KAOS_BOOTFS_WRITER})
target_include_directories(kaos_bootfs_writer PUBLIC ${S}/lib/bootfs/writer)
target_link_libraries(kaos_bootfs_writer PUBLIC kaos_bootfs)
add_executable(mkimage ${S}/tools/mkimage/main.cpp)
target_link_libraries(mkimage PRIVATE kaos_bootfs_writer)

kaos_add_ktest(bootfs_test SOURCES ${S}/tests/host/bootfs/bootfs_test.cpp LIBS kaos_bootfs_writer LABELS h1)
# The control of `reproducible`: a writer that leaves the gaps unwritten.
add_executable(bootfs_test_flaw ${S}/tests/host/bootfs/bootfs_test.cpp ${KAOS_BOOTFS_WRITER}
  $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_include_directories(bootfs_test_flaw PRIVATE ${S}/lib/bootfs/writer)
target_link_libraries(bootfs_test_flaw PRIVATE kaos_ktest kaos_bootfs)
target_compile_definitions(bootfs_test_flaw PRIVATE KAOS_BOOTFS_FLAW_PADDING=1)
add_test(NAME bootfs_test.reproducible.control COMMAND $<TARGET_FILE:bootfs_test_flaw> --suite reproducible)
set_tests_properties(bootfs_test.reproducible.control PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "FAIL .*bootfs_test.cpp:[0-9]+ a.image == b.image")

if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  foreach(variant bootfs_fuzz bootfs_fuzz_flaw)
    add_executable(${variant} ${S}/tests/host/bootfs/bootfs_fuzz.cpp ${KAOS_BOOTFS_SOURCES})
    target_include_directories(${variant} PRIVATE ${S}/lib/bootfs/include)
    target_link_libraries(${variant} PRIVATE kaos_abi)
    target_compile_options(${variant} PRIVATE ${fuzz_flags})
    target_link_options(${variant} PRIVATE ${fuzz_flags})
  endforeach()
  target_compile_definitions(bootfs_fuzz_flaw PRIVATE KAOS_BOOTFS_FLAW_NO_ATTR_BOUND=1)
  # The seed: a small image of this directory's own sources.
  set(bootfs_seed ${CMAKE_BINARY_DIR}/fuzz/bootfs-seed)
  file(MAKE_DIRECTORY ${bootfs_seed})
  add_custom_command(OUTPUT ${bootfs_seed}/small.img
    COMMAND mkimage bootfs --manifest ${S}/tests/host/bootfs/seed.manifest --root ${S}/tests/host/bootfs
            --out ${bootfs_seed}/small.img
    DEPENDS mkimage ${S}/tests/host/bootfs/seed.manifest ${S}/tests/host/bootfs/REGIME
    VERBATIM)
  add_custom_target(bootfs_seed ALL DEPENDS ${bootfs_seed}/small.img)
  foreach(t smoke full control)
    set(corpus ${CMAKE_BINARY_DIR}/fuzz/bootfs-${t})
    file(MAKE_DIRECTORY ${corpus})
    set(exe bootfs_fuzz)
    set(runs 200000)
    set(cap "")
    if(t STREQUAL "full")
      set(runs 10000000)
      set(cap -max_total_time=120)
    elseif(t STREQUAL "control")
      set(exe bootfs_fuzz_flaw)
    endif()
    add_test(NAME bootfs_fuzz.${t}
      COMMAND ${fuzz_launch} $<TARGET_FILE:${exe}> ${fuzz_args} ${cap} -runs=${runs} -seed=1
              -artifact_prefix=${corpus}/ ${corpus} ${bootfs_seed})
  endforeach()
  set_tests_properties(bootfs_fuzz.smoke PROPERTIES LABELS "fuzz;h1")
  set_tests_properties(bootfs_fuzz.full PROPERTIES LABELS "fuzz-full" RESOURCE_LOCK kaos_model_full)
  set_tests_properties(bootfs_fuzz.control PROPERTIES LABELS "fuzz;h1"
    PASS_REGULAR_EXPRESSION "ERROR: AddressSanitizer")
endif()

# The ABI headers (LLD-02.1 §5.1, §8; LLD-12.6 §4.6): each compiles alone four ways with every
# layout assert; the numbers are append-only against tests/abi/abi1.golden; LLD-02.1's tables
# match the headers. Then the inline helpers, run.
kaos_add_check(check-abi-layout
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-abi-layout --clang ${CMAKE_C_COMPILER}
  CONTROL ${Python3_EXECUTABLE} ${S}/tools/check/check-abi-layout --clang ${CMAKE_C_COMPILER} --control
  CONTROL_REASON "FAIL bad.h .*static assertion failed")
kaos_add_check(check-abi-golden
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-abi-golden --cxx ${CMAKE_CXX_COMPILER}
          --work ${CMAKE_BINARY_DIR}/abi-golden
  CONTROL ${Python3_EXECUTABLE} ${S}/tools/check/check-abi-golden --cxx ${CMAKE_CXX_COMPILER} --control
  CONTROL_REASON "FAIL changed or vanished: const KAOS_BAD_HANDLE 1")
kaos_add_check(check-abi-doc
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-abi-doc --cxx ${CMAKE_CXX_COMPILER}
  CONTROL ${Python3_EXECUTABLE} ${S}/tools/check/check-abi-doc --cxx ${CMAKE_CXX_COMPILER} --control
  CONTROL_REASON "FAIL in the headers, not in the document: KAOS_SYS_IPC_CALL = 16")
kaos_add_check(check-call-statuses
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-call-statuses
  CONTROL ${Python3_EXECUTABLE} ${S}/tools/check/check-call-statuses --control
  CONTROL_REASON "VM_MAP has no line")
kaos_add_check(check-invariants
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-invariants --ctest ${CMAKE_CTEST_COMMAND} --tree ${CMAKE_BINARY_DIR}
  CONTROL ${Python3_EXECUTABLE} ${S}/tools/check/check-invariants --ctest ${CMAKE_CTEST_COMMAND} --tree ${CMAKE_BINARY_DIR} --control
  CONTROL_REASON "there is no test obj.o77")

kaos_add_ktest(abi_test SOURCES ${S}/tests/host/abi/abi_test.cpp LIBS kaos_abi LABELS h1)

# ---- M1.entry: the layout and the early page table (LLD-01.1 §8) ----
kaos_add_ktest(layout_test SOURCES ${S}/tests/host/boot/layout_test.cpp LABELS h1)
target_include_directories(layout_test PRIVATE ${S}/kernel/crucible/rv64)
kaos_add_ktest(early_map_test SOURCES ${S}/tests/host/boot/early_map_test.cpp LABELS h1)
target_include_directories(early_map_test PRIVATE ${S}/kernel/crucible/rv64)
# The control: a build that maps .rodata RX must fail, on the first .rodata page. Its suites
# are not registered: only this run of it is a test.
add_executable(early_map_test_flaw ${S}/tests/host/boot/early_map_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(early_map_test_flaw PRIVATE kaos_ktest)
target_include_directories(early_map_test_flaw PRIVATE ${S}/kernel/crucible/rv64)
target_compile_definitions(early_map_test_flaw PRIVATE KAOS_EARLY_MAP_FLAW_RODATA_RX=1)
add_test(NAME early_map_test.control COMMAND $<TARGET_FILE:early_map_test_flaw> --suite early_map --case qemu_load)
set_tests_properties(early_map_test.control PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "image page \\+0x3000 perm 0xeb, want 0xe3")

# ---- M1.ktables: the kernel's permanent tables (LLD-01.5 §4.2, §4.8) ----
kaos_add_ktest(ktables_test SOURCES ${S}/tests/host/boot/ktables_test.cpp LABELS h1)
target_include_directories(ktables_test PRIVATE ${S}/kernel/crucible/rv64)
add_executable(ktables_test_flaw ${S}/tests/host/boot/ktables_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(ktables_test_flaw PRIVATE kaos_ktest)
target_include_directories(ktables_test_flaw PRIVATE ${S}/kernel/crucible/rv64)
target_compile_definitions(ktables_test_flaw PRIVATE KAOS_KTABLES_FLAW_UNALIGNED_LEAF=1)
add_test(NAME ktables_test.control COMMAND $<TARGET_FILE:ktables_test_flaw> --suite ktables --case unaligned_pa)
set_tests_properties(ktables_test.control PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a direct-map page translated to the wrong frame")
add_executable(ktables_test_flaw_split ${S}/tests/host/boot/ktables_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(ktables_test_flaw_split PRIVATE kaos_ktest)
target_include_directories(ktables_test_flaw_split PRIVATE ${S}/kernel/crucible/rv64)
target_compile_definitions(ktables_test_flaw_split PRIVATE KAOS_KTABLES_FLAW_SPLIT=1)
add_test(NAME ktables_test.control-split COMMAND $<TARGET_FILE:ktables_test_flaw_split> --suite ktables --case dmap_block)
set_tests_properties(ktables_test.control-split PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a split leaf leads elsewhere")

# ---- M2.trap: the trap path's portable parts (LLD-01.2 §8) ----
kaos_add_ktest(trap_test SOURCES ${S}/tests/host/boot/trap_test.cpp LABELS h1)
target_include_directories(trap_test PRIVATE ${S}/kernel/crucible/rv64)
add_executable(trap_test_flaw ${S}/tests/host/boot/trap_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(trap_test_flaw PRIVATE kaos_ktest)
target_include_directories(trap_test_flaw PRIVATE ${S}/kernel/crucible/rv64)
target_compile_definitions(trap_test_flaw PRIVATE KAOS_TRAP_FLAW_DECODE=1)
add_test(NAME trap_test.control COMMAND $<TARGET_FILE:trap_test_flaw> --suite trap --case decode_exceptions)
set_tests_properties(trap_test.control PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "exception 13: access")

# ---- Crucible-Host (LLD-01.8): the machine, its models and the devicetree writer ----
add_library(kaos_dma_model STATIC ${S}/kernel/crucible/host/dma_model/dma_model.cpp)
target_include_directories(kaos_dma_model PUBLIC ${S}/kernel)
add_library(kaos_fdt_writer STATIC ${S}/tests/host/support/fdt_writer/fdt_writer.cpp)
target_include_directories(kaos_fdt_writer PUBLIC ${S}/tests/host/support ${S}/kernel)
find_package(Threads REQUIRED)
add_library(kaos_crucible_host STATIC
  ${S}/kernel/crucible/host/cache.cpp ${S}/kernel/crucible/host/machine.cpp
  ${S}/kernel/crucible/host/recorder.cpp ${S}/kernel/crucible/host/intc.cpp
  ${S}/kernel/crucible/host/tlb.cpp)
target_include_directories(kaos_crucible_host PUBLIC
  ${S}/kernel/core ${S}/kernel ${S}/kernel/include ${S}/lib/hwlife/include)
target_compile_definitions(kaos_crucible_host PUBLIC KAOS_CRUCIBLE_DIR=crucible/host)
target_link_libraries(kaos_crucible_host PUBLIC kaos_dma_model kaos_fdt_writer kaos_boot_facts Threads::Threads)

kaos_add_ktest(barrier_test SOURCES ${S}/tests/host/barrier/barrier_test.cpp
  LIBS kaos_crucible_host LABELS h1)
kaos_add_ktest(host_test SOURCES ${S}/tests/host/crucible/host_test.cpp LIBS kaos_crucible_host LABELS h1)
target_compile_definitions(host_test PRIVATE KAOS_TEST_DTB_DIR="${S}/tests/data/dtb")
# The controls (LLD-01.8 §8): each flaw build runs one case, which must fail for its reason.
foreach(c "1;host_tlb;stale_after_free;stale translation: core 1 asid 5 va 0x4000"
          "2;host_tlb;nonleaf;freed table frame 0x[0-9a-f]+ still cached by core 1"
          "3;host_dma;clean_before_read;device read a block the CPU has not cleaned"
          "4;host_clock;timer;a timer was handled late"
          "5;host_idle;lost_wakeup;lost wakeup: core 0 idled with 1 runnable")
  list(GET c 0 flaw)
  list(GET c 1 suite)
  list(GET c 2 case)
  list(GET c 3 regex)
  add_executable(host_test_flaw${flaw} ${S}/tests/host/crucible/host_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(host_test_flaw${flaw} PRIVATE kaos_ktest kaos_crucible_host)
  target_compile_definitions(host_test_flaw${flaw} PRIVATE KAOS_HOST_FLAW=${flaw} KAOS_TEST_DTB_DIR="${S}/tests/data/dtb")
  add_test(NAME host_test.control-${flaw} COMMAND $<TARGET_FILE:host_test_flaw${flaw}> --suite ${suite} --case ${case})
  set_tests_properties(host_test.control-${flaw} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M2.timer: the kernel clock (LLD-02.1 §4.9, LLD-02.5 §4) ----
kaos_add_ktest(clock_test SOURCES ${S}/tests/host/time/clock_test.cpp LIBS kaos_crucible_host LABELS h1)
add_executable(clock_test_flaw ${S}/tests/host/time/clock_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(clock_test_flaw PRIVATE kaos_ktest kaos_crucible_host)
target_compile_definitions(clock_test_flaw PRIVATE KAOS_CLOCK_FLAW_ROUND_DOWN=1)
add_test(NAME clock_test.control-round-down COMMAND $<TARGET_FILE:clock_test_flaw> --suite clock --case never_early)
set_tests_properties(clock_test.control-round-down PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a tick lands before its deadline")

# ---- M3.tables: user spaces and ASIDs on Crucible-Host (LLD-01.5 §8, LLD-01.8 T2-T5) ----
kaos_add_ktest(sv_test SOURCES ${S}/tests/host/crucible/sv_test.cpp LIBS kaos_crucible_host kaos_sync LABELS h1)
target_include_directories(sv_test PRIVATE ${S}/kernel/crucible/rv64)
foreach(c "pbmt;KAOS_SV_FLAW_PBMT_SWAP;sv;encode;KTEST sv/encode FAIL"
          "index;KAOS_SV_FLAW_INDEX;sv;walk_golden_sv39;sv39 golden: "
          "large;KAOS_SV_FLAW_LARGE_UNALIGNED;sv;large_split;an unaligned run mapped to the wrong frame"
          "upper;KAOS_SV_FLAW_SKIP_511;sv;upper_half;upper_half_mismatch"
          "reserve;KAOS_ASID_FLAW_NO_RESERVE;tlb;asid_rollover;duplicate number|reused with old-generation"
          "reserve-one;KAOS_ASID_FLAW_RESERVE_ONE;tlb;kept_twice;a number its space no longer has"
          "remote;KAOS_HOST_TLB_FLAW_NO_REMOTE_FLUSH;tlb;asid_rollover;asid [0-9]+ reused with old-generation entries")
  list(POP_FRONT c name def suite case regex)
  add_executable(sv_test_flaw_${name} ${S}/tests/host/crucible/sv_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(sv_test_flaw_${name} PRIVATE kaos_ktest kaos_crucible_host kaos_sync)
  target_include_directories(sv_test_flaw_${name} PRIVATE ${S}/kernel/crucible/rv64)
  target_compile_definitions(sv_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME sv_test.control-${name} COMMAND $<TARGET_FILE:sv_test_flaw_${name}> --suite ${suite} --case ${case})
  set_tests_properties(sv_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M3.shoot: cores that shoot each other, on real threads (LLD-01.5 §8) ----
kaos_add_ktest(shoot_test SOURCES ${S}/tests/host/crucible/shoot_test.cpp LIBS kaos_crucible_host kaos_sync LABELS h1)

# ---- M3.plic: the core's interrupt side on Crucible-Host (LLD-01.4 §8) ----
kaos_add_ktest(intc_test SOURCES ${S}/tests/host/crucible/intc_test.cpp LIBS kaos_crucible_host kaos_sync LABELS h1)
foreach(c "mask;KAOS_INTC_FLAW_NO_MASK;level_plic;claimed again before its ACK"
          "repend;KAOS_INTC_FLAW_NO_REPEND;level_aia;a level still raised at its ACK never fired again"
          "coalesce;KAOS_INTC_FLAW_NO_COALESCE;edge_coalesce;three edges gave [23] events"
          "stamp;KAOS_INTC_FLAW_LATE_STAMP;timestamp;the event's stamp is not the entry's"
          "route;KAOS_INTC_FLAW_ROUTE;route_spread;lines are not spread"
          "msi-mask;KAOS_INTC_FLAW_MSI_NO_MASK;messages;a message was taken before its ACK")
  list(POP_FRONT c name def case regex)
  add_executable(intc_test_flaw_${name} ${S}/tests/host/crucible/intc_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(intc_test_flaw_${name} PRIVATE kaos_ktest kaos_crucible_host kaos_sync)
  target_compile_definitions(intc_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME intc_test.control-${name} COMMAND $<TARGET_FILE:intc_test_flaw_${name}> --suite intc --case ${case})
  set_tests_properties(intc_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# The litmus tests under herd7's RISC-V model (LLD-01.3 §8.1): pinned in tools/versions.txt.
find_program(KAOS_HERD7 herd7 HINTS $ENV{KAOS_HERD7_DIR} $ENV{HOME}/.opam/default/bin)
if(NOT KAOS_HERD7)
  message(FATAL_ERROR "herd7 not found: `opam install herdtools7` (LLD-12.6 §2.1, tools/versions.txt)")
endif()
kaos_add_check(check-litmus
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-litmus --herd7 ${KAOS_HERD7}
  CONTROL ${Python3_EXECUTABLE} ${S}/tools/check/check-litmus --herd7 ${KAOS_HERD7} --control
  CONTROL_REASON "FAIL MP\\+rel\\+acq: herd7 says Never, EXPECTED says Sometimes")

# lib/ring and lib/object under GenMC (LLD-02.8 §4.9): pinned in tools/versions.txt.
find_program(KAOS_GENMC genmc HINTS $ENV{KAOS_GENMC_DIR} ${S}/build/genmc/bin NO_DEFAULT_PATH)
if(NOT KAOS_GENMC)
  message(FATAL_ERROR "genmc not found: run tools/get-genmc (LLD-02.8 §4.9, tools/versions.txt)")
endif()
kaos_add_check(check-genmc
  COMMAND ${Python3_EXECUTABLE} ${S}/tools/check/check-genmc --genmc ${KAOS_GENMC}
  CONTROL ${Python3_EXECUTABLE} ${S}/tools/check/check-genmc --genmc ${KAOS_GENMC} --control
  CONTROL_REASON "FAIL ring SLOTS=1 ENTRIES=2 FLAW=5 under imm: stuck, not pass")

# ---- M1.frames: the frame table and the frame allocator (LLD-02.4 §8.1) ----
add_library(kaos_memory INTERFACE)
target_include_directories(kaos_memory INTERFACE ${S}/lib/memory/include)
target_link_libraries(kaos_memory INTERFACE kaos_sync)
kaos_add_ktest(frames_test SOURCES ${S}/tests/host/memory/frames_test.cpp LIBS kaos_memory LABELS h1)
# The controls: a merge across the zone boundary, and a flush that drops its batch's last frame.
foreach(flaw 1 2)
  add_executable(frames_test_flaw${flaw} ${S}/tests/host/memory/frames_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(frames_test_flaw${flaw} PRIVATE kaos_ktest kaos_memory)
  target_compile_definitions(frames_test_flaw${flaw} PRIVATE KAOS_FRAMES_FLAW=${flaw})
endforeach()
add_test(NAME frames_test.control-zones COMMAND $<TARGET_FILE:frames_test_flaw1> --suite frames --case buddy_oracle)
set_tests_properties(frames_test.control-zones PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a free block outside its zone|zones mixed")
add_test(NAME frames_test.control-flush COMMAND $<TARGET_FILE:frames_test_flaw2> --suite frames --case magazines)
set_tests_properties(frames_test.control-flush PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a frame was lost")

# ---- P2.spikes: quarantine and supplies (LLD-02.6 §8.1) ----
kaos_add_ktest(hwlife_test SOURCES ${S}/tests/host/hwlife/hwlife_test.cpp LIBS kaos_hwlife LABELS h1)

# ---- M4.arenas: arenas, the header, handles and the capability table (LLD-02.3 §8.1) ----
kaos_add_ktest(objects_test SOURCES ${S}/tests/host/object/objects_test.cpp LIBS kaos_object LABELS h1)
foreach(flaw 1 2)
  add_executable(objects_test_flaw${flaw} ${S}/tests/host/object/objects_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(objects_test_flaw${flaw} PRIVATE kaos_object kaos_ktest)
  target_compile_definitions(objects_test_flaw${flaw} PRIVATE KAOS_OBJECTS_FLAW=${flaw})
endforeach()
add_test(NAME objects_test.control-generation COMMAND $<TARGET_FILE:objects_test_flaw1> --suite objects --case handle_statuses)
set_tests_properties(objects_test.control-generation PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a closed handle resolved to the next object")
add_test(NAME objects_test.control-reuse COMMAND $<TARGET_FILE:objects_test_flaw2> --suite objects --case arena_fifo)
set_tests_properties(objects_test.control-reuse PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a freed slot was reused early")

# ---- M4.pins: pins, references, destroy and the capability operations (LLD-02.3 §8.1) ----
kaos_add_ktest(pins_test SOURCES ${S}/tests/host/object/pins_test.cpp LIBS kaos_object LABELS h1)
foreach(flaw 1 2 3 4 5)
  add_executable(pins_test_flaw${flaw} ${S}/tests/host/object/pins_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(pins_test_flaw${flaw} PRIVATE kaos_object kaos_ktest)
  target_compile_definitions(pins_test_flaw${flaw} PRIVATE KAOS_PINS_FLAW=${flaw})
endforeach()
foreach(c "1;kill-claim;destroyers;the generation moved twice for one death"
          "2;stale-close;stale_close;a stale close released the next incarnation's reference"
          "3;revival;add_ref_from_zero;a dying object was revived"
          "4;pin-guard;limits;a pin was counted past the limit"
          "5;side-count;counted_rights;attenuate kept a dropped counted right")
  list(GET c 0 flaw)
  list(GET c 1 name)
  list(GET c 2 case)
  list(GET c 3 msg)
  add_test(NAME pins_test.control-${name} COMMAND $<TARGET_FILE:pins_test_flaw${flaw}> --suite pins --case ${case})
  set_tests_properties(pins_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${msg}")
endforeach()

# ---- M4.boot: the debug checks, the boot profile's input, and the self-test's work on threads
#      (LLD-02.3 §4.15, §4.16, §8.3) ----
kaos_add_ktest(object_boot_test SOURCES ${S}/tests/host/object/object_boot_test.cpp
  LIBS kaos_object kaos_boot_facts Threads::Threads LABELS h1)
target_include_directories(object_boot_test PRIVATE ${S}/kernel/core)
foreach(flaw 1 2)
  add_executable(object_boot_test_flaw${flaw} ${S}/tests/host/object/object_boot_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_include_directories(object_boot_test_flaw${flaw} PRIVATE ${S}/kernel/core)
  target_link_libraries(object_boot_test_flaw${flaw} PRIVATE kaos_object kaos_boot_facts kaos_ktest Threads::Threads)
  target_compile_definitions(object_boot_test_flaw${flaw} PRIVATE KAOS_OBJECT_BOOT_FLAW=${flaw})
endforeach()
add_test(NAME object_boot_test.control-early-free COMMAND $<TARGET_FILE:object_boot_test_flaw1> --suite object_boot --case stress)
set_tests_properties(object_boot_test.control-early-free PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a body changed under a pin")
add_test(NAME object_boot_test.control-lost-part2 COMMAND $<TARGET_FILE:object_boot_test_flaw2> --suite object_boot --case stress)
set_tests_properties(object_boot_test.control-lost-part2 PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a create was refused")

# ---- M5.threads: the kernel core on Crucible-Host (LLD-01.8 §4.12). The core is header
#      templates over a platform, so `kaos_core_host` is what its tests compile and link: a core
#      header that needs anything of kernel/crucible/rv64 but the portable halves fails here. ----
add_library(kaos_core_host INTERFACE)
target_compile_definitions(kaos_core_host INTERFACE KAOS_CRUCIBLE_HOST=1)
target_link_libraries(kaos_core_host INTERFACE kaos_crucible_host kaos_memory kaos_object kaos_sync)
kaos_add_ktest(threads_test SOURCES ${S}/tests/host/core/threads_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "carry;KAOS_LOCK_FLAW_CARRY;ticket;wrap;the served half carried into the tickets"
          "self-ref;KAOS_THREADS_FLAW_NO_SELF_REF;threads;runs_without_handles;the thread died with its last handle"
          "child-of-dying;KAOS_THREADS_FLAW_CHILD_OF_DYING;threads;domain_tree;a child of a dying domain"
          "dying;KAOS_THREADS_FLAW_JOIN_DYING;threads;dying_domain;a thread joined a dying domain")
  list(POP_FRONT c name def suite case regex)
  add_executable(threads_test_flaw_${name} ${S}/tests/host/core/threads_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(threads_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(threads_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME threads_test.control-${name} COMMAND $<TARGET_FILE:threads_test_flaw_${name}> --suite ${suite} --case ${case})
  set_tests_properties(threads_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M5.calls: the calls on Crucible-Host (LLD-02.1 §2.3, §8). ----
kaos_add_ktest(calls_test SOURCES ${S}/tests/host/core/calls_test.cpp LIBS kaos_core_host LABELS h1)
target_compile_definitions(calls_test PRIVATE KAOS_ABI_TESTS="${S}/tests/abi")
foreach(c "authorities;KAOS_CALLS_FLAW_KEEPS_AUTHORITIES;domain_create;a child with an authority its maker lacks"
          "never-helps;KAOS_CALLS_FLAW_NEVER_HELPS;backlog;whoever closes much uses up the slots of all")
  list(POP_FRONT c name def case regex)
  add_executable(calls_test_flaw_${name} ${S}/tests/host/core/calls_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(calls_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(calls_test_flaw_${name} PRIVATE KAOS_ABI_TESTS="${S}/tests/abi" ${def}=1)
  add_test(NAME calls_test.control-${name} COMMAND $<TARGET_FILE:calls_test_flaw_${name}> --suite calls --case ${case})
  set_tests_properties(calls_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M6.objects: memory objects, mappings and faults on Crucible-Host (LLD-02.4 §8.1). ----
kaos_add_ktest(vm_test SOURCES ${S}/tests/host/core/vm_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "early-free;KAOS_VM_FLAW_EARLY_FREE;shootdown_before_free;a core could still reach a freed frame"
          "no-undo;KAOS_MEM_FLAW_NO_UNDO;count_limit;a refused count stayed"
          "size-first;KAOS_VM_FLAW_SIZE_FIRST;shrink_killed;a page came back with what it held"
          "no-prefill;KAOS_VM_FLAW_NO_PREFILL;sealed_after_destroy;a sealed page would fault"
          "hint-only-grows;KAOS_VM_FLAW_HINT_ONLY_GROWS;tables_used_again;mappings in turn leave tables behind")
  list(POP_FRONT c name def case regex)
  add_executable(vm_test_flaw_${name} ${S}/tests/host/core/vm_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(vm_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(vm_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME vm_test.control-${name} COMMAND $<TARGET_FILE:vm_test_flaw_${name}> --suite vm --case ${case})
  set_tests_properties(vm_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M7.call: endpoints, calls and replies on Crucible-Host (LLD-02.2 §8.1). ----
kaos_add_ktest(ipc_test SOURCES ${S}/tests/host/core/ipc_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "busy-caps;KAOS_IPC_FLAW_BUSY_KEEPS_CAPS;refusals;a refused call kept a reference"
          "stale-token;KAOS_IPC_FLAW_TOKEN_UNCHECKED;stale_token;an old token ended a later call"
          "lifo;KAOS_IPC_FLAW_LIFO_CALLERS;order;not in the order of the calls"
          "notice-queued;KAOS_IPC_FLAW_NOTICE_QUEUED;badges;the server that waits was not told"
          "bound-dropped;KAOS_IPC_FLAW_BOUND_DROPPED;bounded;a bounded call waits on"
          "kernel-limited;KAOS_IPC_FLAW_KERNEL_LIMITED;kernel_calls;the queue's limit held the kernel")
  list(POP_FRONT c name def case regex)
  add_executable(ipc_test_flaw_${name} ${S}/tests/host/core/ipc_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(ipc_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(ipc_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME ipc_test.control-${name} COMMAND $<TARGET_FILE:ipc_test_flaw_${name}> --suite ipc --case ${case})
  set_tests_properties(ipc_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M8.signals: signals and wait sets (LLD-02.9 §8.1). ----
kaos_add_ktest(wait_test SOURCES ${S}/tests/host/core/wait_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "raise-to-all;KAOS_WAIT_FLAW_RAISE_TO_ALL;raises;one raise was taken twice"
          "copy-fail;KAOS_WAIT_FLAW_COPY_FAIL_DROPS;bad_buffer;events lost with a bad buffer"
          "wake-forgotten;KAOS_WAIT_FLAW_WAKE_FORGOTTEN;sleeps;a thread sleeps on a set that has an event"
          "initial-unseen;KAOS_WAIT_FLAW_INITIAL_UNSEEN;watches;bits from before the watch were not shown"
          "gone-unkept;KAOS_BELL_FLAW_GONE_UNKEPT;last_ringer;a late watcher was not told that the ringers have gone"
          "manager-rings;KAOS_BELL_FLAW_MANAGER_RINGS;last_ringer;the last ringer went and nobody was told"
          "manager-kept;KAOS_BELL_FLAW_MANAGER_KEPT;manager_sent;a manager's handle cannot be sent"
          "ring-any;KAOS_BELL_FLAW_RING_ANY;bells;a bell rang another signal")
  list(POP_FRONT c name def case regex)
  add_executable(wait_test_flaw_${name} ${S}/tests/host/core/wait_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(wait_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(wait_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME wait_test.control-${name} COMMAND $<TARGET_FILE:wait_test_flaw_${name}> --suite wait --case ${case})
  set_tests_properties(wait_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M9: leases, windows, lines, streams and traps (LLD-02.6 §8). ----
kaos_add_ktest(hw_test SOURCES ${S}/tests/host/core/hw_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "clear-early;KAOS_HW_FLAW_CLEAR_EARLY;sever_many;clear with something left of it"
          "sever-once;KAOS_HW_FLAW_SEVER_ONCE;sever_many;a severed lease left something of its own"
          "fire-unpinned;KAOS_HW_FLAW_FIRE_UNPINNED;line_destroy_race;a line was told of another's interrupt"
          "trap-unmasked;KAOS_HW_FLAW_TRAP_UNMASKED;trap;a trap called what it may not"
          "same-address;KAOS_HW_FLAW_SAME_ADDRESS;attach_addresses;a device was given the CPU's address"
          "no-flush;KAOS_HW_FLAW_ATTACH_NO_FLUSH;attach_noncoherent;a device read what the attach had not written back"
          "flush-uncached;KAOS_HW_FLAW_FLUSH_UNCACHED;attach_reach;the kernel reached for an uncached frame"
          "loan-unheld;KAOS_MEM_FLAW_LOAN_UNHELD;loans_shrink;a frame on loan went with its memory's page")
  list(POP_FRONT c name def case regex)
  add_executable(hw_test_flaw_${name} ${S}/tests/host/core/hw_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(hw_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(hw_test_flaw_${name} PRIVATE ${def}=1)
  # by cmake, for a control that aborts
  add_test(NAME hw_test.control-${name} COMMAND ${CMAKE_COMMAND} -E env $<TARGET_FILE:hw_test_flaw_${name}> --suite hw --case ${case})
  set_tests_properties(hw_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- P2.hw: divided leases, parts, quarantine, supplies (LLD-02.6 §8.1). ----
kaos_add_ktest(hw_share_test SOURCES ${S}/tests/host/core/hw_share_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "parent-first;KAOS_HW_FLAW_PARENT_FIRST;tree_ends;a lease is Clear before its children"
          "reach-widened;KAOS_HW_FLAW_REACH_WIDENED;divide_reach;a device reaches a frame that its bus does not"
          "unlisted;KAOS_HW_FLAW_UNLISTED;k49;a device that nothing confines is not on the list")
  list(POP_FRONT c name def case regex)
  add_executable(hw_share_test_flaw_${name} ${S}/tests/host/core/hw_share_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(hw_share_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(hw_share_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME hw_share_test.control-${name} COMMAND $<TARGET_FILE:hw_share_test_flaw_${name}> --suite hw_share --case ${case})
  set_tests_properties(hw_share_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M10.panic: the system log and the panic record (LLD-02.7 §4.8, §4.10) ----
kaos_add_ktest(debug_test SOURCES ${S}/tests/host/debug/debug_test.cpp LIBS kaos_core_host LABELS h1)
add_executable(debug_test_flaw_mark ${S}/tests/host/debug/debug_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(debug_test_flaw_mark PRIVATE kaos_ktest kaos_core_host)
target_compile_definitions(debug_test_flaw_mark PRIVATE KAOS_LOG_FLAW_NO_MARK=1)
add_test(NAME debug_test.control-mark COMMAND $<TARGET_FILE:debug_test_flaw_mark> --suite log --case a_reader_at_every_store)
set_tests_properties(debug_test.control-mark PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a reader kept a record that was being written")

# ---- M8.addr: addr_wait and addr_wake (LLD-02.9 §4.7). ----
kaos_add_ktest(addr_test SOURCES ${S}/tests/host/core/addr_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "key-gen;KAOS_ADDR_FLAW_KEY_WITHOUT_GEN;shared;woken by a new memory's word"
          "resume-blind;KAOS_ADDR_FLAW_RESUME_BLIND;order;a waiter was left behind")
  list(POP_FRONT c name def case regex)
  add_executable(addr_test_flaw_${name} ${S}/tests/host/core/addr_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(addr_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(addr_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME addr_test.control-${name} COMMAND $<TARGET_FILE:addr_test_flaw_${name}> --suite addr --case ${case})
  set_tests_properties(addr_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M6.paged: Paged memory and its pager (LLD-02.4 §4.17, §4.18). ----
kaos_add_ktest(paging_test SOURCES ${S}/tests/host/core/paging_test.cpp LIBS kaos_core_host LABELS h1)
add_executable(paging_test_flaw_shrink ${S}/tests/host/core/paging_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(paging_test_flaw_shrink PRIVATE kaos_ktest kaos_core_host)
target_compile_definitions(paging_test_flaw_shrink PRIVATE KAOS_VM_FLAW_SUPPLY_PAST_SHRINK=1)
add_test(NAME paging_test.control-shrink COMMAND paging_test_flaw_shrink --suite paging --case supply_shrink)
set_tests_properties(paging_test.control-shrink PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a page supplied above the new end")
# P2.memops: SCAN and DISCARD (LLD-02.4 §4.19).
foreach(c "scan-keeps-write;KAOS_VM_FLAW_SCAN_KEEPS_WRITE;scan;a store after a scan that cleared was not seen"
          "discard-dirty;KAOS_VM_FLAW_DISCARD_DIRTY;discard;a dirty page was discarded")
  list(GET c 0 name)
  list(GET c 1 def)
  list(GET c 2 case)
  list(GET c 3 regex)
  add_executable(paging_test_flaw_${name} ${S}/tests/host/core/paging_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(paging_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(paging_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME paging_test.control-${name} COMMAND paging_test_flaw_${name} --suite paging --case ${case})
  set_tests_properties(paging_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- M11.death: the end of a domain (LLD-02.3 §8.1). ----
kaos_add_ktest(reap_test SOURCES ${S}/tests/host/core/reap_test.cpp LIBS kaos_core_host LABELS h1)
add_executable(reap_test_flaw ${S}/tests/host/core/reap_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(reap_test_flaw PRIVATE kaos_ktest kaos_core_host)
target_compile_definitions(reap_test_flaw PRIVATE KAOS_REAP_FLAW_ENDS_WITH_CHILDREN=1)
add_test(NAME reap_test.control-children COMMAND $<TARGET_FILE:reap_test_flaw> --suite reap --case chain)
set_tests_properties(reap_test.control-children PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a domain ended before its child")

# ---- M10.debug: the debug call and the fault endpoint (LLD-02.7 §8). ----
kaos_add_ktest(dbg_test SOURCES ${S}/tests/host/core/dbg_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "resume;KAOS_SCHED_FLAW_RESUME_BLIND;stop_restartable;a thread ran with a stop on it"
          "rewound;KAOS_DEBUG_FLAW_REWOUND_UNSEEN;stop_restartable;a thread in a wait is not shown at its call")
  list(GET c 0 name)
  list(GET c 1 define)
  list(GET c 2 case)
  list(GET c 3 says)
  add_executable(dbg_test_flaw_${name} ${S}/tests/host/core/dbg_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(dbg_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(dbg_test_flaw_${name} PRIVATE ${define}=1)
  add_test(NAME dbg_test.control-${name} COMMAND $<TARGET_FILE:dbg_test_flaw_${name}> --suite dbg --case ${case})
  set_tests_properties(dbg_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${says}")
endforeach()

# ---- M5.sched: the scheduler on Crucible-Host (LLD-02.5 §8). ----
kaos_add_ktest(sched_test SOURCES ${S}/tests/host/core/sched_test.cpp LIBS kaos_core_host LABELS h1)
foreach(c "recolour;KAOS_RB_FLAW_NO_RECOLOUR;rbtree;reference;reference FAIL .*deep"
          "tail;KAOS_SCHED_FLAW_TAIL;sched;fixed_order;sched/fixed_order FAIL"
          "weight;KAOS_SCHED_FLAW_WEIGHT;sched;ts_share;the shares are not 1 : 2"
          "lag;KAOS_SCHED_FLAW_LAG;sched;sleeper_bound;the sleeper took more than its bonus"
          "epoch;KAOS_SCHED_FLAW_EPOCH;sched;budget_epoch;a slice of the old period added to the new budget"
          "overrun;KAOS_SCHED_FLAW_OVERRUN;sched;budget_overrun;late ends were free"
          "reclaim-starves;KAOS_SCHED_FLAW_RECLAIM_STARVES;sched;reclaim_guaranteed;the reclaim thread never ran"
          "idle;KAOS_SCHED_FLAW_IDLE;threaded;ping_pong_pinned;a core sleeps with a thread to run"
          "on-core;KAOS_SCHED_FLAW_ON_CORE;threaded;ping_pong_free;a thread ran before its last core had saved it")
  list(POP_FRONT c name def suite case regex)
  add_executable(sched_test_flaw_${name} ${S}/tests/host/core/sched_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(sched_test_flaw_${name} PRIVATE kaos_ktest kaos_core_host)
  target_compile_definitions(sched_test_flaw_${name} PRIVATE ${def}=1)
  add_test(NAME sched_test.control-${name} COMMAND $<TARGET_FILE:sched_test_flaw_${name}> --suite ${suite} --case ${case})
  set_tests_properties(sched_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# ---- P2.toolchain: images and their loader (LLD-10.5 §4.5, §8) ----
# The image under test is made by the pinned Clang and LLD, as KaOS programs are.
set(elf_dir ${CMAKE_BINARY_DIR}/elf)
file(MAKE_DIRECTORY ${elf_dir})
set(elf_src ${S}/tests/host/elf)
set(elf_link ${KAOS_LLVM_ROOT}/bin/ld.lld -shared --hash-style=gnu --pack-dyn-relocs=relr -z relro -z now
  -z separate-code -z max-page-size=4096)
foreach(name IN ITEMS other sample)
  set(needs $<$<STREQUAL:${name},sample>:${elf_dir}/libother.so>)
  add_custom_command(OUTPUT ${elf_dir}/lib${name}.so
    COMMAND ${CMAKE_C_COMPILER} --target=riscv64-unknown-elf -march=rv64gc_zba_zbb -mabi=lp64d -fPIC
            -c ${elf_src}/${name}.S -o ${elf_dir}/${name}.o
    COMMAND ${elf_link} --version-script=${elf_src}/${name}.map -soname lib${name}.so.1 ${elf_dir}/${name}.o
            ${needs} -o ${elf_dir}/lib${name}.so
    DEPENDS ${elf_src}/${name}.S ${elf_src}/${name}.map ${needs} VERBATIM COMMAND_EXPAND_LISTS)
endforeach()
# With resources, at a page as the boot image wants them (LLD-03.5 §3.5); any bytes will do here.
add_custom_command(OUTPUT ${elf_dir}/librsrc.so
  COMMAND ${KAOS_LLVM_ROOT}/bin/llvm-objcopy --add-section .kaos.rsrc=${S}/tests/data/policy/sample.manifest
    --set-section-alignment .kaos.rsrc=4096 ${elf_dir}/libsample.so ${elf_dir}/librsrc.so
  DEPENDS ${elf_dir}/libsample.so ${S}/tests/data/policy/sample.manifest VERBATIM)
add_custom_target(elf_sample ALL DEPENDS ${elf_dir}/libsample.so ${elf_dir}/librsrc.so)
add_library(kaos_elf STATIC ${S}/lib/elf/src/elf.cpp)
target_include_directories(kaos_elf PUBLIC ${S}/lib/elf/include)
kaos_add_ktest(elf_test SOURCES ${elf_src}/elf_test.cpp LIBS kaos_elf LABELS h1)
target_compile_definitions(elf_test PRIVATE KAOS_ELF_SAMPLE="${elf_dir}/libsample.so")
add_dependencies(elf_test elf_sample)

if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  foreach(variant elf_fuzz elf_fuzz_flaw)
    add_executable(${variant} ${elf_src}/elf_fuzz.cpp ${S}/lib/elf/src/elf.cpp)
    target_include_directories(${variant} PRIVATE ${S}/lib/elf/include)
    target_compile_options(${variant} PRIVATE ${fuzz_flags})
    target_link_options(${variant} PRIVATE ${fuzz_flags})
  endforeach()
  target_compile_definitions(elf_fuzz_flaw PRIVATE KAOS_ELF_FLAW_NO_SYMTAB_BOUND=1)
  set(elf_seed ${CMAKE_BINARY_DIR}/fuzz/elf-seed)
  file(MAKE_DIRECTORY ${elf_seed})
  add_custom_command(OUTPUT ${elf_seed}/libsample.so ${elf_seed}/libother.so
    COMMAND ${CMAKE_COMMAND} -E copy ${elf_dir}/librsrc.so ${elf_seed}/librsrc.so
    COMMAND ${KAOS_LLVM_ROOT}/bin/llvm-objcopy --strip-sections ${elf_dir}/libsample.so ${elf_seed}/libsample.so
    COMMAND ${KAOS_LLVM_ROOT}/bin/llvm-objcopy --strip-sections ${elf_dir}/libother.so ${elf_seed}/libother.so
    DEPENDS elf_sample ${elf_dir}/libsample.so ${elf_dir}/librsrc.so)
  add_custom_target(elf_seed ALL DEPENDS ${elf_seed}/libsample.so)
  foreach(t smoke full control)
    set(corpus ${CMAKE_BINARY_DIR}/fuzz/elf-${t})
    file(MAKE_DIRECTORY ${corpus})
    set(exe elf_fuzz)
    set(runs 200000)
    set(cap "")
    if(t STREQUAL "full")
      set(runs 10000000)
      set(cap -max_total_time=120)
    elseif(t STREQUAL "control")
      set(exe elf_fuzz_flaw)
      set(runs 10000000)  # it stops at the fault
      set(cap -max_total_time=60)
    endif()
    add_test(NAME elf_fuzz.${t}
      COMMAND ${fuzz_launch} $<TARGET_FILE:${exe}> ${fuzz_args} ${cap} -runs=${runs} -seed=1
              -artifact_prefix=${corpus}/ ${corpus} ${elf_seed})
  endforeach()
  set_tests_properties(elf_fuzz.smoke PROPERTIES LABELS "fuzz;h1")
  set_tests_properties(elf_fuzz.full PROPERTIES LABELS "fuzz-full" RESOURCE_LOCK kaos_model_full)
  set_tests_properties(elf_fuzz.control PROPERTIES LABELS "fuzz;h1"
    PASS_REGULAR_EXPRESSION "ERROR: AddressSanitizer")
endif()

# ---- libbe's messages (LLD-04.1 §8); the test has the kernel's calls on handles ----
include(${S}/system/kits/sources.cmake)
# LLD-04.2 §8's conn.close and conn.wait on libbe's transport.
kaos_add_model(model_transport SOURCES ${S}/tests/model/kits/transport.cpp LIBS kaos_ring
  FLAWS conn.close.flaw.no-fence conn.close.flaw.no-look conn.wait.flaw.not-handed-on
        conn.wait.flaw.looked-early conn.wait-space-first.flaw.seen-late
        conn.wait-space-first.flaw.space-untold TIMEOUT 300)
target_include_directories(model_transport PRIVATE ${S}/system/kits ${KAOS_KIT_HEADERS} ${S}/kernel/include)
function(kaos_message_kit target) # and flaws
  add_library(${target} STATIC ${KAOS_BE_MESSAGE_SOURCES})
  target_include_directories(${target} PUBLIC ${KAOS_KIT_HEADERS} ${S}/kernel/include)
  target_compile_options(${target} PRIVATE -fvisibility=hidden -Wweak-vtables)
  target_compile_definitions(${target} PRIVATE KAOS_BE_COUNTS=1 ${ARGN})
endfunction()
kaos_message_kit(message_kit)
kaos_add_ktest(message_test SOURCES ${S}/tests/host/kits/message_test.cpp LIBS message_kit LABELS h1)
foreach(c IN ITEMS
    "swapped|KAOS_BE_FLAW_SWAPPED=1|flat|golden|not what the design says"
    "padding|KAOS_BE_FLAW_PADDING=1|flat|roundtrip|received.b, caps, back. == B_OK"
    "unchecked|KAOS_BE_FLAW_RULE=field_padding|flat|canonical|two forms of one message"
    "no-index|KAOS_BE_FLAW_NO_INDEX=1|message|many_names|names are searched in order"
    "take|KAOS_BE_FLAW_TAKE=1|message|handles|a handle that was taken is closed")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name def suite case regex)
  kaos_message_kit(message_kit_${name} ${def})
  add_executable(message_test_flaw_${name} ${S}/tests/host/kits/message_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(message_test_flaw_${name} PRIVATE kaos_ktest message_kit_${name})
  add_test(NAME message_test.control-${name}
    COMMAND $<TARGET_FILE:message_test_flaw_${name}> --suite ${suite} --case ${case})
  set_tests_properties(message_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()
# BLocker and archives. A class is found among the symbols that the program exports.
foreach(t kaos_host_kernel_kit kaos_host_kernel_kit_slow)
  add_library(${t} STATIC ${S}/tests/host/kits/host_kernel_kit.cpp)
  target_link_libraries(${t} PUBLIC kaos_root_sync)
  target_include_directories(${t} PRIVATE ${KAOS_KIT_HEADERS})
endforeach()
target_compile_definitions(kaos_host_kernel_kit_slow PRIVATE KAOS_FLAW_STAYS_SLOW)
kaos_add_ktest(kit_support_test SOURCES ${S}/tests/host/kits/support_test.cpp ${KAOS_BE_SUPPORT_SOURCES}
  LIBS message_kit kaos_host_kernel_kit ${CMAKE_DL_LIBS} LABELS h1)
set_target_properties(kit_support_test PROPERTIES ENABLE_EXPORTS ON)
add_executable(kit_support_test_flaw_slow ${S}/tests/host/kits/support_test.cpp ${KAOS_BE_SUPPORT_SOURCES}
  $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_link_libraries(kit_support_test_flaw_slow PRIVATE kaos_ktest message_kit kaos_host_kernel_kit_slow ${CMAKE_DL_LIBS})
add_test(NAME kit_support_test.control-slow
  COMMAND $<TARGET_FILE:kit_support_test_flaw_slow> --suite locker --case alone)
set_tests_properties(kit_support_test.control-slow PROPERTIES LABELS "ktest;h1"
  PASS_REGULAR_EXPRESSION "a locker that nobody wants makes system calls")
# Loopers, in the debug build, which reports orders of locks (LLD-04.3 §8).
function(kaos_looper_kit target) # and flaws
  add_library(${target} STATIC ${KAOS_BE_LOOPER_SOURCES} ${S}/tests/host/kits/host_threads.cpp)
  target_compile_options(${target} PRIVATE -fvisibility=hidden -Wweak-vtables)
  target_compile_definitions(${target} PUBLIC KAOS_BE_COUNTS=1 PRIVATE KAOS_BE_DEBUG=1 ${ARGN})
  target_link_libraries(${target} PUBLIC message_kit kaos_sync kaos_host_kernel_kit ${CMAKE_DL_LIBS})
endfunction()
kaos_looper_kit(looper_kit)
kaos_add_ktest(looper_test SOURCES ${S}/tests/host/kits/looper_test.cpp ${KAOS_BE_SUPPORT_SOURCES}
  LIBS looper_kit LABELS h1)
foreach(c IN ITEMS
    "local-bound|KAOS_BE_FLAW_LOOPER=local_bound|looper|posts|a post within the team is refused"
    "gone-late|KAOS_BE_FLAW_LOOPER=gone_late|looper|lock_of_the_gone|the lock of a looper that is gone was given"
    "arm-all|KAOS_BE_FLAW_LOOPER=arm_all|looper|fanin|every source is looked at for each wake"
    "no-way|KAOS_BE_FLAW_LOOPER=no_way|looper|fair|the looper does not let others have its lock"
    "keeps-waiting|KAOS_BE_FLAW_LOOPER=keeps_waiting|wait|worker|a request that a worker has is taken for a deadlock"
    "unlinked|KAOS_BE_FLAW_WAIT=unlinked|wait|cycles|loopers that wait for each other are not told"
    "all-edges|KAOS_BE_FLAW_LOOPER=all_edges|wait|order|an order that cannot hang is reported"
    "debt-copied|KAOS_BE_FLAW_LOOPER=debt_copied|message|reply_owner|a copy owes the answer"
    "untagged|KAOS_BE_FLAW_LOOPER=untagged|runner|skip|a runner's messages pile up")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name def suite case regex)
  kaos_looper_kit(looper_kit_${name} ${def})
  add_executable(looper_test_flaw_${name} ${S}/tests/host/kits/looper_test.cpp ${KAOS_BE_SUPPORT_SOURCES}
    $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(looper_test_flaw_${name} PRIVATE kaos_ktest looper_kit_${name})
  set(often "")
  if(name STREQUAL "no-way") # the host's scheduler may let the two take turns by itself
    set(often ${Python3_EXECUTABLE} ${S}/tools/check/often 10 ${regex})
  endif()
  add_test(NAME looper_test.control-${name}
    COMMAND ${often} $<TARGET_FILE:looper_test_flaw_${name}> --suite ${suite} --case ${case})
  set_tests_properties(looper_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()
kaos_add_ktest(script_test SOURCES ${S}/tests/host/kits/script_test.cpp ${KAOS_BE_SUPPORT_SOURCES}
  LIBS looper_kit LABELS h1)
foreach(c IN ITEMS
    "every-index|KAOS_BE_FLAW_EVERY_INDEX=1|info|a command was compared on the way"
    "copy-sent-on|KAOS_BE_FLAW_LOOPER=copy_sent_on|forward|the one who asked got no answer"
    "no-limit|KAOS_BE_FLAW_LOOPER=no_limit|loop|a message goes back and forth without end")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name def case regex)
  add_executable(script_test_flaw_${name} ${S}/tests/host/kits/script_test.cpp ${KAOS_BE_SUPPORT_SOURCES}
    ${KAOS_BE_MESSAGE_SOURCES} ${KAOS_BE_LOOPER_SOURCES} ${S}/tests/host/kits/host_threads.cpp
    $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_include_directories(script_test_flaw_${name} PRIVATE ${KAOS_KIT_HEADERS} ${S}/kernel/include)
  target_compile_definitions(script_test_flaw_${name} PRIVATE KAOS_BE_COUNTS=1 KAOS_BE_DEBUG=1 ${def})
  target_link_libraries(script_test_flaw_${name} PRIVATE kaos_ktest kaos_sync kaos_host_kernel_kit ${CMAKE_DL_LIBS})
  add_test(NAME script_test.control-${name}
    COMMAND $<TARGET_FILE:script_test_flaw_${name}> --suite script --case ${case})
  set_tests_properties(script_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()
set(hey ${S}/system/tools/hey/parse.cpp ${S}/system/tools/hey/run.cpp ${KAOS_BE_SUPPORT_SOURCES})
kaos_add_ktest(hey_test SOURCES ${S}/tests/host/kits/hey_test.cpp ${hey} LIBS looper_kit LABELS h1)
add_executable(hey_test_flaw_of ${S}/tests/host/kits/hey_test.cpp ${hey} $<TARGET_OBJECTS:kaos_ktest_hosted>)
target_compile_definitions(hey_test_flaw_of PRIVATE KAOS_HEY_FLAW_OF=1)
target_link_libraries(hey_test_flaw_of PRIVATE kaos_ktest looper_kit)
add_test(NAME hey_test.control-of COMMAND $<TARGET_FILE:hey_test_flaw_of> --suite hey --case parse)
set_tests_properties(hey_test.control-of PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "Title.of.Window.0 became")
add_test(NAME golden-messages COMMAND ${Python3_EXECUTABLE} ${S}/tests/host/kits/golden.py --check
  ${S}/tests/host/kits/golden.inc)
set_tests_properties(golden-messages PROPERTIES LABELS h1)

if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  foreach(variant message_fuzz message_fuzz_flaw)
    add_executable(${variant} ${S}/tests/host/kits/message_fuzz.cpp ${KAOS_BE_MESSAGE_SOURCES})
    target_include_directories(${variant} PRIVATE ${KAOS_KIT_HEADERS} ${S}/kernel/include)
    target_compile_options(${variant} PRIVATE ${fuzz_flags})
    target_link_options(${variant} PRIVATE ${fuzz_flags})
  endforeach()
  target_compile_definitions(message_fuzz_flaw PRIVATE KAOS_BE_FLAW_RULE=item_inside)
  set(message_seed ${CMAKE_BINARY_DIR}/fuzz/message-seed)
  execute_process(COMMAND ${Python3_EXECUTABLE} ${S}/tests/host/kits/golden.py --seeds ${message_seed}
    COMMAND_ERROR_IS_FATAL ANY)
  foreach(t smoke full control)
    set(corpus ${CMAKE_BINARY_DIR}/fuzz/message-${t})
    file(MAKE_DIRECTORY ${corpus})
    set(exe message_fuzz)
    set(runs 20000)
    set(cap "")
    if(t STREQUAL "full")
      set(runs 10000000)
      set(cap -max_total_time=120)
    elseif(t STREQUAL "control")
      set(exe message_fuzz_flaw)
    endif()
    add_test(NAME message_fuzz.${t}
      COMMAND ${fuzz_launch} $<TARGET_FILE:${exe}> ${fuzz_args} -max_len=4096 ${cap} -runs=${runs} -seed=1
              -artifact_prefix=${corpus}/ ${corpus} ${message_seed})
  endforeach()
  set_tests_properties(message_fuzz.smoke PROPERTIES LABELS "fuzz;h1")
  set_tests_properties(message_fuzz.full PROPERTIES LABELS "fuzz-full" RESOURCE_LOCK kaos_model_full)
  set_tests_properties(message_fuzz.control PROPERTIES LABELS "fuzz;h1"
    PASS_REGULAR_EXPRESSION "ERROR: AddressSanitizer")
endif()

# ---- libroot's locks, semaphores and ports (LLD-04.4 §8) on the host's futex ----
add_library(kaos_root_sync INTERFACE)
target_include_directories(kaos_root_sync INTERFACE ${S}/system/runtime/libroot/os)
target_link_libraries(kaos_root_sync INTERFACE kaos_sync Threads::Threads)
kaos_add_ktest(sync_test SOURCES ${S}/tests/host/sync/sync_test.cpp LIBS kaos_root_sync LABELS h1)
foreach(c IN ITEMS
    "always-releases|.always_releases = true|beos|a release for waiters alone was kept"
    "room-untold|.room_untold = true|port|a writer slept past the room that a read made"
    "stays-slow|.stays_slow = true|benaphore|a lock that nobody wants makes system calls")
  string(REPLACE "|" ";" c "${c}")
  list(POP_FRONT c name def case regex)
  add_executable(sync_test_flaw_${name} ${S}/tests/host/sync/sync_test.cpp $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(sync_test_flaw_${name} PRIVATE kaos_ktest kaos_root_sync)
  target_compile_definitions(sync_test_flaw_${name} PRIVATE "KAOS_SYNC_FLAW=${def}")
  add_test(NAME sync_test.control-${name} COMMAND $<TARGET_FILE:sync_test_flaw_${name}> --suite sync --case ${case})
  set_tests_properties(sync_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${regex}")
endforeach()

# libroot's descriptors (LLD-10.1 §8).
kaos_add_ktest(fd_test SOURCES ${S}/tests/host/libroot/fd_test.cpp LIBS kaos_root_sync LABELS h1)
kaos_add_ktest(signal_test SOURCES ${S}/tests/host/libroot/signal_test.cpp LIBS kaos_root_sync LABELS h1)
# Its pipes' queue (LLD-10.4 §4.1).
kaos_add_ktest(pipe_test SOURCES ${S}/tests/host/pipe/pipe_test.cpp LIBS kaos_pipe LABELS h1)
# A terminal's lines (LLD-10.4 §8).
add_library(kaos_pty_line STATIC ${S}/system/libs/pty/src/line.cpp)
target_include_directories(kaos_pty_line PUBLIC ${S}/system/libs/pty/include)
kaos_add_ktest(pty_test SOURCES ${S}/tests/host/pty/line_test.cpp LIBS kaos_pty_line LABELS h1)
# Its children (LLD-10.3 §8).
kaos_add_ktest(child_test SOURCES ${S}/tests/host/libroot/child_test.cpp LIBS kaos_root_sync LABELS h1)

# The startup block (LLD-03.1 §8).
add_library(kaos_startup STATIC ${S}/system/runtime/startup/src/startup.cpp)
target_include_directories(kaos_startup PUBLIC ${S}/system/runtime/startup/include ${S}/lib/bootfs/include)
target_link_libraries(kaos_startup PUBLIC kaos_abi)
kaos_add_ktest(startup_test SOURCES ${S}/tests/host/startup/startup_test.cpp LIBS kaos_startup LABELS h1)
if(NOT KAOS_HOST_SANITIZE MATCHES "thread")
  foreach(variant startup_fuzz startup_fuzz_flaw)
    add_executable(${variant} ${S}/tests/host/startup/startup_fuzz.cpp ${S}/system/runtime/startup/src/startup.cpp)
    target_include_directories(${variant} PRIVATE ${S}/system/runtime/startup/include ${S}/lib/bootfs/include)
    target_link_libraries(${variant} PRIVATE kaos_abi)
    target_compile_options(${variant} PRIVATE ${fuzz_flags})
    target_link_options(${variant} PRIVATE ${fuzz_flags})
  endforeach()
  target_compile_definitions(startup_fuzz_flaw PRIVATE KAOS_STARTUP_FLAW_NO_STRING_BOUND=1)
  foreach(t smoke full control)
    set(corpus ${CMAKE_BINARY_DIR}/fuzz/startup-${t})
    file(MAKE_DIRECTORY ${corpus})
    set(exe startup_fuzz)
    set(runs 200000)
    set(cap "")
    if(t STREQUAL "full")
      set(runs 10000000)
      set(cap -max_total_time=120)
    elseif(t STREQUAL "control")
      set(exe startup_fuzz_flaw)
      set(runs 10000000)  # it stops at the fault
      set(cap -max_total_time=60)
    endif()
    add_test(NAME startup_fuzz.${t}
      COMMAND ${fuzz_launch} $<TARGET_FILE:${exe}> ${fuzz_args} ${cap} -runs=${runs} -seed=1
              -artifact_prefix=${corpus}/ ${corpus})
  endforeach()
  set_tests_properties(startup_fuzz.smoke PROPERTIES LABELS "fuzz;h1")
  set_tests_properties(startup_fuzz.full PROPERTIES LABELS "fuzz-full" RESOURCE_LOCK kaos_model_full)
  set_tests_properties(startup_fuzz.control PROPERTIES LABELS "fuzz;h1"
    PASS_REGULAR_EXPRESSION "ERROR: AddressSanitizer")
endif()

# runtime_loader's linker over images for RV64 (LLD-10.5 §8): rld.scope, rld.tls, rld.dtv.
set(rld_src ${S}/system/runtime/runtime_loader)
set(rld_images ${CMAKE_BINARY_DIR}/rld-images)
file(GLOB rld_image_sources CONFIGURE_DEPENDS ${S}/tests/host/rld/images/*)
add_custom_command(OUTPUT ${rld_images}/made
  COMMAND ${S}/tests/host/rld/images/make.sh ${CMAKE_C_COMPILER} ${KAOS_LLVM_ROOT}/bin/ld.lld
          ${S}/tests/host/rld/images ${S}/system/runtime/crt ${rld_images}
  COMMAND ${CMAKE_COMMAND} -E touch ${rld_images}/made
  DEPENDS ${rld_image_sources} ${S}/system/runtime/crt/abi_note.inc ${S}/system/runtime/crt/abi_version.inc VERBATIM)
add_custom_target(rld_images ALL DEPENDS ${rld_images}/made)
set(rld_sources ${S}/tests/host/rld/rld_test.cpp ${S}/tests/host/rld/fake.cpp ${rld_src}/linker.cpp
  ${rld_src}/heap.cpp ${S}/system/libs/imageload/src/error_text.cpp)
# KaOS's <dlfcn.h> alone, for its numbers: the rest of that directory would hide the host's.
configure_file(${S}/system/runtime/libroot/include/dlfcn.h ${CMAKE_BINARY_DIR}/rld-include/dlfcn.h COPYONLY)
function(kaos_rld_target exe)
  target_include_directories(${exe} BEFORE PRIVATE ${CMAKE_BINARY_DIR}/rld-include ${rld_src} ${S}/tests/host/rld ${S}/system/libs/imageload/include)
  target_compile_definitions(${exe} PRIVATE KAOS_RLD_IMAGES="${rld_images}")
  add_dependencies(${exe} rld_images)
endfunction()
kaos_add_ktest(rld_test SOURCES ${rld_sources} LIBS kaos_elf kaos_startup LABELS h1)
kaos_rld_target(rld_test)
foreach(c "scope;KAOS_RLD_FLAW_DEPTH_FIRST;rld_scope;order;the program sees c's symbol, not b's"
          "private;KAOS_RLD_FLAW_PRIVATE;rld_scope;private_version;the program outside /system was loaded"
          "tls;KAOS_RLD_FLAW_TLS_PLAIN_ALIGN;rld_tls;static_offsets;the program's block is not where the linker assumed"
          "dtv;KAOS_RLD_FLAW_STALE_BLOCK;rld_dtv;reused_number;an image has the variables of the one")
  list(POP_FRONT c name define suite case says)
  add_executable(rld_test_flaw_${name} ${rld_sources} $<TARGET_OBJECTS:kaos_ktest_hosted>)
  target_link_libraries(rld_test_flaw_${name} PRIVATE kaos_ktest kaos_elf kaos_startup)
  target_compile_definitions(rld_test_flaw_${name} PRIVATE ${define}=1)
  kaos_rld_target(rld_test_flaw_${name})
  add_test(NAME rld_test.control-${name} COMMAND rld_test_flaw_${name} --suite ${suite} --case ${case})
  set_tests_properties(rld_test.control-${name} PROPERTIES LABELS "ktest;h1" PASS_REGULAR_EXPRESSION "${says}")
endforeach()

# ---- P2.init: the service table, the supervisor, the servers' own parts ----
include(${CMAKE_CURRENT_LIST_DIR}/services.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/devices.cmake)

# ---- P2.registrar ----
include(${CMAKE_CURRENT_LIST_DIR}/registrar.cmake)

# ---- P2.kfscore: KFS on the host ----
include(${CMAKE_CURRENT_LIST_DIR}/storage.cmake)

# ---- P2.boardkit: the SD card, the boot script, the board harness ----
include(${CMAKE_CURRENT_LIST_DIR}/boards.cmake)

# ---- P2.libsys: tier H3 (LLD-12.2) ----
include(${CMAKE_CURRENT_LIST_DIR}/h3.cmake)
