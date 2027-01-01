# `wasi-libc` (Waffle fork)

This `waffle` branch maintains [Waffle](https://github.com/waffle-computer/kernel)'s `wasm32-wasip1` libc modifications on top of upstream [`WebAssembly/wasi-libc`](https://github.com/WebAssembly/wasi-libc) (`main` tracks upstream unmodified).

Deterministic prebuilt sysroot tarballs (`waffle-sysroot-<tag>-wasm32-wasip1.tar.gz`) and matching source archives (`waffle-wasi-libc-source-<tag>.tar.gz`) are published on `waffle-v*` releases. Build locally with:

```sh
bash scripts/build-waffle-sysroot.sh --sysroot /path/to/new-sysroot
```

Waffle reserves the last two wasm32 table indices for `SIG_IGN` (−2) and `SIG_ERR` (−1). `SIG_DFL` is zero. Language bindings can compare these values as unsigned pointer-sized integers. Rebuild all objects that use `<signal.h>` with the matching sysroot because the old handler symbols are gone.

`SIGRTMIN` is 35 and `SIGRTMAX` is 64, from musl's `__libc_current_sigrtmin` and `__libc_current_sigrtmax`, which leave 32 to 34 to libc's thread code. `sigqueue` is in `libc.a` and calls `runtime_proc.sigqueue`. The kernel names the sender and writes it, with the value, into the record that `<wasi/waffle_siginfo.h>` declares; `SA_SIGINFO` handlers and `sigtimedwait` both read `si_pid`, `si_uid` and `si_value` from it. The kernel writes `WAFFLE_RAW_SIGINFO_SIZE` bytes. The record never grows, because programs that are already built reserve exactly that size. `syscall` is declared for `_GNU_SOURCE` and `_BSD_SOURCE` and fails every number with `ENOSYS`. `<sys/syscall.h>` defines no `SYS_*` numbers, so code that checks for one keeps using the libc call.

`O_PATH` takes `O_SEARCH`'s bit, and `O_SEARCH` and `O_EXEC` open path-only too, as in musl on Linux, where all three are `O_PATH`. A path-only open keeps only `O_DIRECTORY`, `O_NOFOLLOW` and `O_CLOEXEC`, so `O_PATH | O_RDONLY` and `O_PATH | O_CREAT` work as they do on Linux. `open` and `openat` still read the mode argument whenever `O_CREAT` is set, as musl and glibc do, but a path-only open ignores it and passes 0 to the host. With `waffle-process.o` it asks `runtime_fs.path_open_mode` for a path-only descriptor: the kernel opens no device, FIFO or terminal, and `fcntl(F_GETFL)` reports `O_PATH`. A spawn file action passes the flags through and the kernel applies the same rule. Without the profile, the open is a Preview 1 open without data rights.

Any other open flag bit that libc does not define fails with `EINVAL`. Linux ignores unknown flags, but here they would reach the host as Preview 1 or Waffle open bits. A path-only open drops them with the rest, as Linux does.

`<sys/resource.h>` declares `rlim_t`, `struct rlimit` and the `RLIM_*` and `RLIMIT_*` constants without `_WASI_EMULATED_PROCESS_CLOCKS`. `getrusage` and `struct rusage` still need that flag and `-lwasi-emulated-process-clocks`. `getrlimit` and `setrlimit` are declared on the Preview 1 targets only. `<dirent.h>` does not declare `opendirat`, so a program can define its own; `libc.a` still defines it for language bindings.

For a bare executable name, `posix_spawnp` searches the caller's `PATH`. To use a child's search path, link `waffle-process.o`, include `<spawn.h>` and call `__waffle_spawnp_with_path` with the same arguments plus the path value after `envp`. Pass `NULL` for an absent `PATH` to search `/bin:/usr/bin`. Empty entries search the child's working directory after file actions. A slash in the name bypasses the search. Only `envp` sets the child's environment.

`execvp`, `execvpe` and `execlp` start a file that the kernel refuses with `ENOEXEC` as a script of `/bin/sh`, as glibc does: the shell gets the path that was found and the arguments after the first. `execv`, `execve`, `posix_spawn` and `posix_spawnp` return the error, also as in glibc. The shell's arguments are listed on the stack, because the child of a `fork` or `vfork` can't allocate. That takes four bytes for each argument, about 15,000 of them with wasm-ld's stack of 64 KiB. A longer list fails with `E2BIG`, and a larger `-z stack-size` makes room for it. See [the check](scripts/exec-path.sh).

`POSIX_SPAWN_SETSID` and `POSIX_SPAWN_SETPGROUP` give the child a session or a process group before its file actions run, a new session first. As on Linux, a group that isn't in the child's session is `EPERM`, a negative one `EINVAL`, and both flags together are `EPERM`, because the leader of a session can't change its group.

Signals 32 to 34 belong to libc's thread code: `SIGCANCEL` is 34, as Waffle's kernel refuses 33. `sigaddset`, `sigdelset`, `sigaction`, `raise` and `pthread_kill` refuse them with `EINVAL`, and `sigfillset` leaves them out. Every application signal set is cleared of them on the way to the kernel and on the way back: the new and old masks of `sigprocmask` and `pthread_sigmask`, `sigpending`, `sigsuspend`, `sigaction`'s `sa_mask`, the masks of `epoll_pwait`, `ppoll`, `pselect` and `signalfd`, the wait set of `sigtimedwait`, `sigwaitinfo` and `sigwait`, the mask `sigsetjmp` saves and `siglongjmp` restores, and `posix_spawn`'s signal mask and default set. A mask that tries to block them is accepted without them, as glibc does for its internal signals.

A signal handler can call `close`, `dup2` or open a path without waiting on a lock the interrupted code holds. If the kernel tries to run a handler during a preopen or local cwd update or inside the default allocator, libc retries delivery after the outermost unlock. A signal that arrives after the kernel's last check may run at the next delivery point. In a threaded program, continuation `fork` in a handler returns `ENOSYS` before running prepare callbacks or taking locks, as the kernel refuses to copy an active signal dispatch.

On `wasm32-wasip1-threads`, `pthread_kill` is in `libc.a` and sends to one thread through `runtime_proc.thread_kill`, which `waffle-process.o` provides; without it `pthread_kill` returns `ENOSYS`. Signal 0 checks that the thread exists. A thread that has exited but is not yet joined reads as success, as in musl and glibc. The call holds the target's kill lock inside a signal-critical section, so no handler runs while the lock is held, and a signal the caller sends itself is handled before `pthread_kill` returns. `raise` on a secondary thread is `pthread_kill(pthread_self(), sig)`, and the main thread keeps `runtime_proc.signal`'s raise. After a continuation fork, the child's only thread is its main thread, whichever thread called `fork`. A program that calls neither function imports no `thread_kill`, even if it calls `kill`. See [the link checks](scripts/pthread-kill.sh).

On `wasm32-wasip1-threads`, `pthread_cancel` is deferred cancellation, as in musl. The first call installs libc's `SIGCANCEL` handler. Each call sets the target's request flag and sends `SIGCANCEL` the way `pthread_kill` sends, so canceling another thread needs `waffle-process.o`; without it the call returns `ENOSYS` and leaves the thread unmarked. A request acts only at a cancellation point: when it is pending as the point starts, or when it interrupts the point's wait. The points are `read`, `readv`, `pread`, `write`, `writev`, `pwrite`, `open`, `openat`, `creat`, `poll`, `ppoll`, `select`, `pselect`, `epoll_wait`, `epoll_pwait`, `nanosleep`, `clock_nanosleep`, `sleep`, `usleep`, `pause`, `sigsuspend`, `sigwait`, `sigwaitinfo`, `sigtimedwait`, `wait`, `waitpid`, `waitid`, `fcntl(F_SETLKW)`, `lockf(F_LOCK)`, `tcdrain`, the socket calls of `waffle-sockets.o` (`accept`, `accept4`, `connect`, `send`, `sendto`, `sendmsg`, `recv`, `recvfrom` and `recvmsg`), `pthread_cond_wait`, `pthread_cond_timedwait`, `sem_wait`, `sem_timedwait`, `pthread_join` and `pthread_testcancel`. `close`, `fsync`, `fdatasync` and `msync` check for a request only before they start. The opens, reads, writes and closes libc makes inside other functions, such as stdio, `tmpfile`, `getaddrinfo`, `mknod`, `truncate`, `closedir` and `mmap`, never act on a request, as musl's raw system calls do not. A call that has completed returns its result, and the request acts at the next point. `PTHREAD_CANCEL_ASYNCHRONOUS` also acts only at points. A signal handler that runs inside a point and leaves a request pending ends the point, even if it or an earlier handler has `SA_RESTART`. A canceled thread runs its cleanup handlers, last pushed first, then its thread-specific data destructors, and `pthread_join` returns `PTHREAD_CANCELED`. `pthread_cond_wait` acts with its mutex locked again. While cancellation is disabled the request waits for the first point after it is enabled. Canceling a thread that has exited but is not yet joined returns 0. After a continuation fork the child's thread has no request. A program that never calls `pthread_cancel` links none of this. See [the link checks](scripts/pthread-cancel.sh).

On `wasm32-wasip1-threads`, a secondary thread that finishes calls `runtime_proc.thread_exit`, which `waffle-process.o` provides, after it takes the thread list lock and before it clears its thread ID or wakes a joiner. The kernel then frees the thread's place in its thread limits, so a `pthread_create` made right after `pthread_join` returns finds the place free, as on Linux. The main thread and the last thread, which exits the process, do not call it. When main calls `pthread_exit` while other threads live, it parks instead of returning, so libc blocks every application signal on it, as musl does on every exiting thread. The kernel then gives a process-directed signal, including one already pending, to a live thread that does not block it. Cleanup handlers and thread-specific data destructors run before that, with the thread's own mask. Only a program that links a call which gives a signal a handler or a thread a mask of its own does this: `sigaction`, `pthread_sigmask` (which `sigprocmask` calls), or a wait under a temporary mask, which is `sigsuspend`, `epoll_pwait`, `epoll_pwait2`, `ppoll` or `pselect`. It then imports `runtime_proc.signal_mask`; `ppoll` and `pselect` import it only when linked with `waffle-process.o`. Without all of them, no signal has a handler and every thread has main's mask, so it makes no difference which thread takes a signal, and a program that uses only `raise`, `kill`, `sigwait`, `signalfd`, `poll`, `select` or `epoll_wait` gains no import. The result of `thread_exit` is ignored: the kernel frees the place when the thread returns anyway. Without `waffle-process.o`, or in a program that starts no thread, nothing is imported. See [the link checks](scripts/thread-exit.sh).

On `wasm32-wasip1-threads`, `libc.a` defines GNU `pthread_getname_np` and `pthread_setname_np`. With `waffle-process.o` they read and write `/proc/self/task/<tid>/comm`, using `gettid()` for the caller and `runtime_proc.thread_id_of` for another thread. They open `comm` with `O_NONBLOCK | O_NOCTTY | O_NOFOLLOW` and use it only after `fstatfs` reports `PROC_SUPER_MAGIC`. A file, FIFO or terminal at that path in a root without procfs fails like a missing procfs, with `ENOENT`, before anything is read or written. A FIFO that has no reader refuses the write open with `ENXIO` first, and a symbolic link fails with `ELOOP` without being followed, since procfs never puts one there. Without `waffle-process.o` both functions return `ENOSYS`. A program that only names its own thread still needs the supervised thread entry points. See [the link checks](scripts/pthread-names.sh).

On Preview 1, `getpriority(PRIO_PROCESS, 0)` reports the caller's fixed nice value of zero. With `waffle-process.o`, the caller can also supply its own process or thread ID. As with `sched_getparam`, another live process gives `EPERM` and a missing ID gives `ESRCH`. Only setting the caller's nice value to zero succeeds. Raising scheduling priority fails with `EACCES`. Lowering it fails with `EPERM` because the browser controls scheduling. Both calls reject group and user selectors with `ENOTSUP` and unknown selectors with `EINVAL`.

On both Preview 1 targets, `CLOCK_PROCESS_CPUTIME_ID` and `CLOCK_THREAD_CPUTIME_ID` are Preview 1's clocks 2 and 3, which Waffle's kernel answers. A runtime that doesn't have them refuses them, and `clock_gettime` and `clock_getres` return that error. A process and a thread can read only their own CPU time. `clock_getcpuclockid` gives the process clock for 0 and, with `waffle-process.o`, for the caller's own process ID. Another process fails with `EPERM`, though Linux lets any process read it, and an ID without a process with `ESRCH`. `pthread_getcpuclockid` gives the thread clock for the calling thread. Another thread fails with `ENOENT`, the error for a system without such a clock, though Linux has one, and a thread that has exited but is not yet joined with `ESRCH`. As on Linux, `clock_nanosleep` on the thread clock fails with `EINVAL`. On the process clock it fails with `ENOTSUP`, and no timer can use either clock: `timer_create` fails with `EINVAL`. See [the checks](scripts/cpu-clocks.sh).

`clock`, `times` and `getrusage(RUSAGE_SELF)`, from `-lwasi-emulated-process-clocks`, tell the CPU time of the process, without the time in which it waits. A runtime that refuses `CLOCK_PROCESS_CPUTIME_ID` gets the time since the program started. `times` counts in the ticks that `sysconf(_SC_CLK_TCK)` names, 100 a second as on Linux. With `waffle-process.o`, `times` and `getrusage(RUSAGE_CHILDREN)` ask `runtime_proc.children_cpu_time` for the time of the children that the process has waited for; without the object, or on a kernel that doesn't answer, it is 0. The host doesn't tell user and system time apart, so all of it is user time. See [the checks](scripts/process-time.sh).

A program cannot change how a browser schedules its threads, so on both Preview 1 targets every thread is `SCHED_OTHER` at priority 0 for its whole life. `pthread_getschedparam`, `sched_getscheduler` and `sched_getparam` report that. `pthread_setschedparam`, `pthread_setschedprio`, `sched_setscheduler` and `sched_setparam` succeed when they ask for it and otherwise answer as Linux does for an unprivileged thread: `EINVAL` for an unknown policy or a priority outside the policy's range, and `EPERM` for `SCHED_FIFO` and `SCHED_RR`. Linux would grant `SCHED_BATCH`, `SCHED_IDLE` and `SCHED_RESET_ON_FORK`; here they fail with `EPERM`, because a success could not be carried out. The pthread calls return the error, and `ESRCH` for a thread that has exited but is not yet joined; the `sched_*` calls return -1 and set `errno`. `sched_get_priority_min` and `sched_get_priority_max` return Linux's ranges, 1 to 99 for `SCHED_FIFO` and `SCHED_RR` and 0 for the others. The `sched_*` calls that take a process ID accept 0 and, with `waffle-process.o`, the caller's own `getpid()` or `gettid()`. Another process fails with `EPERM`, though Linux lets any process read it, and any other ID, including another thread's, with `ESRCH`. Thread attributes keep any policy and priority, as musl's do. On `wasm32-wasip1-threads`, `pthread_create` ignores them unless the attributes say `PTHREAD_EXPLICIT_SCHED`; then it gives the same answers as `pthread_setschedparam`, before it creates anything. On `wasm32-wasip1` it always returns `ENOTSUP`. `sched_rr_get_interval`, CPU affinity and the mutex attribute's priority ceiling are not declared. See [the checks](scripts/scheduling.sh).

On both Preview 1 targets, `poll`, `ppoll`, `select` and `pselect` keep the lists for up to 8 descriptors on the stack and take longer ones from `malloc`, because a thread has only 64 KiB of stack by default. A signal handler may call them anywhere, since no handler runs inside this library's `malloc`. A program with its own `malloc`, or with a library built with `-DMALLOC=emmalloc`, has to see to that itself. A handler that doesn't return to such a wait, because of `siglongjmp`, `pthread_exit` or a cancel that acts in the handler, loses the memory of a longer list, up to 190 KB. With `waffle-process.o`, more than 1,024 entries fail with `EINVAL`, as on Linux beyond the limit for descriptors. Waffle's kernel takes 1,024 questions in one call, one for each direction of an entry and one for a timeout, and answers `EINVAL` to more. A longer list without memory fails with `ENOMEM`. See [the check](scripts/poll-lists.sh).

By default, `getopt`, `getopt_long` and `getopt_long_only` move options ahead of operands. Set `POSIXLY_CORRECT` or start the option string with `+` to stop at the first operand. A leading `-` returns each operand in place with code 1. Set `optind` to 0 to choose the ordering again. Setting it to 1 keeps the previous ordering. If a source file defines `_POSIX_C_SOURCE` as 2 or higher without `_GNU_SOURCE` and doesn't include `<getopt.h>` before `<unistd.h>`, its `getopt` never moves options, as with glibc. See [the comparison with Linux](scripts/getopt.sh).

`strftime` and `wcsftime` read a format as glibc does. They know `%k`, `%l` and `%P`, the flags `-`, `_`, `0`, `^` and `#` in any order, and a width for every letter. What they don't know they copy from the `%` on, so 0 only means that the buffer is too small. Three things stay as musl and POSIX have them: the `+` flag, a width of `%F` that puts zeros in front of the year, and `%z` with four digits whatever its flags. See [the check](scripts/strftime.sh).

On both Preview 1 targets, `<malloc.h>` declares `memalign`, as does `<stdlib.h>` under `_GNU_SOURCE` or `_BSD_SOURCE`. It is `aligned_alloc`, in its own `libc.a` member, so a program can still define its own.

On both Preview 1 targets, `<sys/resource.h>` declares `getrlimit` and `setrlimit`, and `prlimit` under `_GNU_SOURCE`, and `libc.a` defines them over `runtime_proc.prlimit`, which `waffle-process.o` provides. The kernel keeps the calling process's limits: `RLIMIT_NOFILE` bounds new descriptors and `RLIMIT_NPROC` is how many processes and threads its user may have, every other resource reports `RLIM_INFINITY` until changed, and only the calling process (pid 0 or its own) can be named. A Wasm stack is fixed when the program is linked, so libc keeps `RLIMIT_STACK` itself: both limits start at the stack wasm-ld laid out, raising the hard limit above it fails with `EPERM`, and `fork` copies them, while a program started by `posix_spawn` or `exec` starts from its own linked stack instead of inheriting. No stack limit is enforced. `sysconf(_SC_OPEN_MAX)` reads the `RLIMIT_NOFILE` soft limit and `sysconf(_SC_CHILD_MAX)` the one of `RLIMIT_NPROC`. Without `waffle-process.o` the three calls fail with `ENOSYS` and both `sysconf` names return -1 with `errno` unchanged. A program that calls none of them, or `sysconf`, imports no `prlimit`. See [the link checks](scripts/rlimit.sh).

`<sys/statfs.h>` and `<sys/vfs.h>` declare musl's `struct statfs`, `statfs` and `fstatfs`, and `<linux/magic.h>` has the `f_type` values Waffle reports: `TMPFS_MAGIC`, `PROC_SUPER_MAGIC`, `DEVPTS_SUPER_MAGIC`, `PIPEFS_MAGIC`, `SOCKFS_MAGIC` and `ANON_INODE_FS_MAGIC`, plus the ext, XFS, Btrfs, AFS, Coda, NCP, NFS, SMB and USB device values a host directory mount can report. With `waffle-process.o` they call `runtime_fs.path_statfs`, which follows a final symbolic link, and `runtime_fs.fd_statfs`. `statvfs` and `fstatvfs` derive their result from those as musl does: `f_favail` is `f_ffree`, `f_fsid` is the low word and `f_flag` keeps `ST_VALID`. `sysinfo` calls `runtime_fs.sysinfo`, which fills Linux's 32-bit record. Memory totals count `mem_unit` bytes each, and musl's reserved tail is zero. Without `waffle-process.o` all five calls fail with `ENOSYS`. Only the calls a program makes keep their imports.

With BSD or GNU extensions enabled, `<stdlib.h>` declares `getloadavg`. It converts up to three loads from one `sysinfo` call into the one-, five- and fifteen-minute averages. The [musl implementation](libc-top-half/musl/src/legacy/getloadavg.c) checks for a failed call here because the statistics hook is optional. On failure the output stays untouched and `errno` comes from `sysinfo`.

`sysconf(_SC_PHYS_PAGES)` and `sysconf(_SC_AVPHYS_PAGES)` count pages of `_SC_PAGESIZE` in what `sysinfo` says. When `sysinfo` fails, as it does without `waffle-process.o`, they return -1 and leave `errno` alone, because the value is then only unknown. `_SC_MINSIGSTKSZ` and `_SC_SIGSTKSZ` are always -1: there is no `sigaltstack`, and `<signal.h>` defines no such size. `_SC_RTSIG_MAX` is -1 too, because the kernel can't send a real-time signal. `_SC_ARG_MAX` is what Waffle's kernel takes for the arguments and the environment of a new program together, 2 MiB. Each string counts with its NUL and four bytes for its pointer, and one string may have 128 KiB. The number comes from a [header that the kernel generates](libc-bottom-half/headers/private/wasi/waffle_limits.h), and `<limits.h>` doesn't define `ARG_MAX`, as with glibc on Linux.

`mmap` is in `libwasi-emulated-mman.a`. With `waffle-process.o`, `MAP_SHARED` shares the bytes of a file with other processes, if the program imports a shared memory. A program with private memory, or without that object, can share nothing. No program can share a file in a folder of the computer, which Waffle on Node and Bun can mount. `MAP_SHARED` still works there in two ways. A mapping that only reads a file is a copy from the time of the call. It doesn't show what others write later, so `msync` with `MS_INVALIDATE` fails with `ENOTSUP`, and so does `mprotect` when it should make the copy writable. `MAP_SHARED | MAP_ANON` in a program that can share nothing is private memory, so after a `fork` parent and child don't see each other's stores. A writable `MAP_SHARED` mapping of a file fails with `ENOTSUP` there. See [the check](scripts/shared-memory.sh).

`pathconf` and `fpathconf` answer with constants that fit Waffle's own files. `_PC_REC_INCR_XFER_SIZE` and `_PC_REC_MAX_XFER_SIZE` are -1 for no limit and `_PC_LINK_MAX` is 127, all as glibc says for a file on a tmpfs, where upstream musl says 4,096 and 8. Two answers differ from glibc on purpose: `_PC_SYNC_IO` is 1, because `O_SYNC` works, and `_PC_ASYNC_IO` is -1, because there is no `<aio.h>`. Neither call looks at the file, so a missing one is no error. See [the check](scripts/pathconf.sh).

`<sys/mount.h>` has musl's `MS_*`, `MNT_*`, `UMOUNT_NOFOLLOW` and `BLK*` constants. `mount`, `umount` and `umount2` always fail with `EPERM`: only the page mounts filesystems. `<utmp.h>` and `<utmpx.h>` are musl's, and so is the database, which has no records: the `get*` calls and `pututline`/`pututxline` return `NULL`, `utmpname` fails with `ENOTSUP` and the rest do nothing.

With `waffle-sockets.o`, `getifaddrs` returns a writable snapshot of the guest loopback interface `lo`, with addresses `127.0.0.1/8` and `::1/128`. Each call owns its list. Pass the head to `freeifaddrs` to release it. Without the sockets profile the query fails with `ENOSYS` and clears the output pointer. The display name is independent of IPv6 zone parsing, which accepts numeric scope IDs only.

Sockets and name resolution are opt-in: link `lib/<target>/waffle-sockets.o` to get the socket calls and musl's resolver (`getaddrinfo`, `getnameinfo`, `gethostbyname*`, `getservbyname*`, `res_*`, `dn_*`), which reads `/etc/hosts`, `/etc/services` and `/etc/resolv.conf` and speaks DNS over UDP and TCP. A link without it gets stubs in `libc.a` for `getaddrinfo`, `getnameinfo`, `gethostbyname*`, `gethostbyaddr*` and `getservby*` that fail with `EAI_SYSTEM`/`ENOSYS` or `NO_RECOVERY`, so programs that only mention them still link. `scripts/smoke-test-sysroot.sh` checks a built sysroot; set `WASMTIME` to also run its resolver guest.

`fork()` is opt-in too, and comes in two profiles that cannot be combined:

- **Fork to exec** (`-D_WAFFLE_FORK_PROFILE`, link `waffle-fork.o`, `waffle-process.o` and `-lsetjmp`, compile with exnref SjLj): `fork()` is a `setjmp` macro over `runtime_proc.fork_{begin,exit,restore}`, and the child may only run until it calls an `exec` function or exits.
- **Continuation** (`-D_WAFFLE_CONTINUATION_FORK`, link `waffle-continuation-fork.o`): `fork()` is a real function, so configure probes find it. It runs the `pthread_atfork` prepare handlers, calls `runtime_proc.fork_reserve()`, defers signals, calls the `wafflify.suspend(arena, len)` intrinsic on a zeroed 64 KiB static arena and then `runtime_proc.fork_resume()`, and runs the parent or child handlers after the deferral ends. The program must be transformed by Waffle's `wafflify` pass, which replaces the intrinsic; the runtime refuses a module that still imports `wafflify.*`. In a program without threads, `vfork()` lends the child the parent's memory until it leaves with `_exit`, `exec` or a signal. libc keeps the signal actions, the stack limits and the mark of a lock that holds signals back in that memory, so `vfork` notes them on its stack frame and puts them back before the parent goes on. The child can reset a signal and the parent keeps its handler, as on Linux. In a program with threads `vfork()` is `fork()`.

A program with threads can also start a child as a call, without `wafflify` and without an object to link. `<wasi/waffle_fork_call.h>` declares `pid_t __waffle_fork_call(int (*child)(void *), void *argument)`, which `libc.a` defines over `runtime_proc.fork_call` on `wasm32-wasip1-threads`. The kernel copies the memory and starts the child through `wasi_thread_start`, on the caller's stack and thread-local data. The child runs `child(argument)` as its only thread and exits with the result. The call returns only in the parent, with the child's pid or -1. It takes the same locks and runs the same `pthread_atfork` handlers as the continuation `fork()`, and it fails with `ENOSYS` in a signal handler too. When another thread holds the list of open files or the lock of `syslog`, or is inside `mmap`, `munmap`, `mremap`, `mprotect` or `msync` for a shared mapping or inside `mremap` for a private one, `fork()` fails with `EAGAIN` at once. `__waffle_fork_call` gives libc's locks back and tries again after each of up to 1000 pauses of a millisecond before it does. The time it waits for the copies of other callers and for libc's other locks is neither limited nor counted.

`pthread_atfork` is in `libc.a` for both targets; the continuation `fork()` and `__waffle_fork_call` run its handlers.

`forkpty()` and `daemon()` are musl's, declared only with `-D_WAFFLE_CONTINUATION_FORK` (`daemon` also needs `_GNU_SOURCE` or `_BSD_SOURCE`) and defined in `libc.a`. As `login_tty` does with `setsid`, they reach `fork()`, `setsid()` and `waitpid()` through weak references, so `libc.a` links on its own and a program that never calls them extracts nothing. With `waffle-continuation-fork.o` and `waffle-process.o` they work. Without `fork()` or `setsid()`, `daemon()` fails with `ENOSYS`, and without `fork()` or `waitpid()`, `forkpty()` does, both before opening, redirecting or forking anything, so a raw link probe that declares them itself finds them in any link. `daemon()` follows glibc and the BSDs: it forks once, and the child calls `setsid()`, then changes to `/` and points stdio at `/dev/null`. musl forks a second time after `setsid()`, but a threaded fork child cannot fork again, and both targets share one implementation. Nothing in the caller changes before the fork succeeds. The daemon is a session leader without a controlling terminal.

With `waffle-process.o`, `isatty()` asks for the terminal's settings (`TCGETS`), as on Linux. After a hang-up it returns 0 with `EIO`. Without that object it only looks at the descriptor's file type.

`ttyname_r()` is musl's: it reads the link `/proc/self/fd/N` and checks that the name has the descriptor's device and inode, so it needs a procfs whose descriptor links name terminals, as Waffle's do. `<sys/ioctl.h>` has Linux's `_IO`, `_IOR`, `_IOW` and `_IOWR` encoders and `TIOCGPTLCK`.

`tmpfile()` is musl's: it creates `/tmp/tmpfile_XXXXXX` with `O_EXCL`, unlinks the name and returns the open stream. It needs a `/tmp` that keeps unlinked open files readable, as Waffle's tmpfs does. `tmpnam` stays undefined.

On `wasm32-wasip1-threads`, a signal handler that runs while `sem_wait` or `sem_timedwait` waits ends it with `EINTR` as on Linux: `sem_timedwait` always, `sem_wait` unless the action has `SA_RESTART`. Mutexes, condition variables, read-write locks, barriers and `pthread_join` keep waiting. The first handler that interrupts a wait decides, and `EINTR` never consumes a unit. See [the check](scripts/sem-eintr.sh).

On `wasm32-wasip1-threads`, a thread that needs `malloc` while another one is inside it tries for a moment and then sleeps. dlmalloc's own lock would keep trying. There is still one heap and one lock for all threads. See [the lock](dlmalloc/src/sleeping_lock.h) and [its check](scripts/malloc-lock.sh).

`chown`, `fchown`, `lchown` and `fchownat` succeed when they keep the owner that `stat` reports, and fail with `EPERM` when they would give the file another one. Waffle runs a program as one user without privileges, so on Linux it couldn't give a file away either.

`uname` answers `Linux`, `localhost` and `wasm32`. With `waffle-process.o` the release comes from the kernel; a plain link reports `0.0.0`.

`<sys/inotify.h>` declares `inotify_init`, `inotify_init1`, `inotify_add_watch` and `inotify_rm_watch`, defined in `libc.a` over `runtime_fs.inotify_*`. A program that doesn't call them imports none of it.

With `waffle-process.o`, `ppoll` and `pselect` wait under their signal mask through `runtime_proc.ppoll`, which swaps the mask, waits and puts the old one back as one step. A signal that only the temporary mask allows ends the wait with `EINTR`, whether it was pending before the call or arrives during it, unless a descriptor is already ready. With no mask they call `poll_oneoff`. Linking `waffle-process.o` and calling `ppoll` or `pselect` with a `NULL` mask still imports `runtime_proc.ppoll`, while a program that calls only `poll` and `select` does not. With no descriptor to watch and no timeout, all four wait until a signal interrupts them. Without `waffle-process.o` no signal arrives from outside the program, so the mask is ignored, the link gains no import, and a call that nothing could end fails with `ENOTSUP`. On every host, a timeout too long for 64-bit nanoseconds becomes the longest one that fits, and `select` accepts a `tv_usec` of a million or more and moves its whole seconds into `tv_sec`, as on Linux. See [the link checks](scripts/ppoll-mask.sh).

With `waffle-process.o`, `sem_open`, `sem_close` and `sem_unlink` give named semaphores between processes. The semaphore is the file `/dev/shm/sem.NAME`, as in glibc, and Waffle's filesystem kernel counts on it, because two Waffle processes share no memory to wait on. `sem_open` keeps no descriptor; a file opened under several names or several times shares one address and one reference count. Leading slashes are optional, `.` and `..` are names, an empty name or one with a slash inside is `EINVAL`, and a name longer than 251 bytes is `ENAMETOOLONG`. `sem_unlink` reports `ENOENT` for every name that cannot exist. A process may hold 4,096 named semaphores (`SEM_NSEMS_MAX`, and `sysconf` reports it). `sem_wait` and `sem_timedwait` on a named semaphore are cancellation points and return `EINTR` from a handler as unnamed ones do. A program with only unnamed semaphores links none of this and imports nothing new. `sem_unlink` only removes the file, so a program that calls nothing else needs no semaphore import. Without `waffle-process.o`, `sem_open` fails with `ENOSYS`. See [the check](scripts/sem-open.sh).

With `waffle-process.o`, `pipe2` takes `O_CLOEXEC` and `O_NONBLOCK`, alone or together. It creates the pipe and then makes both ends nonblocking, before any other code has the descriptors. Every other flag fails with `EINVAL` and creates nothing. That includes two kinds of pipe Linux has: packet pipes, whose `O_DIRECT` `<fcntl.h>` does not define, and notification pipes (`O_EXCL`). See [the check](scripts/pipe2.sh).

`popen()` and `pclose()` are musl's. With `waffle-process.o`, `popen` runs `/bin/sh -c` with the command through `posix_spawn` and a close-on-exec pipe, which becomes the child's stdout for mode `r` and its stdin for mode `w`. The parent's end keeps close-on-exec only when the mode has `e`, and the child closes every other open `popen` stream. `pclose` closes the stream, waits for the child and returns its wait status. As in musl, neither is a cancellation point: their closes and wait never act on a `pthread_cancel` request. Both are `libc.a` members that reach `posix_spawn` and `__waitpid_nocancel`, the wait that never acts on a cancel, weakly. Without `waffle-process.o`, `popen` returns `NULL` and `pclose` returns -1, both with `ENOSYS`, before they create or close anything, so a program that only links them still builds. `system()` is musl's too, and a cancellation point. It runs `/bin/sh -c` the same way. Without `waffle-process.o` it returns -1 with `ENOSYS`, and 0 when it is asked whether there is a shell. See [the link checks](scripts/popen.sh).

`setvbuf(stderr, NULL, _IOLBF, size)` and `setlinebuf(stderr)` buffer stderr, as on glibc, and so does `_IOFBF`. Upstream musl returns 0 and leaves it unbuffered. The buffer holds `BUFSIZ` bytes whatever `size` says, as glibc also picks its own size. As on glibc, stderr stays unbuffered by default, and also when an earlier call asked for `_IONBF` or something was already written to it. The buffer is static and belongs to `setvbuf`, so the call cannot fail, needs no `malloc`, and costs a program that never calls it nothing. With `_IOFBF`, an assertion message is still in the buffer when `abort()` ends the program, and is lost. See [the link checks](scripts/setvbuf.sh).

The streams of `fopen`, `fdopen`, `stdin` and `stdout` have a buffer of 4,096 bytes, where upstream musl has 1,024. That is what glibc takes from `st_blksize`, which is 4,096 for every kind of file here, so a program reads as far ahead as on Linux. `BUFSIZ` stays 1,024, because programs put arrays of that size on their stack. See [the check](scripts/stdio-buffers.sh).

A full buffer goes out by itself, as on glibc, and what didn't fit starts the next one. Upstream musl sends both together, which is more than the 4,096 bytes (`PIPE_BUF`) that a pipe keeps in one piece when several programs write to it. Only a single call that brings more than a buffer writes more at once. See [the check](scripts/stdio-writes.sh).

`stdout` is line buffered on a terminal and fully buffered elsewhere, as on glibc. The library looks when the first output comes, before it goes into the buffer. Upstream musl looks in the first write, which the first newline causes, so there the first line goes out at once, also to a file or a pipe. After `freopen` the new file decides. When `setvbuf` or `setbuf` takes the buffer of a stream away, the text that waits in it goes out first. Upstream musl loses it. See [the check](scripts/stdout-buffer.sh).

`fflush` moves a file back to where the program stopped reading. A pipe, a socket or a terminal has no position, so there `fflush` returns 0 and the input that was read ahead stays in the stream, as on glibc. Upstream musl throws it away. `fflush(NULL)` does the same for every open stream, `stdin` included. `fclose` and `freopen` drop unread input. What `ungetc` put before the start of a file has no position, so `fflush` fails there with `EINVAL` and drops it, as on glibc since 2.42. Elsewhere pushed characters stay when the file can't be moved back, because one of them may be input that was read. glibc drops them in three of these cases: when more characters were pushed back than read, in a pipe, and in a stream of `fopencookie` that can't tell its position. What `ungetwc` pushed back stays too, where glibc's answer depends on the locale. See [the check](scripts/unread-input.sh).

`FILE` streams dispatch reads, writes, seeks and closes through a tag byte instead of per-stream function pointers. Each optional stream implementation (`fopencookie`, `fmemopen`, `open_memstream`, `open_wmemstream`, string and wide formatters and scanners, `wcstol`/`wcstod`, and file-backed handlers) overrides a weak trap stub only when its creator is linked, so ordinary stdio binaries put no libc function pointers into WebAssembly table 0 and keep `fopencookie` callbacks out of programs that do not call `fopencookie`. `qsort` invokes its two-argument comparator directly instead of wrapping it through `__qsort_r`, while `qsort_r` keeps its three-argument comparator. See [the dispatch checks](scripts/stdio-dispatch.sh).

`<threads.h>` is complete on both targets: musl's `call_once`, `mtx_*`, `cnd_*`, `thrd_*` and `tss_*` wrap the pthread implementation. As with pthreads, `thrd_create` returns `thrd_error` on `wasm32-wasip1`, and `thrd_exit` is declared only on `wasm32-wasip1-threads`, beside `pthread_exit`.

`lockf` in `<unistd.h>` and `<fcntl.h>` sets the same record locks as `fcntl`, from the current position. With `waffle-locks.o` the kernel keeps them between processes; without it both fail with `ENOTSUP`.

A `main(int argc, char *argv[])` in a static archive is linked, as on Linux. A command with that `main` takes `__main_void` from `libc.a`, and it references `__main_argc_argv` (clang's name for that `main`) strongly, so the linker extracts it from an archive. A command without `main` still links: a separate `libc.a` member defines a weak `__main_argc_argv` that traps, which also lets `libc.a` link whole under `--whole-archive` with either `main`. The linker takes the first archive that defines the symbol, so the archive must come before libc, where clang puts it; an explicit `-lc` ahead of it links the fallback instead. A zero-argument `main`, `waffle-main-envp.o` and reactors work as before.

A command knows its name as on Linux: `program_invocation_name` is `argv[0]`, and `program_invocation_short_name` and `__progname` are the part after its last slash. They are set before the constructors of the program run, and share their characters with `argv[0]`. Without arguments, and in a reactor, they are empty strings, never null. They also stay empty when the arguments can't be read, and only a `main` that takes arguments fails then. The eight functions of `<err.h>` print that name first. Only a program that uses a name or one of these functions reads its arguments for it.

With `_GNU_SOURCE`, `_BSD_SOURCE` or the default feature set, `<stdlib.h>` declares `qsort_r` with the argument order of POSIX and glibc, and `<unistd.h>` declares `getdomainname`.

`<sys/random.h>` declares `getrandom` and Linux's `GRND_NONBLOCK`, `GRND_RANDOM` and `GRND_INSECURE`, beside `getentropy`. All three flags read the host's `random_get`, which never blocks. Any other bit, or `GRND_RANDOM` with `GRND_INSECURE`, fails with `EINVAL`. After the flags, an empty request returns 0 without passing the buffer to the host, and a null buffer fails with `EFAULT`, as on Linux. One call returns at most 33554431 bytes, the limit getrandom(2) documents for the urandom source, so a larger request returns that many and the caller asks again. `<stdlib.h>` declares `arc4random`, `arc4random_buf` and `arc4random_uniform` with `_GNU_SOURCE`, `_BSD_SOURCE` or the default feature set, as glibc does; strict `-std=c99` hides them.

The default `printf` and `scanf` families have no long double conversions. On reaching one, `%La`, `%Le`, `%Lf` or `%Lg` or their capitals (`%LA`, `%LE`, `%LF`, `%LG`) in either family, libc writes `long double conversions (%L) need -lc-printscan-long-double in the link` to stderr and calls `abort()`. Text the same call formatted before that conversion may already have been written. The message goes straight to `fd_write`, not through stdio or the public `write()`, and leaves `errno` alone. So a program that formats only into memory (`snprintf`, `sscanf`) imports `fd_write`, which upstream WebAssembly/wasi-libc#912 had removed from such programs; a missing conversion is worth the import. Link `-lc-printscan-long-double` to format and scan long doubles; it adds about 5 KB to a program that calls `printf`. Targets other than Preview 1 keep upstream's behaviour: the call fails with `EINVAL`.

---

`wasi-libc` is a libc for WebAssembly programs built on top of WASI system
calls. It provides a wide array of POSIX-compatible C APIs, including support
for standard I/O, file I/O, filesystem manipulation, memory management, time,
string, environment variables, program startup, and many other APIs.

`wasi-libc` is sufficiently stable and usable for many purposes, as most of the
POSIX-compatible APIs are stable, though it is continuing to evolve to better
align with wasm and WASI. For example, pthread support is experimentally
provided via the [wasi-threads] proposal.

[wasi-threads]: https://github.com/WebAssembly/wasi-threads

## Usage

The easiest way to get started with this is to use [wasi-sdk], which includes a
build of `wasi-libc` in its sysroot.

## Building from source

To build a WASI sysroot from source, obtain a WebAssembly-supporting C compiler
(currently this is only clang 10+, though we'd like to support other compilers
as well). The build is configured with:

```sh
cmake -S . -B build
```

You can configure the build system with the `-G` argument to `cmake`, for
example `-G Ninja`, to build with a different build system instead.

Supported options to the configuration step are:

* `-DCMAKE_C_COMPILER=clang` - specify a C compiler to use.
* `-DCMAKE_AR=llvm-ar` - specify a specific `ar` program to use.
* `-DCMAKE_INSTALL_PREFIX=path` - where to install the sysroot.
* `-DTARGET_TRIPLE=...` - which target to build: for example `wasm32-wasip1`,
  `wasm32-wasip2`, `wasm32-wasip1-threads`, ...
* `-DMALLOC=...` - one of `dlmalloc`, `emmalloc`, or `none`.
* `-DBUILTINS_LIB=...` - optional path to compiler-rt which, if not present,
  will be downloaded automatically.
* `-DBULK_MEMORY_THRESHOLD=...` - used to tune bulk-memory-related copying
  functions.
* `-DSETJMP=(ON|OFF)` - whether or not to build libsetjmp.{a,so}
* `-DBUILD_TESTS=(ON|OFF)` - whether or not to build tests
* `-DSIMD=(ON|OFF)` - whether or not to enable simd-related string routines
* `-DBUILD_SHARED=(ON|OFF)` - forcibly enable or disable building shared
  libraries.

After the build is configured you can use the generated build system to build
wasi-libc. For example.

```sh
cd build && make -j$(nproc)
```

This can then be installed using the `install` target of your build system. For
example:

```sh
cd build && make install
```

This will install to the directory specified by `-DCMAKE_INSTALL_PREFIX=...`.
This path can then be used as a sysroot for C:

```sh
/path/to/wasm/supporting/c/compiler --sysroot=/path/to/the/newly/built/sysroot ...
```

to run the compiler using the newly built sysroot.

## Other default libraries

Note that Clang packages typically don't include cross-compiled builds of
compiler-rt, libcxx, or libcxxabi, for `libclang_rt.builtins-wasm32.a`,
`libc++.a`, or `libc++abi.a`, respectively. This means that by default just
passing `--sysroot` may not be enough as Clang will also look for some of these
libraries, notably `libclang_rt.builtins-wasm32.a`, by default. This is one of
the things [wasi-sdk] simplifies, as it includes cross-compiled builds of
compiler-rt, `libc++.a`, and `libc++abi.a`.

The build of wasi-libc itself depends on compiler-rt, or
`libclang_rt.builtins-wasm32.a`. This manifests in error messages such as
`undefined symbol: __muloti4` for example. Specifically the PIC build of
wasi-libc will require that Clang can locate `libclang_rt.builtins-wasm32.a`,
meaning that `libc.so` requires this library to be present. This library is
downloaded automatically as part of the build but it can also be manually
specified with `-DBUILTINS_LIB=...`.

## Building in pthread support

All targets in wasi-libc have `pthread_*`-related symbols defined. The behavior
of these symbols differ based on target, however:

* `wasm32-wasip{1,2}` - symbols return an error or trap as appropriate. For
  example spawning a thread returns an error and blocking on a condition
  variable traps (as it can't possibly be woken).

* `wasm32-wasip1-threads` - spawning a thread is done with the (now largely
  deprecated) `wasi-threads` proposal and blocking is done with WebAssembly
  `memory.atomic.*` instructions.

* `wasm32-wasip3` - at this time this behaves the same as `wasm32-wasip{1,2}` by
  default. When wasi-libc is built with `-DENABLE_COOP_THREADS=ON` then
  wasi-libc will use the cooperative multithreading intrinsics of the component
  model (the 🧵 gate in the [component model explainer][explainer]). This means
  that in this mode all `pthread_*` symbols are implemented and work as expected
  and scheduling is implemented with cooperative switches (explicit yields or
  synchronization points in pthread primitives). For more information see [this
  documentation in wasi-sdk][pthread-sdk-docs] for how to use a pre-built copy
  of wasi-libc and avoid needing to build your own sysroot.

[explainer]: https://github.com/WebAssembly/component-model/blob/main/design/mvp/Explainer.md
[pthread-sdk-docs]: https://github.com/WebAssembly/wasi-sdk/blob/main/CoopThreading.md

## Arch Linux AUR package

For Arch Linux users, there's an official [wasi-libc] package tracking this Git
repository. You might want to install other [WASI related packages] as well.

[wasi-sdk]: https://github.com/WebAssembly/wasi-sdk
[wasi-libc]: https://archlinux.org/packages/extra/any/wasi-libc/
[WASI related packages]: https://archlinux.org/packages/?q=wasi-
