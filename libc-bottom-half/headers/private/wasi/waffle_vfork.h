#ifndef __wasi_waffle_vfork_h
#define __wasi_waffle_vfork_h

// What Linux keeps for each process and this libc keeps in memory. A child of
// vfork has its parent's memory, so vfork notes these for the parent and puts
// them back before the parent goes on. The kernel keeps everything else.
//
// The notes are on vfork's own stack frame. The child's calls write over it,
// but the kernel saves the caller's stack before the child runs and puts it
// back afterwards (RP_SIGNAL_FLAG_VFORK).
//
// The references are weak: a program that sets no action and no limit links
// neither owner.

#include <signal.h>
#include <stdint.h>

#ifdef __WAFFLE_VFORK_STATE_DEFINED
#define __WAFFLE_VFORK_STATE __attribute__((__visibility__("hidden")))
#else
#define __WAFFLE_VFORK_STATE                                                   \
  __attribute__((__weak__, __visibility__("hidden")))
#endif

// One action that the program has set.
struct waffle_set_action {
  int signal;
  struct sigaction action;
};

// Defined in waffle-signal.c. Returns how many actions are set, and writes them
// to `saved` unless it is null.
__WAFFLE_VFORK_STATE unsigned
__waffle_signal_save_actions(struct waffle_set_action *saved);
// Leaves exactly these set, for a caller that is in no signal lock.
__WAFFLE_VFORK_STATE void
__waffle_signal_restore_actions(const struct waffle_set_action *saved,
                                unsigned count);
// Defined in waffle_rlimit.c: how far the stack limits were lowered.
__WAFFLE_VFORK_STATE extern uint64_t __waffle_stack_drops;

#undef __WAFFLE_VFORK_STATE
#endif
