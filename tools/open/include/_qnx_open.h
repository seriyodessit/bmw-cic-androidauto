/* _qnx_open.h - common base types for the hand-written QNX 6.3.2 (SH4 little endian) headers.
 * Written from scratch for the open (GCC 13 + binutils) build of AAPlugin. NOT QNX headers.
 * Tags used in all these headers:
 *   [V:x]  verified against the car's own binaries (x = where; see tools/open/NOTES_A.md)
 *   [std]  value fixed by POSIX/C/USB spec and identical in QNX
 *   [doc]  from public QNX 6.3 documentation, NOT verified in the car binaries
 *   [GUESS] unverified, only used where a wrong value is harmless (marked why) */
#ifndef _QNX_OPEN_H
#define _QNX_OPEN_H
#include <stddef.h>
#include <stdarg.h>
#ifdef __cplusplus
#define __QBEGIN extern "C" {
#define __QEND }
#else
#define __QBEGIN
#define __QEND
#endif
typedef int ssize_t;
typedef long off_t;                 /* [V:libc lseek/ftruncate 32-bit entries] */
typedef long long off64_t;
typedef int pid_t;
typedef unsigned int mode_t;
typedef int uid_t;
typedef int gid_t;
typedef long time_t;                /* 32-bit; [V:libc time() returns one word] */
typedef unsigned long clock_t;
typedef unsigned long ino_t;
typedef unsigned long dev_t;
typedef unsigned long nlink_t;
typedef long blksize_t;
typedef int clockid_t;
typedef int timer_t;
typedef unsigned char _uint8;
typedef unsigned short _uint16;
typedef unsigned int _uint32;
typedef unsigned long long _uint64;
typedef signed char _int8;
typedef short _int16;
typedef int _int32;
typedef long long _int64;
typedef _uint8 _Uint8t; typedef _uint16 _Uint16t; typedef _uint32 _Uint32t; typedef _uint64 _Uint64t;
typedef _int8 _Int8t; typedef _int16 _Int16t; typedef _int32 _Int32t; typedef _int64 _Int64t;
#endif
