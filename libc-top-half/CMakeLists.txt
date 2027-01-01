# Disable some warnings in this third-party code.
add_compile_options(
  -Wno-bitwise-op-parentheses
  -Wno-dangling-else
  -Wno-ignored-attributes
  -Wno-ignored-pragmas
  -Wno-logical-op-parentheses
  -Wno-missing-braces
  -Wno-parentheses
  -Wno-shift-op-parentheses
  -Wno-sign-compare
  -Wno-string-plus-int
  -Wno-unknown-pragmas
  -Wno-unused-but-set-variable
  -Wno-unused-function
  -Wno-unused-parameter
  -Wno-unused-variable
)

# Dummy interface library which helps configure headers/options for internal
# libraries below.
add_library(musl-top-half-interface INTERFACE)
target_include_directories(musl-top-half-interface INTERFACE
  musl/src/include
  musl/src/internal
  musl/arch/wasm32
  musl/arch/generic
  headers/private)
add_dependencies(musl-top-half-interface sysroot_inc)

# =============================================================================
# sysroot headers from the top-half
#

# Generates `bits/alltypes.h` from the input sed script.
find_program(SED sed REQUIRED)
add_custom_command(
  OUTPUT ${SYSROOT_INC}/bits/alltypes.h
  COMMAND ${CMAKE_COMMAND} -E make_directory ${SYSROOT_INC}/bits
  COMMAND
    ${SED} -f musl/tools/mkalltypes.sed
      musl/arch/wasm32/bits/alltypes.h.in
      musl/include/alltypes.h.in
      > ${SYSROOT_INC}/bits/alltypes.h
  WORKING_DIRECTORY
    ${CMAKE_CURRENT_SOURCE_DIR}
  DEPENDS
    musl/tools/mkalltypes.sed
    musl/arch/wasm32/bits/alltypes.h.in
    musl/include/alltypes.h.in
)
add_custom_target(sysroot-bits-alltypes DEPENDS ${SYSROOT_INC}/bits/alltypes.h)
add_dependencies(sysroot_inc sysroot-bits-alltypes)

