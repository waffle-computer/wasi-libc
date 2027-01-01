#define _GNU_SOURCE
#include <common/time.h>
#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <wasi/api.h>
#include <wasi/descriptor_table.h>
#include <wasi/file_utils.h>
#include <wasi/waffle_cancel.h>
#include <wasi/waffle_poll.h>
#include <wasi/report-error.h>

#if !defined(__wasip1__)
#include <stddefer.h>
#endif

#if defined(__wasip1__)
#include <stdint.h>
#include <stdlib.h>
#include <sys/select.h>
#include <wasi/waffle_continuation_arena.h>
#include <wasi/waffle_posix.h>

// Waffle: a marked event carries the descriptor's state as Linux's poll
// computes it, so a drained pipe or pseudoterminal master whose peer left
// reports POLLHUP alone, and a terminal whose master left reports POLLIN,
// POLLOUT, POLLERR and POLLHUP. poll reports the state as it is, masked to the
// requested events as Linux masks it. A stock host's events keep the mapping
// below.
static short waffle_revents(__wasi_eventrwflags_t flags, short events) {
  short revents = 0;
  if ((flags & __WAFFLE_EVENTRWFLAGS_IN) != 0)
    revents |= POLLRDNORM;
  if ((flags & __WAFFLE_EVENTRWFLAGS_OUT) != 0)
    revents |= POLLWRNORM;
  if ((flags & __WAFFLE_EVENTRWFLAGS_ERR) != 0)
    revents |= POLLERR;
  if ((flags & __WAFFLE_EVENTRWFLAGS_HUP) != 0)
    revents |= POLLHUP;
  if ((flags & __WAFFLE_EVENTRWFLAGS_NVAL) != 0)
    revents |= POLLNVAL;
  if ((flags & __WAFFLE_EVENTRWFLAGS_RDHUP) != 0)
    revents |= POLLRDHUP;
  return revents & (events | POLLERR | POLLHUP | POLLNVAL);
}

// Waffle: a thread may have a stack of 64 KiB, so only the lists of a short
// call are on it.
#define STACK_ENTRIES 8
// One subscription for each direction of an entry, and one for the timeout.
#define MAX_SUBSCRIPTIONS(nfds) (2 * (nfds) + 1)
// Each subscription has room for its event.
#define SUBSCRIPTION_BYTES                                                     \
  (sizeof(__wasi_subscription_t) + sizeof(__wasi_event_t))

// Linux refuses more entries than the process may have descriptors, which are
// FD_SETSIZE in Waffle. A stock host names no limit, so there the lists only
// have to fit in memory.
static size_t max_entries(void) {
  if (__waffle_poll_fd_state_hook)
    return FD_SETSIZE;
  return (SIZE_MAX / SUBSCRIPTION_BYTES - 1) / 2;
}

