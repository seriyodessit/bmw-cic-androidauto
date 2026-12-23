#ifndef _QO_FCNTL_H
#define _QO_FCNTL_H
#include "_qnx_open.h"
#define O_RDONLY 0x0000          /* [std] */
#define O_WRONLY 0x0001          /* [V:libc __parse_oflag "w"=0x301] */
#define O_RDWR   0x0002          /* [V:libc __parse_oflag "+" ors 2] */
#define O_APPEND 0x0008          /* [V:libc __parse_oflag "a"=0x109] */
#define O_NONBLOCK 0x0080        /* [doc] unused */
#define O_CREAT  0x0100          /* [V:creat()/__parse_oflag] */
#define O_TRUNC  0x0200          /* [V:creat()/__parse_oflag] */
#define O_EXCL   0x0400          /* [V:libc __parse_oflag "x"] */
#define F_SETFD 2                /* [doc] aapnetd: close-on-exec for its sockets (failure only logged) */
#define FD_CLOEXEC 1             /* [doc] */
__QBEGIN
int open(const char *, int, ...);
int creat(const char *, mode_t);
int fcntl(int, int, ...);
__QEND
#endif
