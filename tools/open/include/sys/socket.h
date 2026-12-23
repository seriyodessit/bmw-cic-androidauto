/* sys/socket.h - QNX 6.3.2 io-net/npm-tcpip (NetBSD-derived) socket API, subset used by aapnetd.
 * Written from scratch. Functions live in the car's libsocket.so.2 [V:export list].
 * Constants are the NetBSD/QNX 6 values [doc]; only AF_INET/SOCK_STREAM are essential and
 * are the same in every BSD stack. aapnetd treats every setsockopt failure as non-fatal. */
#ifndef _QO_SYS_SOCKET_H
#define _QO_SYS_SOCKET_H
#include "../_qnx_open.h"
typedef _uint32 socklen_t;
typedef _uint8 sa_family_t;
struct sockaddr { _uint8 sa_len; sa_family_t sa_family; char sa_data[14]; };   /* BSD: sa_len first [doc] */
#define AF_INET 2                /* [doc][std BSD] */
#define PF_INET AF_INET
#define SOCK_STREAM 1            /* [doc][std BSD] */
#define SOL_SOCKET 0xffff        /* [doc] NetBSD */
#define SO_REUSEADDR 0x0004      /* [doc] NetBSD */
#define SO_KEEPALIVE 0x0008      /* [doc] NetBSD */
#define SO_SNDTIMEO 0x1005       /* [doc] NetBSD */
#define SO_RCVTIMEO 0x1006       /* [doc] NetBSD */
#define SHUT_RDWR 2              /* [std] */
__QBEGIN
int socket(int, int, int);
int bind(int, const struct sockaddr *, socklen_t);
int listen(int, int);
int accept(int, struct sockaddr *, socklen_t *);
int setsockopt(int, int, int, const void *, socklen_t);
ssize_t send(int, const void *, size_t, int);
ssize_t recv(int, void *, size_t, int);
int shutdown(int, int);
__QEND
#endif
