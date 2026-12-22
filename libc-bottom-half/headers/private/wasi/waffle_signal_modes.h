#ifndef __wasi_waffle_signal_modes_h
#define __wasi_waffle_signal_modes_h

// runtime_proc.signal(signal, mode) modes. Waffle's docs/host-abi.md is the
// contract.
#define RP_SIGNAL_DEFAULT 0
#define RP_SIGNAL_IGNORE 1
#define RP_SIGNAL_HANDLE 2
#define RP_SIGNAL_RAISE 3
#define RP_SIGNAL_CHECK_FATAL 4
#define RP_SIGNAL_QUERY 5
#define RP_SIGNAL_CRITICAL_ENTER 6
#define RP_SIGNAL_CRITICAL_EXIT 7
#define RP_SIGNAL_CRITICAL_EXIT_DISPATCH 8
// Terminates the process by SIGABRT without reading the handler, disposition
// or mask. Returns only as a Phase 1 fork child's pending landing (+1).
#define RP_SIGNAL_ABORT 9

// ORed into RP_SIGNAL_CRITICAL_ENTER: the fork that follows is a vfork. The
// child borrows the caller's memory, and the caller waits until it execs or
// ends. The runtime then puts back only the caller's stack.
#define RP_SIGNAL_FLAG_VFORK 0x400

// Result bits of the exported __waffle_signal_dispatch() -> i32.
#define RP_DISPATCH_NONE 0
#define RP_DISPATCH_RAN 1
// The handler that ran has SA_RESTART. The first handler of a delivery decides
// whether the interrupted call restarts.
#define RP_DISPATCH_SA_RESTART 2
// A cancel can act at the interrupted point: the call returns EINTR whatever
// the other handlers of the delivery chose.
#define RP_DISPATCH_NO_RESTART 4

// SIGCHLD flag bits ORed into the disposition modes (bits 8..9).
#define RP_SIGNAL_FLAG_NOCLDSTOP 0x100
#define RP_SIGNAL_FLAG_NOCLDWAIT 0x200

#endif