// Both lists have room for MAX_SUBSCRIPTIONS(nfds).
static int poll_with_lists(struct pollfd *fds, size_t nfds,
                           const struct timespec *timeout,
                           const struct __waffle_poll_mask *mask,
                           __wasi_subscription_t *subscriptions,
                           __wasi_event_t *events) {
  // Construct events for poll().
  size_t nsubscriptions = 0;

  for (size_t i = 0; i < nfds; ++i) {
    struct pollfd *pollfd = &fds[i];
    if (pollfd->fd < 0)
      continue;
    // Strip POLLPRI as it is never reported in WASI.
    short events = pollfd->events & ~POLLPRI;
    bool created_events = false;
    if ((events & POLLRDNORM) != 0) {
      // When POLLRDHUP is also requested, FD_READ already covers peer half-close
      // and carries __WAFFLE_EVENTRWFLAGS_RDHUP, keeping <= 2 subs per pollfd.
      __wasi_subscription_t *subscription = &subscriptions[nsubscriptions++];
      *subscription = (__wasi_subscription_t){
          .userdata = (uintptr_t)pollfd,
          .u.tag = __WASI_EVENTTYPE_FD_READ,
          .u.u.fd_read.file_descriptor = pollfd->fd,
      };
      created_events = true;
    } else if ((events & POLLRDHUP) != 0) {
      if (!__waffle_poll_fd_state_hook) {
        errno = ENOSYS;
        return -1;
      }
      __wasi_subscription_t *subscription = &subscriptions[nsubscriptions++];
      *subscription = (__wasi_subscription_t){
          .userdata = (uintptr_t)pollfd,
          .u.tag = __WAFFLE_EVENTTYPE_FD_RDHUP,
          .u.u.fd_read.file_descriptor = pollfd->fd,
      };
      created_events = true;
    }
    if ((events & POLLWRNORM) != 0) {
      __wasi_subscription_t *subscription = &subscriptions[nsubscriptions++];
      *subscription = (__wasi_subscription_t){
          .userdata = (uintptr_t)pollfd,
          .u.tag = __WASI_EVENTTYPE_FD_WRITE,
          .u.u.fd_write.file_descriptor = pollfd->fd,
      };
      created_events = true;
    }

    if (created_events)
      continue;

    // Linux reports errors and hangups even when the caller asks for
    // neither direction. FD_STATE uses the FD_READ payload for that wait.
    if (__waffle_poll_fd_state_hook) {
      subscriptions[nsubscriptions++] = (__wasi_subscription_t){
          .userdata = (uintptr_t)pollfd,
          .u.tag = __waffle_poll_fd_state_hook(),
          .u.u.fd_read.file_descriptor = pollfd->fd,
      };
      continue;
    }

    // Stock Preview 1 skips empty entries and rejects unsupported masks.
    if (events != 0) {
      errno = ENOSYS;
      return -1;
    }
  }

  // Create extra event for the timeout.
  if (timeout) {
    __wasi_subscription_t *subscription = &subscriptions[nsubscriptions++];
    *subscription = (__wasi_subscription_t){
        .u.tag = __WASI_EVENTTYPE_CLOCK,
        .u.u.clock.id = __WASI_CLOCKID_REALTIME,
    };
    // ppoll_checked has validated the fields, so this only clamps.
    (void)timespec_to_timestamp_clamp(timeout,
                                      &subscription->u.u.clock.timeout);
  }

  // Waffle: with nothing to watch and no timeout, only a signal ends the wait,
  // as on Linux. Preview 1 rejects an empty poll_oneoff, so a clock that never
  // fires gives the host a subscription to hold. A stock host delivers no
  // signals, so there the empty call keeps failing below.
  if (__waffle_poll_fd_state_hook && nsubscriptions == 0) {
    subscriptions[nsubscriptions++] = (__wasi_subscription_t){
        .u.tag = __WASI_EVENTTYPE_CLOCK,
        .u.u.clock.id = __WASI_CLOCKID_MONOTONIC,
        .u.u.clock.timeout = UINT64_MAX,
    };
  }

  // Execute poll().
  size_t nevents;
  __wasi_errno_t error;
  if (__waffle_sleep_poll_hook) {
    error = __waffle_sleep_poll_hook(subscriptions, events, nsubscriptions,
                                     &nevents, mask ? &mask->bits : NULL);
  } else if (mask) {
    error = mask->wait(subscriptions, events, nsubscriptions, &nevents,
                       &mask->bits);
  } else {
    error = WAFFLE_CANCEL_WINDOW(
        __WASI_ERRNO_INTR, __imported_wasi_snapshot_preview1_poll_oneoff(
                               (int32_t)subscriptions, (int32_t)events,
                               (int32_t)nsubscriptions, (int32_t)&nevents));
  }
  if (error != 0) {
    // WASI's poll requires at least one subscription, or else it returns
    // `EINVAL`. Since a `poll` with nothing to wait for is valid in POSIX,
    // return `ENOTSUP` to indicate that we don't support that case.
    //
    // Stock WASI has no signals, so if none of the user-provided `pollfd`
    // elements, nor the timeout, led us to producing even one subscription
    // to wait for, there would be no way for the poll to wake up. WASI
    // returns `EINVAL` in this case, but for users of `poll`, `ENOTSUP` is
    // more likely to be understood.
    if (nsubscriptions == 0 && error != __WASI_ERRNO_INTR)
      errno = ENOTSUP;
    else
      errno = error;
    return -1;
  }

  // Set revents fields. One flag serves the whole call: a host marks every fd
  // event or none, so a marked event says the host reports each state itself.
  bool marked = false;
  for (size_t i = 0; i < nevents; ++i) {
    const __wasi_event_t *event = &events[i];
    if (event->type == __WASI_EVENTTYPE_FD_READ ||
        event->type == __WASI_EVENTTYPE_FD_WRITE ||
        event->type == __WAFFLE_EVENTTYPE_FD_STATE ||
        event->type == __WAFFLE_EVENTTYPE_FD_RDHUP) {
      struct pollfd *pollfd = (struct pollfd *)(uintptr_t)event->userdata;
      __wasi_eventrwflags_t flags = event->fd_readwrite.flags;
      if ((flags & __WAFFLE_EVENTRWFLAGS_REVENTS) != 0) {
        pollfd->revents |= waffle_revents(flags, pollfd->events);
        marked = true;
      } else if (event->error == __WASI_ERRNO_BADF) {
        // Invalid file descriptor.
        pollfd->revents |= POLLNVAL;
      } else if (event->error == __WASI_ERRNO_PIPE) {
        // Hangup on write side of pipe.
        pollfd->revents |= POLLHUP;
      } else if (event->error != 0) {
        // Another error occurred.
        pollfd->revents |= POLLERR;
      } else {
        // Data can be read or written.
        if (event->type == __WASI_EVENTTYPE_FD_READ) {
          pollfd->revents |= POLLRDNORM;
          if (event->fd_readwrite.flags &
              __WASI_EVENTRWFLAGS_FD_READWRITE_HANGUP) {
            pollfd->revents |= POLLHUP;
          }
        } else if (event->type == __WASI_EVENTTYPE_FD_WRITE) {
          pollfd->revents |= POLLWRNORM;
          if (event->fd_readwrite.flags &
              __WASI_EVENTRWFLAGS_FD_READWRITE_HANGUP) {
            pollfd->revents |= POLLHUP;
          }
        }
      }
    }
  }

  // Return the number of events with a non-zero revents value.
  int retval = 0;
  for (size_t i = 0; i < nfds; ++i) {
    struct pollfd *pollfd = &fds[i];
    // POLLHUP contradicts with POLLWRNORM, except in a state the host
    // reported as Linux computes it.
    if (!marked && (pollfd->revents & POLLHUP) != 0)
      pollfd->revents &= ~POLLWRNORM;
    if (pollfd->revents != 0)
      ++retval;
  }
  return retval;
}

