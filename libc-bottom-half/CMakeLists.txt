add_subdirectory(clocks)
add_subdirectory(mman)
add_subdirectory(getpid)
add_subdirectory(signal)

# =============================================================================
# sysroot headers from the bottom half
#
if(WASI_SDK_VERSION)
  set(__wasi_sdk_version__ ${WASI_SDK_VERSION})
  if (WASI_SDK_VERSION MATCHES "([0-9]+)\\..*")
    set(__wasi_sdk_major__ ${CMAKE_MATCH_1})
  endif()
endif()
if(TARGET_TRIPLE STREQUAL "wasm32-wasip1-threads")
  set(__wasi_pthread_exit__ 1)
endif()
configure_file(headers/public/wasi/version.h.in ${SYSROOT_INC}/wasi/version.h)
add_custom_target(sysroot-wasi-snapshot-header DEPENDS ${SYSROOT_INC}/wasi/version.h)
add_dependencies(sysroot_inc sysroot-wasi-snapshot-header)

file(
  GLOB_RECURSE globbed_headers
  RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
  CONFIGURE_DEPENDS
  headers/public/*.h
)

if (NOT (WASI STREQUAL "p2"))
  list(REMOVE_ITEM globbed_headers headers/public/wasi/__generated_wasip2.h)
endif()

if (NOT (WASI STREQUAL "p3"))
  list(REMOVE_ITEM globbed_headers headers/public/wasi/__generated_wasip3.h)
endif()

if (NOT (WEB STREQUAL "p2"))
  list(REMOVE_ITEM globbed_headers headers/public/wasi/__generated_webp2.h)
endif()

# Waffle: fork() as a call, for programs with threads.
if (NOT (TARGET_TRIPLE STREQUAL "wasm32-wasip1-threads"))
  list(REMOVE_ITEM globbed_headers headers/public/wasi/waffle_fork_call.h)
endif()

# Waffle: Linux's filesystem magic numbers, which Preview 1's statfs reports.
if (NOT (WASI STREQUAL "p1"))
  list(REMOVE_ITEM globbed_headers headers/public/linux/magic.h)
endif()

foreach(header ${globbed_headers})
  string(REPLACE "headers/public/" "" dst ${header})
  add_sysroot_header(${header} ${dst})
endforeach()

file(
  GLOB_RECURSE globbed_private_headers
  RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
  CONFIGURE_DEPENDS
  headers/private/*.h
)

foreach(header ${globbed_private_headers})
  clang_format_file(${header})
endforeach()

# =============================================================================
# building bottom-half sources
#

set(bottom_half_sources
  cloudlibc/src/libc/dirent/closedir.c
  cloudlibc/src/libc/dirent/dirfd.c
  cloudlibc/src/libc/dirent/fdclosedir.c
  cloudlibc/src/libc/dirent/fdopendir.c
  cloudlibc/src/libc/dirent/opendirat.c
  cloudlibc/src/libc/dirent/readdir.c
  cloudlibc/src/libc/dirent/rewinddir.c
  cloudlibc/src/libc/dirent/scandirat.c
  cloudlibc/src/libc/dirent/seekdir.c
  cloudlibc/src/libc/dirent/telldir.c
  cloudlibc/src/libc/errno/errno.c
  cloudlibc/src/libc/fcntl/fcntl.c
  cloudlibc/src/libc/fcntl/openat.c
  cloudlibc/src/libc/fcntl/posix_fadvise.c
  cloudlibc/src/libc/fcntl/posix_fallocate.c
  cloudlibc/src/libc/poll/poll.c
  cloudlibc/src/libc/sched/sched_yield.c
  cloudlibc/src/libc/stdio/renameat.c
  cloudlibc/src/libc/stdlib/_Exit.c
  cloudlibc/src/libc/sys/ioctl/ioctl.c
  cloudlibc/src/libc/sys/select/pselect.c
  cloudlibc/src/libc/sys/select/select.c
  cloudlibc/src/libc/sys/stat/fstat.c
  cloudlibc/src/libc/sys/stat/fstatat.c
  cloudlibc/src/libc/sys/stat/futimens.c
  cloudlibc/src/libc/sys/stat/mkdirat.c
  cloudlibc/src/libc/sys/stat/utimensat.c
  cloudlibc/src/libc/sys/time/gettimeofday.c
  cloudlibc/src/libc/sys/uio/preadv.c
  cloudlibc/src/libc/sys/uio/pwritev.c
  cloudlibc/src/libc/sys/uio/readv.c
  cloudlibc/src/libc/sys/uio/writev.c
  cloudlibc/src/libc/time/CLOCK_BOOTTIME.c
  cloudlibc/src/libc/time/CLOCK_BOOTTIME_ALARM.c
  cloudlibc/src/libc/time/CLOCK_MONOTONIC.c
  cloudlibc/src/libc/time/CLOCK_PROCESS_CPUTIME_ID.c
  cloudlibc/src/libc/time/CLOCK_REALTIME.c
  cloudlibc/src/libc/time/CLOCK_REALTIME_ALARM.c
  cloudlibc/src/libc/time/CLOCK_THREAD_CPUTIME_ID.c
  cloudlibc/src/libc/time/clock_getres.c
  cloudlibc/src/libc/time/clock_gettime.c
  cloudlibc/src/libc/time/clock_nanosleep.c
  cloudlibc/src/libc/time/nanosleep.c
  cloudlibc/src/libc/time/time.c
  cloudlibc/src/libc/unistd/faccessat.c
  cloudlibc/src/libc/unistd/fdatasync.c
  cloudlibc/src/libc/unistd/fsync.c
  cloudlibc/src/libc/unistd/ftruncate.c
  cloudlibc/src/libc/unistd/linkat.c
  cloudlibc/src/libc/unistd/lseek.c
  cloudlibc/src/libc/unistd/pread.c
  cloudlibc/src/libc/unistd/pwrite.c
  cloudlibc/src/libc/unistd/read.c
  cloudlibc/src/libc/unistd/readlinkat.c
  cloudlibc/src/libc/unistd/sleep.c
  cloudlibc/src/libc/unistd/symlinkat.c
  cloudlibc/src/libc/unistd/unlinkat.c
  cloudlibc/src/libc/unistd/usleep.c
  cloudlibc/src/libc/unistd/write.c
  sources/__errno_location.c
  sources/__main_argc_argv.c
  sources/__main_void.c
  sources/__wasilibc_dt.c
  sources/__wasilibc_environ.c
  sources/__wasilibc_fd_renumber.c
  sources/__wasilibc_initialize_environ.c
  sources/__wasilibc_random.c
  sources/__wasilibc_real.c
  sources/__wasilibc_report_error.c
  sources/__wasilibc_rmdirat.c
  sources/__wasilibc_tell.c
  sources/__wasilibc_unlinkat.c
  sources/abort.c
  sources/at_fdcwd.c
  sources/at_fdcwd_opendirat.c
  sources/chdir.c
  sources/complex-builtins.c
  sources/dup.c
  sources/environ.c
  sources/errno.c
  sources/find_relpath.c
  sources/getcwd.c
  sources/getentropy.c
  sources/getrandom.c
  sources/isatty.c
  sources/math/fmin-fmax.c
  sources/math/math-builtins.c
  sources/pipe.c
  sources/posix.c
  sources/ppoll.c
  sources/preopens.c
  sources/reallocarray.c
  sources/sbrk.c
  sources/truncate.c
  sources/utf8.c
  sources/waffle-abort.c
  sources/waffle-poll-mask.c
  sources/waffle-signal-dispatch.s
  sources/waffle-signal-mask.c
  sources/waffle-signal-ops.c
  sources/waffle-signal-wait.c
  sources/waffle-signal.c
  sources/waffle-sigsuspend.c
  sources/__cabi_realloc_wrapper.S
)

if (TARGET_TRIPLE MATCHES "-threads$")
  list(APPEND bottom_half_sources sources/wasip1-thread-spawn.c)
endif()

if (WASI STREQUAL "p1")
  list(APPEND bottom_half_sources
    cloudlibc/src/libc/sys/socket/getsockopt.c
    cloudlibc/src/libc/sys/socket/recv.c
    cloudlibc/src/libc/sys/socket/send.c
    cloudlibc/src/libc/sys/socket/shutdown.c
    sources/accept-wasip1.c
    sources/command-args.c
    sources/memfd_create.c
    sources/progname.c
    sources/waffle-fs-hooks.c
    sources/__waffle_process_default.c
    sources/waffle_chmod.c
    sources/waffle_identity.c
    sources/waffle_mkfifo.c
    sources/waffle_modes.c
    sources/waffle_mount.c
    sources/waffle_statfs.c
    sources/waffle_sync.c
    sources/waffle_sysinfo.c
    sources/waffle_rlimit.c
    sources/waffle-tty.c
    sources/waffle-tty-hooks.c
  )
else()
  list(APPEND bottom_half_sources
    sources/accept.c
    sources/bind.c
    sources/connect.c
    sources/descriptor_table.c
    sources/file_utils.c
    sources/getsockpeername.c
    sources/listen.c
    sources/recv.c
    sources/send.c
    sources/shutdown.c
    sources/socket.c
    sources/sockopt.c
  )
endif()

if (WASI STREQUAL "p2" OR WASI STREQUAL "p3")
  list(APPEND bottom_half_sources
    sources/file.c
    sources/netdb.c
    sources/sockets_utils.c
    sources/tcp.c
    sources/udp.c
  )
endif()

# wasip2-specific
if(WASI STREQUAL "p2")
  list(APPEND bottom_half_sources
    sources/wasip2.c
    sources/wasip2_stdio.c
  )
endif()

# wasip3-specific
if (WASI STREQUAL "p3")
  list(APPEND bottom_half_sources
    sources/wasip3.c
    sources/wasip3_block_on.c
    sources/wasip3_stdio.c
  )
endif()

# Waffle: the group database and ownership calls for its single principal.
if (WASI STREQUAL "p1")
  list(APPEND bottom_half_sources
    sources/__waffle_locks_default.c
    sources/__waffle_sockets_default.c
    sources/flock.c
    sources/waffle-epoll.c
    sources/waffle-epoll-mask.c
    sources/waffle-eventfd.c
    sources/waffle-inotify.c
    sources/waffle-signalfd.c
    sources/waffle-timerfd.c
    sources/waffle-timers.c
    sources/waffle_chown.c
    sources/waffle_group.c
    sources/waffle_h_errno.c
    sources/waffle_netdb_stubs.c
  )
endif()

# webp2-specific
if (WEB STREQUAL "p2")
  list(APPEND bottom_half_sources
    sources/webp2.c
    sources/webp2_stdio.c
  )
endif()

if (HAVE_WASM_LIBCALL_THREAD_CONTEXT)
  list(APPEND bottom_half_sources
    sources/__wasm_task_hook.S
    sources/wasip3_tls.c
    sources/task_context.c
  )
endif()

# Don't export symbols of generated code in shared libraries, so specifically
# pass `-fvisibility=hidden`.
set_source_files_properties(sources/wasip2.c PROPERTIES
  COMPILE_OPTIONS -fvisibility=hidden)
set_source_files_properties(sources/wasip3.c PROPERTIES
  COMPILE_OPTIONS -fvisibility=hidden)
set_source_files_properties(sources/webp2.c PROPERTIES
  COMPILE_OPTIONS -fvisibility=hidden)
set_source_files_properties(
  sources/waffle-signal-mask.c
  sources/waffle-signal-ops.c
  sources/waffle-signal-wait.c
  PROPERTIES COMPILE_OPTIONS -ffunction-sections)
set_source_files_properties(
  sources/waffle-fs-hooks.c
  sources/waffle-timers.c
  sources/waffle-eventfd.c
  sources/waffle-inotify.c
  sources/waffle-timerfd.c
  sources/waffle-signalfd.c
  sources/waffle-epoll.c
  sources/waffle-epoll-mask.c
  sources/waffle-poll-mask.c
  PROPERTIES COMPILE_OPTIONS -ffunction-sections)

add_object_library(bottom-half ${bottom_half_sources})
foreach(obj bottom-half-shared bottom-half-static)
  target_link_libraries(${obj} PUBLIC musl-top-half-interface)
  target_include_directories(${obj} PRIVATE
    cloudlibc/src/include
    cloudlibc/src
    headers/private
  )
endforeach()

# Waffle: what fork() and __waffle_fork_call share, and the latter. libc.a holds them after all
# others (libc_last_objects): they define hooks that other members reach weakly, and wasm-ld
# numbers a hook without a definition where it first sees the name. So a program that uses
# neither fork keeps its bytes.
if (TARGET_TRIPLE STREQUAL "wasm32-wasip1-threads")
  add_library(waffle-fork-call OBJECT EXCLUDE_FROM_ALL
    sources/waffle-fork-call.c
    sources/waffle-fork-state.c
  )
  target_link_libraries(waffle-fork-call PRIVATE musl-top-half-interface)
  target_include_directories(waffle-fork-call PRIVATE headers/private)
  add_dependencies(waffle-fork-call sysroot_inc)
endif()


# =============================================================================
# startup objects
#
# This is the logic for building `crt1{,-reactor,-command}.o` objects which
# Clang will link by default based on compiler flags. These are compiled into
# "object libraries" with CMake and then they're copied into the final location
# with adjustments based on WASI versions.

set(crt_sources crt/crt1-reactor.c crt/crt1-command.c)

foreach(file ${crt_sources})
  cmake_path(GET file STEM stem)
  add_library(${stem} OBJECT ${file})
  clang_format_target(${stem})
  target_link_libraries(${stem} PRIVATE musl-top-half-interface)
  set_pic(${stem})
  target_compile_options(${stem} PRIVATE -fvisibility=default -fno-lto)
  target_include_directories(${stem} PRIVATE headers/private)
endforeach()

set(crt_sysroot ${SYSROOT}/lib/${TARGET_TRIPLE})

# crt1-reactor.o is a straight copy of what CMake produces
add_custom_command(
  OUTPUT ${crt_sysroot}/crt1-reactor.o
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:crt1-reactor> ${crt_sysroot}/crt1-reactor.o
  DEPENDS crt1-reactor $<TARGET_OBJECTS:crt1-reactor>
)

if (WASI STREQUAL "p1")
  # crt1-command.o is a straight copy of what CMake produces
  add_custom_command(
    OUTPUT ${crt_sysroot}/crt1-command.o
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:crt1-command> ${crt_sysroot}/crt1-command.o
    DEPENDS crt1-command $<TARGET_OBJECTS:crt1-command>
  )
  add_library(waffle-main-envp OBJECT sources/waffle-main-envp.c)
  target_link_libraries(waffle-main-envp PRIVATE musl-top-half-interface)
  set_pic(waffle-main-envp)
  target_compile_options(waffle-main-envp PRIVATE -fvisibility=default -fno-lto)
  target_include_directories(waffle-main-envp PRIVATE headers/private)
  add_custom_command(
    OUTPUT ${crt_sysroot}/waffle-main-envp.o
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:waffle-main-envp> ${crt_sysroot}/waffle-main-envp.o
    DEPENDS waffle-main-envp $<TARGET_OBJECTS:waffle-main-envp>
  )
  add_library(waffle-process OBJECT sources/waffle-process.c)
  target_link_libraries(waffle-process PRIVATE musl-top-half-interface)
  set_pic(waffle-process)
  target_compile_options(waffle-process PRIVATE -fvisibility=default -fno-lto -ffunction-sections)
  target_include_directories(waffle-process PRIVATE headers/private)
  target_compile_definitions(waffle-process PRIVATE _WASI_EMULATED_SIGNAL)
  add_custom_command(
    OUTPUT ${crt_sysroot}/waffle-process.o
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:waffle-process> ${crt_sysroot}/waffle-process.o
    DEPENDS waffle-process $<TARGET_OBJECTS:waffle-process>
  )
  add_library(waffle-locks OBJECT sources/waffle-locks.c)
  target_link_libraries(waffle-locks PRIVATE musl-top-half-interface)
  set_pic(waffle-locks)
  target_compile_options(waffle-locks PRIVATE -fvisibility=default -fno-lto)
  target_include_directories(waffle-locks PRIVATE headers/private)
  add_custom_command(
    OUTPUT ${crt_sysroot}/waffle-locks.o
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:waffle-locks> ${crt_sysroot}/waffle-locks.o
    DEPENDS waffle-locks $<TARGET_OBJECTS:waffle-locks>
  )
  add_library(waffle-fork OBJECT sources/waffle-fork.c)
  target_link_libraries(waffle-fork PRIVATE musl-top-half-interface)
  set_pic(waffle-fork)
  target_compile_options(waffle-fork PRIVATE
    -fvisibility=default -fno-lto -O2
    "SHELL:-mllvm -wasm-enable-sjlj"
    "SHELL:-mllvm -wasm-use-legacy-eh=false"
  )
  target_include_directories(waffle-fork PRIVATE headers/private)
  add_custom_command(
    OUTPUT ${crt_sysroot}/waffle-fork.o
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:waffle-fork> ${crt_sysroot}/waffle-fork.o
    DEPENDS waffle-fork $<TARGET_OBJECTS:waffle-fork>
  )
  add_library(waffle-continuation-fork OBJECT sources/waffle-continuation-fork.c)
  target_link_libraries(waffle-continuation-fork PRIVATE musl-top-half-interface)
  set_pic(waffle-continuation-fork)
  target_compile_options(waffle-continuation-fork PRIVATE -fvisibility=default -fno-lto)
  target_include_directories(waffle-continuation-fork PRIVATE headers/private)
  add_custom_command(
    OUTPUT ${crt_sysroot}/waffle-continuation-fork.o
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:waffle-continuation-fork> ${crt_sysroot}/waffle-continuation-fork.o
    DEPENDS waffle-continuation-fork $<TARGET_OBJECTS:waffle-continuation-fork>
  )
  add_library(waffle-idle-sleep OBJECT sources/waffle-idle-sleep.c)
  target_link_libraries(waffle-idle-sleep PRIVATE musl-top-half-interface)
  set_pic(waffle-idle-sleep)
  target_compile_options(waffle-idle-sleep PRIVATE
    -fvisibility=default -fno-lto -ffunction-sections -fdata-sections)
  target_include_directories(waffle-idle-sleep PRIVATE headers/private)
  add_custom_command(
    OUTPUT ${crt_sysroot}/waffle-idle-sleep.o
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:waffle-idle-sleep> ${crt_sysroot}/waffle-idle-sleep.o
    DEPENDS waffle-idle-sleep $<TARGET_OBJECTS:waffle-idle-sleep>
  )
  add_library(waffle-sockets OBJECT sources/waffle-sockets.c sources/waffle-ifaddrs.c)
  target_link_libraries(waffle-sockets PRIVATE musl-top-half-interface)
  set_pic(waffle-sockets)
  target_compile_options(waffle-sockets PRIVATE
    -fvisibility=default -fno-lto -ffunction-sections -fdata-sections)
  target_compile_definitions(waffle-sockets PRIVATE __waffle_relocatable_object)
  target_include_directories(waffle-sockets PRIVATE headers/private)
  # waffle-sockets.o is one relocatable link of the socket calls and musl's
  # resolver (waffle-resolver in libc-top-half). wasm-ld -r keeps every
  # function and data section apart, so a final --gc-sections link drops what
  # the program never reaches. wasm-ld -r rejects thread-local accesses to
  # symbols defined elsewhere, so __waffle_relocatable_object makes errno and
  # h_errno go through their accessors (musl/src/include/{errno,netdb}.h).
  # Ask the selected compiler which wasm-ld it links with, so a Clang
  # reached through a symlink or wrapper still finds its own linker. A
  # -DWASM_LD=<path> on the command line overrides the lookup.
  if (NOT WASM_LD)
    execute_process(
      COMMAND ${CMAKE_C_COMPILER} --target=${TARGET_TRIPLE} --print-prog-name=wasm-ld
      OUTPUT_VARIABLE WASM_LD
      OUTPUT_STRIP_TRAILING_WHITESPACE
      COMMAND_ERROR_IS_FATAL ANY)
  endif()
  if (NOT IS_ABSOLUTE "${WASM_LD}" OR NOT EXISTS "${WASM_LD}")
    message(FATAL_ERROR "wasm-ld not found: ${CMAKE_C_COMPILER} reports '${WASM_LD}'")
  endif()
  add_custom_command(
    OUTPUT ${crt_sysroot}/waffle-sockets.o
    COMMAND ${WASM_LD} -r -o ${crt_sysroot}/waffle-sockets.o
      $<TARGET_OBJECTS:waffle-sockets> $<TARGET_OBJECTS:waffle-resolver>
    DEPENDS waffle-sockets waffle-resolver
      $<TARGET_OBJECTS:waffle-sockets> $<TARGET_OBJECTS:waffle-resolver>
    COMMAND_EXPAND_LISTS
  )
  set(waffle_startup_objects ${crt_sysroot}/waffle-main-envp.o ${crt_sysroot}/waffle-process.o ${crt_sysroot}/waffle-locks.o ${crt_sysroot}/waffle-fork.o ${crt_sysroot}/waffle-continuation-fork.o ${crt_sysroot}/waffle-idle-sleep.o ${crt_sysroot}/waffle-sockets.o)
else()
  set(waffle_startup_objects)
  if (WASI STREQUAL "p2")
    set(witdir wasi/p2/wit)
    set(world wasi:cli/command@${wasip2-version})
  elseif (WASI STREQUAL "p3")
    set(witdir wasi/p3/wit)
    set(world wasi:cli/command@${wasip3-version})
  elseif (WEB STREQUAL "p2")
    set(witdir web/p2/wit)
    set(world command)
  else()
    message(FATAL_ERROR "Unknown WASI version: ${WASI}")
  endif()

  # wasip2+: crt1-command.o is modified from what CMake produces to
  # additionally have a custom section representing the type information needed
  # for its contained export. This is the `wasi:cli/run` interface, for example.
  #
  # TODO: ideally this wouldn't need `wasm-tools` as that's an extra build tool
  # needed here and it's best to slim down dependencies as much as possible.
  # This additionally requires downloading/vendoring WITs which isn't great.
  # Ideally the type information embedded here would be referenced dierctly in
  # `crt1-command.c` itself in the source. That would likely require some
  # combination of `__asm__` and `#embed` but I at least couldn't figure out how
  # to get that working. I'm also not aware of a way to, in Clang, define a
  # global in C that goes into a custom section in the output object. Another
  # possible route would be to use the `--relocatable` option of `wasm-ld,` but
  # it looks like that loses `__attribute__((export_name("...")))` information
  # which this object file relies on. As a workaround `wasm-tools` is used for
  # now. If you, dear reader, know of how to do this in the C source itself
  # please feel free to open an issue or a PR and maintainers can work with you
  # on getting that integrated.
  add_custom_command(
    OUTPUT ${crt_sysroot}/crt1-command.o
    COMMAND
      ${wasm_tools} component embed
        ${CMAKE_SOURCE_DIR}/${witdir}
        $<TARGET_OBJECTS:crt1-command>
        --world ${world}
        -o ${crt_sysroot}/crt1-command.o
    DEPENDS crt1-command $<TARGET_OBJECTS:crt1-command> wasm-tools
  )
endif()

# Provide a plain crt1.o for toolchain compatibility, identical to
# `crt1-command.c`
add_custom_command(
  OUTPUT ${crt_sysroot}/crt1.o
  COMMAND ${CMAKE_COMMAND} -E copy ${crt_sysroot}/crt1-command.o ${crt_sysroot}/crt1.o
  DEPENDS ${crt_sysroot}/crt1-command.o
)

set(startup_objects
  ${crt_sysroot}/crt1-reactor.o
  ${crt_sysroot}/crt1-command.o
  ${crt_sysroot}/crt1.o
  ${waffle_startup_objects}
)
add_custom_target(sysroot-startup-objects DEPENDS ${startup_objects})
add_dependencies(sysroot sysroot-startup-objects)
