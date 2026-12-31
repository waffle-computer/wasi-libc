#ifndef __wasilibc___struct_dirent_h
#define __wasilibc___struct_dirent_h

#include <__typedef_ino_t.h>

#define _DIRENT_HAVE_D_TYPE

struct dirent {
  ino_t d_ino;
  unsigned char d_type;
#ifdef __wasip1__
  // As in musl and glibc, so sizeof works. readdir and scandir give whole records. A host's name can
  // be longer than NAME_MAX, and its record is longer then.
  char d_name[256];
#else
  char d_name[];
#endif
};

#endif