// A signal handler may call poll, also while malloc is interrupted. malloc
// holds handlers back until it has returned (wasi/waffle_signal_lock.h), so
// none of them finds its lock taken by its own thread.
static int ppoll_impl(struct pollfd *fds, size_t nfds,
                      const struct timespec *timeout,
                      const struct __waffle_poll_mask *mask) {
  __wasi_subscription_t few_subscriptions[MAX_SUBSCRIPTIONS(STACK_ENTRIES)];
  __wasi_event_t few_events[MAX_SUBSCRIPTIONS(STACK_ENTRIES)];
  __wasi_subscription_t *subscriptions = few_subscriptions;
  __wasi_event_t *events = few_events;
  if (nfds > STACK_ENTRIES) {
    size_t count = MAX_SUBSCRIPTIONS(nfds);
    subscriptions = malloc(count * SUBSCRIPTION_BYTES);
    if (!subscriptions) {
      errno = ENOMEM;
      return -1;
    }
    events = (__wasi_event_t *)(subscriptions + count);
  }
  int ready = poll_with_lists(fds, nfds, timeout, mask, subscriptions, events);
  if (subscriptions != few_subscriptions) {
    int saved = errno;
    free(subscriptions);
    errno = saved;
  }
  return ready;
}

#elif defined(__wasip2__)

typedef struct {
  struct pollfd *pollfd;
  descriptor_table_entry_t entry;
  short events;
} state_t;

struct poll_state_t {
  state_t *states;
  poll_borrow_pollable_t *pollables;
  size_t len;
  size_t cap;

  int event_count;
  struct pollfd *cur_pollfd;
  descriptor_table_entry_t *cur_entry;
};

int __wasilibc_poll_add(poll_state_t *state, short events,
                        poll_borrow_pollable_t pollable) {
  if (state->len >= state->cap) {
    errno = ENOMEM;
    return -1;
  }
  assert(state->cur_pollfd);
  assert(state->cur_entry);
  state->states[state->len].pollfd = state->cur_pollfd;
  state->states[state->len].events = events;
  descriptor_table_entry_inc(*state->cur_entry);
  state->states[state->len].entry = *state->cur_entry;
  state->pollables[state->len] = pollable;
  state->len += 1;
  return 0;
}

