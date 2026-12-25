// Copyright (c) 2016 Nuxi, https://nuxi.nl/
//
// SPDX-License-Identifier: BSD-2-Clause

#ifndef COMMON_CLOCK_H
#define COMMON_CLOCK_H

#define CLOCKID_REALTIME 0
#define CLOCKID_MONOTONIC 1
#define CLOCKID_PROCESS_CPUTIME_ID 2
#define CLOCKID_THREAD_CPUTIME_ID 3
#define CLOCKID_BOOTTIME 7
#define CLOCKID_REALTIME_ALARM 8
#define CLOCKID_BOOTTIME_ALARM 9

// In this implementation we define clockid_t as a pointer type, so that
// we can implement them as full objects. Right now we only use those
// objects to store the raw ABI-level clock identifier, but in the
// future we can use this to provide support for the CPU time of other
// threads and processes and for clock file descriptors.
struct __clockid {
  int id;
};

#endif