file(GLOB_RECURSE globbed_headers RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS
  # Copy in the bulk of musl's public header files.
  musl/include/*.h
  # Copy in the musl's "bits" header files.
  musl/arch/generic/bits/*.h
  musl/arch/wasm32/bits/*.h
)

list(REMOVE_ITEM globbed_headers
  # Use the compiler's version of these headers.
  musl/include/stdarg.h
  musl/include/stddef.h

  # Use the WASI errno definitions.
  musl/arch/generic/bits/errno.h

  # Remove headers that aren't supported yet or that aren't relevant for WASI.
  musl/arch/generic/bits/dirent.h
  musl/arch/generic/bits/fcntl.h
  musl/arch/generic/bits/ioctl.h
  musl/arch/generic/bits/ipc.h
  musl/arch/generic/bits/kd.h
  musl/arch/generic/bits/limits.h
  musl/arch/generic/bits/link.h
  musl/arch/generic/bits/msg.h
  musl/arch/generic/bits/ptrace.h
  musl/arch/generic/bits/sem.h
  musl/arch/generic/bits/shm.h
  musl/arch/generic/bits/soundcard.h
  musl/arch/generic/bits/statfs.h
  musl/arch/generic/bits/vt.h
  musl/include/aio.h
  musl/include/elf.h
  musl/include/grp.h
  musl/include/lastlog.h
  musl/include/libintl.h
  musl/include/link.h
  musl/include/mntent.h
  musl/include/net/ethernet.h
  musl/include/net/if.h
  musl/include/net/if_arp.h
  musl/include/net/route.h
  musl/include/netinet/ether.h
  musl/include/netinet/if_ether.h
  musl/include/paths.h
  musl/include/resolv.h
  musl/include/scsi/scsi.h
  musl/include/scsi/scsi_ioctl.h
  musl/include/scsi/sg.h
  musl/include/shadow.h
  musl/include/sys/acct.h
  musl/include/sys/auxv.h
  musl/include/sys/cachectl.h
  musl/include/sys/epoll.h
  musl/include/sys/fanotify.h
  musl/include/sys/fsuid.h
  musl/include/sys/inotify.h
  musl/include/sys/io.h
  musl/include/sys/ipc.h
  musl/include/sys/kd.h
  musl/include/sys/klog.h
  musl/include/sys/membarrier.h
  musl/include/sys/mount.h
  musl/include/sys/msg.h
  musl/include/sys/mtio.h
  musl/include/sys/personality.h
  musl/include/sys/prctl.h
  musl/include/sys/procfs.h
  musl/include/sys/ptrace.h
  musl/include/sys/quota.h
  musl/include/sys/reboot.h
  musl/include/sys/sem.h
  musl/include/sys/sendfile.h
  musl/include/sys/shm.h
  musl/include/sys/signalfd.h
  musl/include/sys/soundcard.h
  musl/include/sys/statfs.h
  musl/include/sys/swap.h
  musl/include/sys/syslog.h
  musl/include/sys/sysmacros.h
  musl/include/sys/timerfd.h
  musl/include/sys/ucontext.h
  musl/include/sys/user.h
  musl/include/sys/vfs.h
  musl/include/sys/vt.h
  musl/include/sys/xattr.h
  musl/include/syslog.h
  musl/include/ucontext.h
  musl/include/ulimit.h
  musl/include/utmp.h
  musl/include/utmpx.h
  musl/include/wait.h
  musl/include/wordexp.h
)

# Waffle installs netdb.h on p1; its resolver is in waffle-sockets.o.
if(WEB STREQUAL "p2")
  list(REMOVE_ITEM globbed_headers
    musl/include/netdb.h
  )
endif()

foreach(header ${globbed_headers})
  if(${header} MATCHES "^musl/include/")
    string(REPLACE "musl/include/" "" dst ${header})
  elseif(${header} MATCHES "^musl/arch/generic/bits/")
    string(REPLACE "musl/arch/generic/" "" dst ${header})
  elseif(${header} MATCHES "^musl/arch/wasm32/bits/")
    string(REPLACE "musl/arch/wasm32/" "" dst ${header})
  else()
    message(FATAL_ERROR "Unhandled header file path: ${header}")
  endif()
  add_sysroot_header(${header} ${dst})
endforeach()

# Waffle installs these headers, which upstream leaves out, and provides what
# they declare (see the Waffle patch).
add_sysroot_header(musl/include/grp.h grp.h)
add_sysroot_header(musl/include/paths.h paths.h)
add_sysroot_header(musl/include/syslog.h syslog.h)
add_sysroot_header(musl/include/sys/syslog.h sys/syslog.h)

# Waffle's extended stat returns device numbers in musl's dev_t layout.
if (TARGET_TRIPLE STREQUAL "wasm32-wasip1" OR TARGET_TRIPLE STREQUAL "wasm32-wasip1-threads")
  add_sysroot_header(musl/include/sys/sysmacros.h sys/sysmacros.h)
endif()

# Waffle: <resolv.h> declares the res_* and dn_* calls in waffle-sockets.o,
# <sys/reboot.h> declares reboot(2) in waffle-process.o, and the Linux event
# headers declare epoll/inotify/timerfd/signalfd wrappers in libc.a.
if (WASI STREQUAL "p1")
  add_sysroot_header(musl/include/net/if.h net/if.h)
  add_sysroot_header(musl/include/resolv.h resolv.h)
  add_sysroot_header(musl/include/sys/reboot.h sys/reboot.h)
  add_sysroot_header(musl/include/sys/epoll.h sys/epoll.h)
  add_sysroot_header(musl/include/sys/inotify.h sys/inotify.h)
  add_sysroot_header(musl/include/sys/signalfd.h sys/signalfd.h)
  add_sysroot_header(musl/include/sys/timerfd.h sys/timerfd.h)
  # statfs and fstatfs on runtime_fs, with statvfs derived from them; mount
  # declarations whose calls fail with EPERM; and musl's empty utmp database.
  add_sysroot_header(musl/arch/generic/bits/statfs.h bits/statfs.h)
  add_sysroot_header(musl/include/sys/statfs.h sys/statfs.h)
  add_sysroot_header(musl/include/sys/vfs.h sys/vfs.h)
  add_sysroot_header(musl/include/sys/mount.h sys/mount.h)
  add_sysroot_header(musl/include/utmp.h utmp.h)
  add_sysroot_header(musl/include/utmpx.h utmpx.h)
endif()

# =============================================================================
# Object libraries for in-tree source files
#

set(top_half_sources
  musl/src/dirent/alphasort.c
  musl/src/dirent/versionsort.c
  musl/src/env/__init_tls.c
  musl/src/env/__stack_chk_fail.c
  musl/src/env/clearenv.c
  musl/src/env/getenv.c
  musl/src/env/putenv.c
  musl/src/env/setenv.c
  musl/src/env/unsetenv.c
  musl/src/errno/strerror.c
  musl/src/exit/assert.c
  musl/src/exit/at_quick_exit.c
  musl/src/exit/atexit.c
  musl/src/exit/exit.c
  musl/src/exit/quick_exit.c
  musl/src/fcntl/creat.c
  musl/src/temp/__randname.c
  musl/src/temp/mkdtemp.c
  musl/src/temp/mkostemp.c
  musl/src/temp/mkostemps.c
  musl/src/temp/mkstemp.c
  musl/src/temp/mkstemps.c
  musl/src/temp/mktemp.c
  musl/src/termios/cfgetospeed.c
  musl/src/termios/cfmakeraw.c
  musl/src/termios/cfsetospeed.c
  musl/src/termios/cfsetspeed.c
  musl/src/termios/tcflow.c
  musl/src/termios/tcflush.c
  musl/src/termios/tcgetattr.c
  musl/src/termios/tcgetsid.c
  musl/src/termios/tcsendbreak.c
  musl/src/termios/tcsetattr.c
  musl/src/unistd/ctermid.c
  musl/src/fenv/fegetexceptflag.c
  musl/src/fenv/feholdexcept.c
  musl/src/fenv/fenv.c
  musl/src/fenv/fesetexceptflag.c
  musl/src/fenv/fesetround.c
  musl/src/fenv/feupdateenv.c
  musl/src/internal/defsysinfo.c
  musl/src/internal/intscan.c
  musl/src/internal/libc.c
  musl/src/internal/shgetc.c
  musl/src/legacy/getpagesize.c
  musl/src/misc/a64l.c
  musl/src/misc/basename.c
  musl/src/misc/dirname.c
  musl/src/misc/ffs.c
  musl/src/misc/ffsl.c
  musl/src/misc/ffsll.c
  musl/src/misc/fmtmsg.c
  musl/src/misc/getdomainname.c
  musl/src/misc/gethostid.c
  musl/src/misc/getopt.c
  musl/src/misc/getopt_long.c
  musl/src/misc/getsubopt.c
  musl/src/misc/nftw.c
  musl/src/misc/realpath.c
  musl/src/misc/syslog.c
  musl/src/misc/uname.c
  musl/src/network/htonl.c
  musl/src/network/htons.c
  musl/src/network/in6addr_any.c
  musl/src/network/in6addr_loopback.c
  musl/src/network/inet_addr.c
  musl/src/network/inet_aton.c
  musl/src/network/inet_legacy.c
  musl/src/network/inet_ntoa.c
  musl/src/network/inet_ntop.c
  musl/src/network/inet_pton.c
  musl/src/network/ntohl.c
  musl/src/network/ntohs.c
  musl/src/stat/futimesat.c
  musl/src/thread/common/__lock.c
  musl/src/thread/common/__wait.c
  musl/src/thread/common/__timedwait.c
  musl/src/thread/common/default_attr.c
  musl/src/thread/common/pthread_attr_destroy.c
  musl/src/thread/common/pthread_attr_get.c
  musl/src/thread/common/pthread_attr_init.c
  musl/src/thread/common/pthread_attr_setdetachstate.c
  musl/src/thread/common/pthread_attr_setguardsize.c
  musl/src/thread/common/pthread_attr_setschedparam.c
  musl/src/thread/common/pthread_attr_setstack.c
  musl/src/thread/common/pthread_attr_setstacksize.c
  musl/src/thread/common/pthread_barrierattr_destroy.c
  musl/src/thread/common/pthread_barrierattr_init.c
  musl/src/thread/common/pthread_barrierattr_setpshared.c
  musl/src/thread/common/pthread_barrier_wait.c
  musl/src/thread/common/pthread_barrier_destroy.c
  musl/src/thread/common/pthread_barrier_init.c
  musl/src/thread/common/pthread_cancel.c
  musl/src/thread/common/pthread_cleanup_push.c
  musl/src/thread/common/pthread_condattr_destroy.c
  musl/src/thread/common/pthread_condattr_init.c
  musl/src/thread/common/pthread_condattr_setclock.c
  musl/src/thread/common/pthread_condattr_setpshared.c
  musl/src/thread/common/pthread_equal.c
  musl/src/thread/common/pthread_getattr_np.c
  musl/src/thread/common/pthread_getspecific.c
  musl/src/thread/common/pthread_key_create.c
  musl/src/thread/common/pthread_mutex_destroy.c
  musl/src/thread/common/pthread_mutex_init.c
  musl/src/thread/common/pthread_mutexattr_destroy.c
  musl/src/thread/common/pthread_mutexattr_init.c
  musl/src/thread/common/pthread_mutexattr_setprotocol.c
  musl/src/thread/common/pthread_mutexattr_setpshared.c
  musl/src/thread/common/pthread_mutexattr_setrobust.c
  musl/src/thread/common/pthread_mutexattr_settype.c
  musl/src/thread/common/pthread_rwlock_destroy.c
  musl/src/thread/common/pthread_rwlock_init.c
  musl/src/thread/common/pthread_rwlockattr_destroy.c
  musl/src/thread/common/pthread_rwlockattr_init.c
  musl/src/thread/common/pthread_rwlockattr_setpshared.c
  musl/src/thread/common/pthread_self.c
  musl/src/thread/common/pthread_setcancelstate.c
  musl/src/thread/common/pthread_setcanceltype.c
  musl/src/thread/common/pthread_setspecific.c
  musl/src/thread/common/pthread_spin_destroy.c
  musl/src/thread/common/pthread_spin_init.c
  musl/src/thread/common/pthread_testcancel.c
  musl/src/thread/common/pthread_cond_broadcast.c
  musl/src/thread/common/pthread_cond_destroy.c
  musl/src/thread/common/pthread_cond_init.c
  musl/src/thread/common/pthread_cond_signal.c
  musl/src/thread/common/pthread_cond_timedwait.c
  musl/src/thread/common/pthread_cond_wait.c
  musl/src/thread/common/pthread_mutex_consistent.c
  musl/src/thread/common/pthread_mutex_getprioceiling.c
  musl/src/thread/common/pthread_mutex_setprioceiling.c
  musl/src/thread/common/pthread_mutex_lock.c
  musl/src/thread/common/pthread_mutex_timedlock.c
  musl/src/thread/common/pthread_mutex_trylock.c
  musl/src/thread/common/pthread_mutex_unlock.c
  musl/src/thread/common/pthread_once.c
  musl/src/thread/common/pthread_rwlock_rdlock.c
  musl/src/thread/common/pthread_rwlock_timedrdlock.c
  musl/src/thread/common/pthread_rwlock_timedwrlock.c
  musl/src/thread/common/pthread_rwlock_tryrdlock.c
  musl/src/thread/common/pthread_rwlock_trywrlock.c
  musl/src/thread/common/pthread_rwlock_unlock.c
  musl/src/thread/common/pthread_rwlock_wrlock.c
  musl/src/thread/common/pthread_spin_lock.c
  musl/src/thread/common/pthread_spin_trylock.c
  musl/src/thread/common/pthread_spin_unlock.c
  musl/src/thread/common/pthread_setconcurrency.c
  musl/src/thread/common/mtx_destroy.c
  musl/src/thread/common/mtx_init.c
  musl/src/thread/common/mtx_lock.c
  musl/src/thread/common/mtx_timedlock.c
  musl/src/thread/common/mtx_trylock.c
  musl/src/thread/common/mtx_unlock.c
  musl/src/thread/common/call_once.c
  musl/src/thread/common/cnd_broadcast.c
  musl/src/thread/common/cnd_destroy.c
  musl/src/thread/common/cnd_init.c
  musl/src/thread/common/cnd_signal.c
  musl/src/thread/common/cnd_timedwait.c
  musl/src/thread/common/cnd_wait.c
  musl/src/thread/common/thrd_create.c
  musl/src/thread/common/thrd_sleep.c
  musl/src/thread/common/thrd_join.c
  musl/src/thread/common/thrd_yield.c
  musl/src/thread/common/tss_create.c
  musl/src/thread/common/tss_delete.c
  musl/src/thread/common/tss_set.c
  musl/src/thread/common/sem_destroy.c
  musl/src/thread/common/sem_getvalue.c
  musl/src/thread/common/sem_init.c
  musl/src/thread/common/sem_post.c
  musl/src/thread/common/sem_timedwait.c
  musl/src/thread/common/sem_trywait.c
  musl/src/thread/common/sem_wait.c
  musl/src/thread/common/sem_open.c
  musl/src/thread/common/lock_ptc.c
  musl/src/thread/common/pthread_getcpuclockid.c
  musl/src/thread/common/pthread_getschedparam.c
  musl/src/thread/common/pthread_setschedparam.c
  musl/src/thread/common/pthread_setschedprio.c
  musl/src/time/__month_to_secs.c
  musl/src/time/__secs_to_tm.c
  musl/src/time/__tm_to_secs.c
  musl/src/time/__tz.c
  musl/src/time/__utc.c
  musl/src/time/__year_to_secs.c
  musl/src/time/asctime.c
  musl/src/time/asctime_r.c
  musl/src/time/ctime.c
  musl/src/time/ctime_r.c
  musl/src/time/difftime.c
  musl/src/time/ftime.c
  musl/src/time/getdate.c
  musl/src/time/gmtime.c
  musl/src/time/gmtime_r.c
  musl/src/time/localtime.c
  musl/src/time/localtime_r.c
  musl/src/time/mktime.c
  musl/src/time/strftime.c
  musl/src/time/strptime.c
  musl/src/time/timegm.c
  musl/src/time/timespec_get.c
  musl/src/time/wcsftime.c
  musl/src/unistd/gethostname.c
  musl/src/unistd/posix_close.c
  sources/arc4random.c
  sources/printscan_long_double.c
)

set(MUSL_PRINTSCAN_SOURCES
  musl/src/internal/floatscan.c
  musl/src/stdio/vfprintf.c
  musl/src/stdio/vfscanf.c
  musl/src/stdio/vfwprintf.c
  musl/src/stdlib/strtod.c
  musl/src/stdlib/wcstod.c)

set(MUSL_BULK_MEMORY_SOURCES
  musl/src/string/memcpy.c
  musl/src/string/memmove.c
  musl/src/string/memset.c)

# Note that cmake generally recommends against globbing sources, but there's so
# many here and this doesn't change enough that it feels worth it...
#
# THis also pulls in too many sources, so more are removed below.
file(GLOB globbed_sources RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS
  musl/src/complex/*.c
  musl/src/conf/*.c
  musl/src/crypt/*.c
  musl/src/ctype/*.c
  musl/src/locale/*.c
  musl/src/math/*.c
  musl/src/multibyte/*.c
  musl/src/prng/*.c
  musl/src/regex/*.c
  musl/src/search/*.c
  musl/src/stdio/*.c
  musl/src/stdlib/*.c
  musl/src/string/*.c
)
list(REMOVE_ITEM globbed_sources
  # handled below during printscan/bulk-memory library handling
  ${MUSL_PRINTSCAN_SOURCES}
  ${MUSL_BULK_MEMORY_SOURCES}
  # not needed and/or don't compile on wasi
  musl/src/complex/cimag.c
  musl/src/complex/cimagf.c
  musl/src/complex/cimagl.c
  musl/src/complex/creal.c
  musl/src/complex/crealf.c
  musl/src/complex/creall.c
  musl/src/locale/bind_textdomain_codeset.c
  musl/src/locale/dcngettext.c
  musl/src/locale/textdomain.c
  musl/src/math/__fpclassify.c
  musl/src/math/__fpclassifyf.c
  musl/src/math/__fpclassifyl.c
  musl/src/math/__signbit.c
  musl/src/math/__signbitf.c
  musl/src/math/__signbitl.c
  musl/src/math/ceil.c
  musl/src/math/ceilf.c
  musl/src/math/copysign.c
  musl/src/math/copysignf.c
  musl/src/math/fabs.c
  musl/src/math/fabsf.c
  musl/src/math/floor.c
  musl/src/math/floorf.c
  musl/src/math/fmax.c
  musl/src/math/fmaxf.c
  musl/src/math/fmin.c
  musl/src/math/fminf.c
  musl/src/math/nearbyint.c
  musl/src/math/nearbyintf.c
  musl/src/math/rint.c
  musl/src/math/rintf.c
  musl/src/math/sqrt.c
  musl/src/math/sqrtf.c
  musl/src/math/trunc.c
  musl/src/math/truncf.c
  musl/src/stdio/gets.c
  musl/src/stdio/pclose.c
  musl/src/stdio/popen.c
  musl/src/stdio/remove.c
  musl/src/stdio/rename.c
  musl/src/stdio/tempnam.c
  musl/src/stdio/tmpnam.c
)

list(APPEND top_half_sources ${globbed_sources})

# musl's signal sets, which reserve signals 32 to 34, and the calls built on Waffle's
# sigaction and sigprocmask, unchanged from musl. SIGRTMIN and SIGRTMAX are musl's 35 and 64.
# syscall fails every number with ENOSYS.
list(APPEND top_half_sources
  musl/src/misc/syscall.c
  musl/src/signal/psignal.c
  musl/src/signal/sigaddset.c
  musl/src/signal/sigdelset.c
  musl/src/signal/sigemptyset.c
  musl/src/signal/sigfillset.c
  musl/src/signal/sigismember.c
  musl/src/signal/signal.c
  musl/src/signal/sigprocmask.c
  musl/src/signal/sigrtmax.c
  musl/src/signal/sigrtmin.c
  musl/src/process/posix_spawnattr_destroy.c
  musl/src/process/posix_spawnattr_getflags.c
  musl/src/process/posix_spawnattr_getpgroup.c
  musl/src/process/posix_spawnattr_getsigdefault.c
  musl/src/process/posix_spawnattr_getsigmask.c
  musl/src/process/posix_spawnattr_init.c
  musl/src/process/posix_spawnattr_setflags.c
  musl/src/process/posix_spawnattr_setpgroup.c
  musl/src/process/posix_spawnattr_setsigdefault.c
  musl/src/process/posix_spawnattr_setsigmask.c
  musl/src/process/posix_spawn_file_actions_addchdir.c
  musl/src/process/posix_spawn_file_actions_addclose.c
  musl/src/process/posix_spawn_file_actions_addclosefrom.c
  musl/src/process/posix_spawn_file_actions_adddup2.c
  musl/src/process/posix_spawn_file_actions_addfchdir.c
  musl/src/process/posix_spawn_file_actions_addopen.c
  musl/src/process/posix_spawn_file_actions_destroy.c
  musl/src/process/posix_spawn_file_actions_init.c
)

if (NOT WEB STREQUAL "p2")
  list(APPEND top_half_sources
    musl/src/network/gai_strerror.c
    musl/src/network/hstrerror.c
  )
endif()

# Waffle: the rest of <netdb.h> on Preview 1. musl's protocol table, herror
# and its empty host, network and service enumerations need no kernel. The
# thread-local h_errno they share is libc-bottom-half/sources/waffle_h_errno.c.
# The resolvers need sockets, so they are in waffle-sockets.o only.
if (WASI STREQUAL "p1")
  list(APPEND top_half_sources
    musl/src/network/ent.c
    musl/src/network/herror.c
    musl/src/network/netname.c
    musl/src/network/proto.c
    musl/src/network/serv.c
  )

  # Every thread is SCHED_OTHER at priority 0. These report it and refuse any
  # other policy as Linux refuses an unprivileged thread.
  list(APPEND top_half_sources
    musl/src/thread/common/pthread_attr_setinheritsched.c
    musl/src/thread/common/pthread_attr_setschedpolicy.c
    musl/src/thread/common/pthread_attr_setscope.c
    musl/src/thread/common/pthread_getconcurrency.c
    musl/src/sched/sched_get_priority_max.c
    musl/src/sched/sched_getparam.c
    musl/src/sched/sched_getscheduler.c
    musl/src/sched/sched_setparam.c
    musl/src/sched/sched_setscheduler.c
    musl/src/sched/waffle_priority.c
    musl/src/sched/waffle_sched_check.c
    musl/src/sched/waffle_sched_target.c
    musl/src/time/clock_getcpuclockid.c
  )

  # Its own member, so a program that defines memalign itself still links.
  list(APPEND top_half_sources musl/src/malloc/memalign.c)

  # Named semaphores are files in /dev/shm that the filesystem kernel counts.
  list(APPEND top_half_sources musl/src/thread/common/sem_unlink.c)

  # Named shared memory uses ordinary open/unlink in /dev/shm.
  list(APPEND top_half_sources musl/src/mman/shm_open.c)
  set_source_files_properties(musl/src/mman/shm_open.c PROPERTIES
    COMPILE_DEFINITIONS _WASI_EMULATED_MMAN)

  # Copy the login name supplied by waffle_identity.c into the caller's buffer.
  list(APPEND top_half_sources musl/src/unistd/getlogin_r.c)

  # ttyname_r reads the terminal's name from /proc/self/fd/N and checks that it
  # names the same file as the descriptor, as musl does on Linux.
  list(APPEND top_half_sources
    musl/src/internal/procfdname.c
    musl/src/unistd/ttyname.c
    musl/src/unistd/ttyname_r.c
  )

  # lockf is fcntl's record locks from the current position. They need waffle-locks.o and fail with
  # ENOTSUP without it.
  list(APPEND top_half_sources musl/src/misc/lockf.c)

  # forkpty and daemon fork, so <pty.h> and <unistd.h> declare them only in
  # the continuation fork profile. They reach fork, setsid and waitpid weakly
  # and fail with ENOSYS without waffle-continuation-fork.o and
  # waffle-process.o, so libc.a still links on its own.
  list(APPEND top_half_sources
    musl/src/legacy/daemon.c
    musl/src/misc/forkpty.c
  )

  # system and popen run /bin/sh -c through posix_spawn, and pclose waits for
  # popen's. They reach posix_spawn and the wait in waffle-process.o weakly and
  # fail with ENOSYS without it, so libc.a still links on its own.
  list(APPEND top_half_sources
    musl/src/process/system.c
    musl/src/stdio/pclose.c
    musl/src/stdio/popen.c
  )

  list(APPEND top_half_sources musl/src/legacy/getloadavg.c)

  # The messages of <err.h> start with the name that the bottom half's progname.c sets.
  list(APPEND top_half_sources musl/src/legacy/err.c)

  # musl's utmp and utmpx calls: the database has no records and accepts none.
  list(APPEND top_half_sources musl/src/legacy/utmpx.c)

  # pthread_atfork's registry. waffle-continuation-fork.o's fork() runs the
  # handlers; a program without it registers handlers that never run, as on
  # any system where it never forks.
  list(APPEND top_half_sources musl/src/thread/wasi-threads/pthread_atfork.c)

  # musl's resolver: getaddrinfo, getnameinfo, gethostby*, getservby*, the
  # res_* and dn_* calls, and what they share. It speaks DNS over the UDP and
  # TCP sockets in waffle-sockets.c, so libc-bottom-half links it into
  # waffle-sockets.o. Separate sections keep --gc-sections granularity there.
  add_library(waffle-resolver OBJECT
    musl/src/network/dn_comp.c
    musl/src/network/dn_expand.c
    musl/src/network/dn_skipname.c
    musl/src/network/dns_parse.c
    musl/src/network/freeaddrinfo.c
    musl/src/network/getaddrinfo.c
    musl/src/network/gethostbyaddr.c
    musl/src/network/gethostbyaddr_r.c
    musl/src/network/gethostbyname.c
    musl/src/network/gethostbyname2.c
    musl/src/network/gethostbyname2_r.c
    musl/src/network/gethostbyname_r.c
    musl/src/network/getnameinfo.c
    musl/src/network/getservbyname.c
    musl/src/network/getservbyname_r.c
    musl/src/network/getservbyport.c
    musl/src/network/getservbyport_r.c
    musl/src/network/lookup_ipliteral.c
    musl/src/network/lookup_name.c
    musl/src/network/lookup_serv.c
    musl/src/network/ns_parse.c
    musl/src/network/res_init.c
    musl/src/network/res_mkquery.c
    musl/src/network/res_msend.c
    musl/src/network/res_query.c
    musl/src/network/res_querydomain.c
    musl/src/network/res_send.c
    musl/src/network/res_state.c
    musl/src/network/resolvconf.c
  )
  target_link_libraries(waffle-resolver PRIVATE musl-top-half-interface)
  set_pic(waffle-resolver)
  target_compile_options(waffle-resolver PRIVATE
    -fvisibility=default -fno-lto -ffunction-sections -fdata-sections)
  target_compile_definitions(waffle-resolver PRIVATE __waffle_relocatable_object)
endif()

if (TARGET_TRIPLE MATCHES "wasip1-threads")
  # Only programs using pthread_exit extract the exception boundary.
  set_source_files_properties(musl/src/thread/wasi-threads/pthread_exit_unwind.s
    PROPERTIES COMPILE_OPTIONS "-mexception-handling;-mllvm;-wasm-use-legacy-eh=false")

  # Resolve list locks before the weak fallbacks in pthread_key_create.c
  # so creating a thread alone does not allocate a TSD array.
  list(PREPEND top_half_sources musl/src/thread/wasi-threads/pthread_exit_core.c)

  # pthreads functions needed for actual thread support
  list(APPEND top_half_sources
    musl/src/thread/wasi-threads/futex.c
    musl/src/thread/wasi-threads/pthread_create.c
    musl/src/thread/wasi-threads/pthread_detach.c
    musl/src/thread/wasi-threads/pthread_exit.c
    musl/src/thread/wasi-threads/pthread_exit_unwind.s
    musl/src/thread/wasi-threads/pthread_join.c
    # Waffle: over runtime_proc.thread_kill in waffle-process.o; ENOSYS without it.
    musl/src/thread/wasi-threads/pthread_kill.c
    musl/src/thread/wasi-threads/wasi_thread_start.s
    # Waffle: C11 thrd_exit needs the thread exit only this target has.
    musl/src/thread/common/thrd_exit.c
    # Waffle: thread names through procfs. They reach gettid and the task-ID
    # import weakly, so libc.a links alone and they fail with ENOSYS without
    # waffle-process.o.
    musl/src/thread/wasi-threads/pthread_name_np.c
    musl/src/thread/wasi-threads/__wasilibc_busywait.c
  )
elseif(ENABLE_COOP_THREADS)
  # cooperative threads implementation for WASI Preview 3
  list(APPEND top_half_sources
    musl/src/internal/hashmap.c
    musl/src/thread/coop-threads/futex.c
    musl/src/thread/coop-threads/__wasi_coop_thread_start.s
    musl/src/thread/coop-threads/pthread_create.c
    musl/src/thread/coop-threads/pthread_detach.c
    musl/src/thread/coop-threads/pthread_getname_np.c
    musl/src/thread/coop-threads/pthread_join.c
    musl/src/thread/coop-threads/pthread_setname_np.c
  )
else()
  # pthreads stubs for single-threaded environment
  list(APPEND top_half_sources
    musl/src/thread/single-threaded/futex.c
    musl/src/thread/single-threaded/pthread_create.c
    musl/src/thread/single-threaded/pthread_detach.c
    musl/src/thread/single-threaded/pthread_join.c
  )
endif()

# These musl callers share the profile hooks, reserved signals, signal marks of futex waits,
# cancellation hooks and calls without cancellation declared by the bottom half. The named
# semaphores reach the profile's semaphore hooks.
set_source_files_properties(musl/src/conf/sysconf.c musl/src/misc/uname.c
  musl/src/network/res_msend.c
  musl/src/stdio/__fopen_rb_ca.c
  musl/src/stdio/__stdio_close.c
  musl/src/stdio/__stdio_read.c
  musl/src/stdio/__stdio_write.c
  musl/src/stdio/fopen.c
  musl/src/stdio/pclose.c
  musl/src/stdio/popen.c
  musl/src/stdio/tmpfile.c
  musl/src/thread/common/__timedwait.c
  musl/src/thread/common/pthread_cancel.c
  musl/src/thread/common/sem_open.c
  musl/src/thread/common/sem_unlink.c
  musl/src/thread/wasi-threads/__wasilibc_busywait.c
  musl/src/thread/wasi-threads/futex.c
  musl/src/thread/wasi-threads/pthread_kill.c
  musl/src/time/__tz.c
  PROPERTIES INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/../libc-bottom-half/headers/private")

# Every program measures and copies its arguments and environment as it starts. These two read
# 16 bytes at a time in every build. The SIMD option turns on the other vector string functions.
set_source_files_properties(musl/src/string/strlen.c musl/src/string/stpcpy.c PROPERTIES
  COMPILE_OPTIONS "-msimd128;-D__wasilibc_simd_string")

add_object_library(top-half ${top_half_sources})
foreach(obj top-half-shared top-half-static)
  target_link_libraries(${obj} PUBLIC musl-top-half-interface)
endforeach()

if (LTO)
  set_source_files_properties(musl/src/exit/atexit.c
     PROPERTIES COMPILE_OPTIONS -fno-lto)
endif()

# =============================================================================
# printscan library handling
#
# There are three copies of the printscan-related functions built:
#
# 1. `printscan_default` - long double support is disabled but float support
#    is enabled.
# 2. `printscan_nofloat` - floats are entirely disabled.
# 3. `printscan_longdouble` - long double + floats enabled
#
# These are the included in various final artifacts in various ways.

add_internal_object_library(printscan-default ${MUSL_PRINTSCAN_SOURCES})
add_internal_object_library(printscan-nofloat ${MUSL_PRINTSCAN_SOURCES})
add_internal_object_library(printscan-longdouble ${MUSL_PRINTSCAN_SOURCES})

foreach(obj printscan-default-shared printscan-default-static)
  target_compile_definitions(${obj} PRIVATE __wasilibc_printscan_no_long_double)
endforeach()

foreach(obj printscan-nofloat-shared printscan-nofloat-static)
  target_compile_definitions(${obj} PRIVATE __wasilibc_printscan_no_floating_point)
endforeach()

# Add explicit `*.a` files to the sysroot which can be manually selected by
# consumers via `-l`.
add_library(c-printscan-long-double STATIC EXCLUDE_FROM_ALL $<TARGET_OBJECTS:printscan-longdouble-static>)
add_library(c-printscan-no-floating-point STATIC EXCLUDE_FROM_ALL $<TARGET_OBJECTS:printscan-nofloat-static>)
sysroot_lib(c-printscan-long-double libc-printscan-long-double.a)
sysroot_lib(c-printscan-no-floating-point libc-printscan-no-floating-point.a)

# =============================================================================
# bulk memory handling
#
# TODO: apply -mbulk-memory globally, once
# https://github.com/llvm/llvm-project/issues/52618 is resolved
add_internal_object_library(bulk-memory ${MUSL_BULK_MEMORY_SOURCES})

foreach(obj bulk-memory-shared bulk-memory-static)
  target_compile_definitions(${obj} PRIVATE -DBULK_MEMORY_THRESHOLD=${BULK_MEMORY_THRESHOLD})
  target_compile_options(${obj} PRIVATE -mbulk-memory)
endforeach()

# =============================================================================
# libsetjmp.{a,so}
#
add_internal_library_pair(setjmp musl/src/setjmp/wasm32/rt.c)

if (LTO)
  set_source_files_properties(musl/src/setjmp/wasm32/rt.c
     PROPERTIES COMPILE_OPTIONS -fno-lto)
endif()

foreach(obj setjmp setjmp-static)
  target_compile_options(${obj} PRIVATE -mllvm -wasm-enable-sjlj)
  target_link_options(${obj} PRIVATE
    -Wl,--allow-undefined-file=${CMAKE_SOURCE_DIR}/linker-provided-symbols.txt)
endforeach()

if (SETJMP)
  sysroot_lib(setjmp libsetjmp.so)
  sysroot_lib(setjmp-static libsetjmp.a)
endif()

# =============================================================================
# libdl.{a,so}
#
add_internal_library_pair(dl musl/src/misc/dl.c)

sysroot_lib(dl libdl.so)
sysroot_lib(dl-static libdl.a)