void __wasilibc_poll_ready(poll_state_t *state, short events) {
  assert(state->cur_pollfd);
  if (events != 0) {
    if (state->cur_pollfd->revents == 0) {
      ++state->event_count;
    }
    state->cur_pollfd->revents |= events;
  }
}

static int ppoll_impl(struct pollfd *fds, size_t nfds,
                      const struct timespec *timeout) {

  size_t max_pollables = (2 * nfds) + 1;
  state_t states[max_pollables];
  poll_borrow_pollable_t pollables[max_pollables];

  poll_state_t state;
  state.states = states;
  state.pollables = pollables;
  state.len = 0;
  state.cap = max_pollables;
  state.event_count = 0;
  state.cur_pollfd = NULL;
  state.cur_entry = NULL;

  defer {
    for (size_t i = 0; i < state.len; i++)
      descriptor_table_entry_dec(state.states[i].entry);
  }

  for (size_t i = 0; i < nfds; ++i) {
    struct pollfd *pollfd = fds + i;
    if (pollfd->fd < 0)
      continue;
    state.cur_pollfd = pollfd;
    defer state.cur_pollfd = NULL;

    descriptor_table_entry_t entry;
    if (descriptor_table_get(pollfd->fd, &entry) < 0) {
      __wasilibc_poll_ready(&state, POLLNVAL);
      continue;
    }
    defer descriptor_table_entry_dec(entry);

    state.cur_entry = &entry;
    defer state.cur_entry = NULL;

    // If this descriptor has a custom registration function then
    // use that exclusively.
    if (entry.vtable->poll_register) {
      if (entry.vtable->poll_register(entry.data, &state, pollfd->events) < 0)
        return -1;
      continue;
    }

    // Strip POLLPRI, it is never reported in WASI (no OOB data).
    short events = pollfd->events & ~POLLPRI;

    // Without a custom registration handle read/write readiness
    // below, but everything else is unsupported.
    if (events & ~(POLLRDNORM | POLLWRNORM)) {
      errno = EOPNOTSUPP;
      return -1;
    }

    if (events & POLLRDNORM) {
      if (entry.vtable->get_read_stream) {
        wasi_read_t read;
        if (entry.vtable->get_read_stream(entry.data, &read) < 0)
          return -1;
        if (__wasilibc_poll_add_input_stream(&state, read.input,
                                             read.pollable) < 0)
          return -1;
      } else {
        errno = EOPNOTSUPP;
        return -1;
      }
    }

    if (events & POLLWRNORM) {
      if (entry.vtable->get_write_stream) {
        wasi_write_t write;
        if (entry.vtable->get_write_stream(entry.data, &write) < 0)
          return -1;
        if (__wasilibc_poll_add_output_stream(&state, write.output,
                                              write.pollable) < 0)
          return -1;
      } else {
        errno = EOPNOTSUPP;
        return -1;
      }
    }
  }

  struct timespec zero_timeout = {0};
  if (state.event_count > 0)
    timeout = &zero_timeout;

  poll_own_pollable_t timeout_pollable = {0};
  size_t pollable_count = state.len;
  if (timeout) {
    monotonic_clock_duration_t timeout_ns;
    (void)timespec_to_instant_clamp(timeout, &timeout_ns);
    timeout_pollable = monotonic_clock_subscribe_duration(timeout_ns);
    pollables[pollable_count++] = poll_borrow_pollable(timeout_pollable);
  }
  defer {
    if (timeout_pollable.__handle != 0)
      poll_pollable_drop_own(timeout_pollable);
  }

  wasip2_list_u32_t ready;
  poll_list_borrow_pollable_t list = {.ptr = pollables, .len = pollable_count};
  poll_poll(&list, &ready);
  defer wasip2_list_u32_free(&ready);

  for (size_t i = 0; i < ready.len; ++i) {
    size_t index = ready.ptr[i];
    if (index >= state.len)
      continue;
    state_t *ready_state = &states[index];
    descriptor_table_entry_t *entry = &ready_state->entry;
    state.cur_pollfd = ready_state->pollfd;
    state.cur_entry = entry;
    if (entry->vtable->poll_finish) {
      entry->vtable->poll_finish(entry->data, &state, ready_state->events);
    } else {
      __wasilibc_poll_ready(&state, ready_state->events);
    }
  }

  return state.event_count;
}

