/* Minimal POSIX surface for LiberNT's ntfsimg on mingw. */
#pragma once
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#ifndef EDQUOT
#define EDQUOT ENOSPC
#endif
#ifndef ESTALE
#define ESTALE EIO
#endif
#define O_CLOEXEC (_O_BINARY | _O_NOINHERIT)
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
typedef unsigned uid_t;
typedef unsigned gid_t;
#ifdef __cplusplus
extern "C" {
#endif
ssize_t pread(int, void*, size_t, off_t);
ssize_t pwrite(int, const void*, size_t, off_t);
int fsync(int);
int flock(int, int);
ssize_t getline(char**, size_t*, FILE*);
uid_t getuid(void); gid_t getgid(void);
#ifdef __cplusplus
}
#endif
