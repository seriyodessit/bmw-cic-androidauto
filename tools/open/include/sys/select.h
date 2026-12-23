/* sys/select.h - select() is in the car's libc.so.2 [V:export; car inetd imports it].
 * fd_set = bitmap of 32-bit words, bit (fd%32) of word fd/32 (BSD layout) [doc]; aapnetd only uses
 * fds < 32 in it (asserted at run time), so FD_SETSIZE does not matter. */
#ifndef _QO_SYS_SELECT_H
#define _QO_SYS_SELECT_H
#include "time.h"
#define FD_SETSIZE 256
typedef struct { _uint32 fds_bits[FD_SETSIZE / 32]; } fd_set;
#define FD_ZERO(s) do { unsigned _i; for (_i = 0; _i < FD_SETSIZE / 32; ++_i) (s)->fds_bits[_i] = 0; } while (0)
#define FD_SET(fd, s) ((s)->fds_bits[(unsigned)(fd) / 32] |= 1u << ((unsigned)(fd) % 32))
#define FD_ISSET(fd, s) (((s)->fds_bits[(unsigned)(fd) / 32] >> ((unsigned)(fd) % 32)) & 1u)
__QBEGIN
int select(int, fd_set *, fd_set *, fd_set *, struct timeval *);
__QEND
#endif