#elif defined(__wasip3__)

typedef struct {
  descriptor_table_entry_t entry;
  struct pollfd *pollfd;
  uint32_t waitable;
  // Callback/data pointer to invoke when `waitable` receives an event, and that
  // runs any completion logic and figures out what to do next.
  poll_ready_t ready;
  void *ready_data;
} state_t;

struct poll_state_t {
  state_t *states;
  size_t len;
  size_t cap;

  wasip3_waitable_set_t set;

  int event_count;
  struct pollfd *cur_pollfd;
  descriptor_table_entry_t *cur_entry;
};

int __wasilibc_poll_add(poll_state_t *state, uint32_t waitable,
                        poll_ready_t ready, void *ready_data) {
  if (state->len >= state->cap) {
    errno = ENOMEM;
    return -1;
  }
  assert(state->cur_pollfd);
  assert(state->cur_entry);
  state->states[state->len].pollfd = state->cur_pollfd;
  state->states[state->len].waitable = waitable;
  state->states[state->len].ready = ready;
  state->states[state->len].ready_data = ready_data;
  descriptor_table_entry_inc(*state->cur_entry);
  state->states[state->len].entry = *state->cur_entry;
  wasip3_waitable_join(waitable, state->set);
  state->len += 1;
  return 0;
}

void __wasilibc_poll_ready(poll_state_t *state, short events) {
  assert(state->cur_pollfd);
  // POLLERR, POLLHUP and POLLNVAL are always reported, regardless of the
  // events the caller requested; only the maskable readiness events are
  // filtered by the requested set.
  short unmaskable = events & (POLLERR | POLLHUP | POLLNVAL);
  events = (events & state->cur_pollfd->events) | unmaskable;
  if (events != 0) {
    if (state->cur_pollfd->revents == 0) {
      ++state->event_count;
    }
    state->cur_pollfd->revents |= events;
  }
}

static int ppoll_impl(struct pollfd *fds, size_t nfds,
                      const struct timespec *timeout) {
  // TODO(wasip3) this calculation of 2n+1 is a coarse approximation but not
  // necessarily accurate. This worked well for wasip2 but this should be
  // revisited for wasip3. Maybe make this a dynamically allocated array?
  size_t max_pollables = (2 * nfds) + 1;
  state_t states[max_pollables];

  poll_state_t state;
  state.set = wasip3_waitable_set_new();
  state.states = states;
  state.len = 0;
  state.cap = max_pollables;
  state.event_count = 0;
  state.cur_pollfd = NULL;
  state.cur_entry = NULL;

  // Schedule cleanup of `state`, notably every waitable that's still in it, all
  // the entries, and then the waitable-set itself.
  defer {
    for (size_t i = 0; i < state.len; i++) {
      state_t *s = &state.states[i];
      if (s->waitable)
        wasip3_waitable_join(s->waitable, 0);
      if (s->ready)
        s->ready(s->ready_data, NULL, NULL);
      descriptor_table_entry_dec(s->entry);
    }
    wasip3_waitable_set_drop(state.set);
  }

  // Tracks the timeout, if any, and the subtask being used to wait on that.
  // Additioanlly schedule cleanup of this subtask.
  wasip3_subtask_t timeout_subtask = 0;
  defer {
    if (timeout_subtask != 0) {
      wasip3_waitable_join(timeout_subtask, 0);
      wasip3_subtask_cancel(timeout_subtask);
      wasip3_subtask_drop(timeout_subtask);
    }
  }

  for (size_t i = 0; i < nfds; ++i) {
    struct pollfd *pollfd = fds + i;
    if (pollfd->fd < 0)
      continue;
    state.cur_pollfd = pollfd;
    defer state.cur_pollfd = NULL;

    descriptor_table_entry_t entry;
    if (descriptor_table_get(pollfd->fd, &entry) < 0) {
      __wasilibc_poll_ready(&state, POLLNVAL);
      continue;
    }
    defer descriptor_table_entry_dec(entry);

    state.cur_entry = &entry;
    defer state.cur_entry = NULL;

    // If this descriptor has a custom registration function then
    // use that exclusively.
    if (entry.vtable->poll_register) {
      if (entry.vtable->poll_register(entry.data, &state, pollfd->events) < 0)
        return -1;
      continue;
    }

    // Strip POLLPRI, it is never reported in WASI (no OOB data).
    short events = pollfd->events & ~POLLPRI;

    // Without a custom registration handle read/write readiness
    // below, but everything else is unsupported.
    if (events & ~(POLLRDNORM | POLLWRNORM)) {
      errno = EOPNOTSUPP;
      return -1;
    }

    if (events & POLLRDNORM) {
      if (entry.vtable->get_read_stream) {
        wasi_read_t read;
        if (entry.vtable->get_read_stream(entry.data, &read) < 0)
          return -1;
        defer STRONG_UNLOCK(*read.state->lock);
        if (__wasilibc_read_poll(read.state, &state) < 0)
          return -1;
      } else {
        errno = EOPNOTSUPP;
        return -1;
      }
    }

    if (events & POLLWRNORM) {
      if (entry.vtable->get_write_stream) {
        wasi_write_t write;
        if (entry.vtable->get_write_stream(entry.data, &write) < 0)
          return -1;
        defer STRONG_UNLOCK(*write.state->lock);
        if (__wasilibc_write_poll(write.state, &state) < 0)
          return -1;
      } else {
        errno = EOPNOTSUPP;
        return -1;
      }
    }
  }

  // If something ended up being ready during registration then zero out the
  // timeout and continue proceeding as if this is a non-blocking call.
  struct timespec zero_timeout = {0};
  if (state.event_count > 0)
    timeout = &zero_timeout;

  // If a timeout is specified then spawn a subtask using
  // `monotonic-clock#wait-for`. This subtask is then added to the
  // waitable-set.  If the timeout completes immediately then pretend like
  // there's no timeout and keep going.
  //
  // Note that in `out`, the exit of this function, the subtask is cleaned up
  // if it's still in-progress.
  if (timeout) {
    uint64_t timeout_ns;
    (void)timespec_to_instant_clamp(timeout, &timeout_ns);
    wasip3_subtask_status_t status = monotonic_clock_wait_for(timeout_ns);
    if (WASIP3_SUBTASK_STATE(status) == WASIP3_SUBTASK_RETURNED) {
      timeout = &zero_timeout;
    } else {
      timeout_subtask = WASIP3_SUBTASK_HANDLE(status);
      wasip3_waitable_join(timeout_subtask, state.set);
    }
  }

  // Perform the actual blocking operation, if applicable. If the timeout is
  // still nonzero at this point then it means that it's time to actually
  // block. That handles the case where the timeout is null as no subtask
  // was spawned and this will wait indefinitely. It also handles the case of a
  // timeout where a subtask was spawned and it's in the set being waited on.
  //
  // If the timeout is 0, however, then just perform a poll-style operation to
  // see what happened.
  wasip3_event_t event;
  if (!timeout || timeout->tv_sec != 0 || timeout->tv_nsec != 0) {
    wasip3_waitable_set_wait(state.set, &event);
  } else {
    wasip3_waitable_set_poll(state.set, &event);

    // If nothing happened after this `poll`, then yield to the runtime to allow
    // harvesting any events and avoid starvation if we're being called in a
    // loop with a timeout of 0.
    if (event.event == WASIP3_EVENT_NONE) {
      wasip3_thread_yield();
      wasip3_waitable_set_poll(state.set, &event);
    }
  }
  while (event.event != WASIP3_EVENT_NONE) {
    // If this event is for the timeout subtask then that's handled directly
    // here as it's not related to any fds. Upon receiving the terminal status
    // of the subtask it's no longer candidate for cancellation so it's
    // immediately dropped and zero'd out to avoid processing in the `out` label
    // below.
    if (event.waitable == timeout_subtask) {
      assert(event.event == WASIP3_EVENT_SUBTASK);
      assert(event.code == WASIP3_SUBTASK_RETURNED);
      wasip3_subtask_drop(timeout_subtask);
      timeout_subtask = 0;
    } else {
      // If this event is not for the timeout subtask then it's something that
      // was added to the waitable-set. That's processed here directly. Search
      // through the list of `state_t` waitables, find the right one, and invoke
      // its `ready` callback. The `ready` callback will dictate what to do
      // with `event` and will call `__wasilibc_poll_ready` as appropriate.
      //
      // TODO: having to search through the list isn't great, but short of
      // having some sort of hash table or map going from waitable->state_t
      // that's the best that can be done right. At least `poll` as a POSIX
      // interface is expected to take linear time, right?
      for (size_t i = 0; i < state.len; i++) {
        state_t *p = &state.states[i];
        if (p->waitable != event.waitable)
          continue;
        state.cur_pollfd = p->pollfd;
        // Remove this waitable from the `waitable-set` as the `ready`
        // operation might end up deleting the handle. Set the list here to 0
        // so it's not removed down below.
        //
        // Then invoke the custom callback originally added for this
        // which will handle any necessary completion logic and updating
        // `state.pollfd` with various events.
        wasip3_waitable_join(p->waitable, 0);
        p->waitable = 0;
        assert(p->ready);
        p->ready(p->ready_data, &state, &event);
        p->ready = NULL;
        p->ready_data = NULL;
        state.cur_pollfd = NULL;
      }
    }

    // After this event has finished being processed try to get another event.
    // This will drain the waitable-set of all ready events in one invocation of
    // this function and avoid unncessary setup/teardown in `poll`, in theory.
    wasip3_waitable_set_poll(state.set, &event);
  }

  return state.event_count;
}

#elif defined(__webp2__)

static int ppoll_impl(struct pollfd *fds, size_t nfds,
                      const struct timespec *timeout) {
  int ready = 0;
  for (size_t i = 0; i < nfds; i++) {
    struct pollfd *pollfd = &fds[i];
    if (pollfd->fd < 0) {
      continue;
    }

    descriptor_table_entry_t entry;
    if (descriptor_table_get(pollfd->fd, &entry)) {
      pollfd->revents = POLLNVAL;
    } else {
      if (entry.vtable->read) {
        pollfd->revents = pollfd->events & POLLRDNORM;
      }
      if (entry.vtable->write) {
        pollfd->revents = pollfd->events & POLLWRNORM;
      }
    }
    if (pollfd->revents != 0) {
      ready++;
    }
  }

  // We cannot actually sit and wait for files to become available, but because
  // our stdin, stdout, and stderr are always ready, most user code should
  // never hit this.
  bool zero_timeout = timeout && timeout->tv_sec == 0 && timeout->tv_nsec == 0;
  if (ready == 0 && !zero_timeout) {
    // If we actually return from this, we risk user code going into an
    // infinite loop. Therefore we noisily exit.
    __wasilibc_report_error("blocking ppoll is not supported");
    exit(1);
  }
  return ready;
}

#else
#error "Unknown WASI version"
#endif

// WASI has no out-of-band data. Only Waffle can still watch for errors
// and hangups when every entry asks for POLLPRI alone.
static int validate_something_not_pollpri(struct pollfd *fds, size_t nfds) {
#if defined(__wasip1__)
  if (__waffle_poll_fd_state_hook)
    return 0;
#endif
  bool has_pri_only = false;
  bool has_non_pri = false;
  for (size_t i = 0; i < nfds; ++i) {
    if (fds[i].fd < 0 || fds[i].events == 0)
      continue;
    if (fds[i].events & ~POLLPRI)
      has_non_pri = true;
    else
      has_pri_only = true;
  }
  if (has_pri_only && !has_non_pri) {
    errno = ENOSYS;
    return -1;
  }
  return 0;
}

static int ppoll_checked(struct pollfd *fds, nfds_t nfds,
                         const struct timespec *timeout,
                         const struct __waffle_poll_mask *mask) {
  if (timeout && (timeout->tv_sec < 0 || timeout->tv_nsec >= 1000000000 ||
                  timeout->tv_nsec < 0)) {
    errno = EINVAL;
    return -1;
  }
#if defined(__wasip1__)
  if (nfds > max_entries()) {
    errno = EINVAL;
    return -1;
  }
#endif
  if (validate_something_not_pollpri(fds, nfds) < 0)
    return -1;
  for (size_t i = 0; i < nfds; ++i)
    fds[i].revents = 0;
#if defined(__wasip1__)
  return ppoll_impl(fds, nfds, timeout, mask);
#else
  (void)mask;
  return ppoll_impl(fds, nfds, timeout);
#endif
}

int __waffle_poll_point(struct pollfd *fds, nfds_t nfds,
                        const struct timespec *timeout,
                        const struct __waffle_poll_mask *mask) {
  int outer = __waffle_cancel_point_enter();
  return __waffle_cancel_point_finish(outer,
                                      ppoll_checked(fds, nfds, timeout, mask));
}
