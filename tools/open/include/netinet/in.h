/* netinet/in.h - QNX 6.3.2 (BSD layout with sin_len), subset used by aapnetd. Written from scratch [doc]. */
#ifndef _QO_NETINET_IN_H
#define _QO_NETINET_IN_H
#include "../sys/socket.h"
typedef _uint16 in_port_t;
typedef _uint32 in_addr_t;
struct in_addr { in_addr_t s_addr; };
struct sockaddr_in {             /* 16 bytes, BSD 4.4 layout [doc] */
    _uint8 sin_len;
    sa_family_t sin_family;
    in_port_t sin_port;          /* network order */
    struct in_addr sin_addr;     /* network order */
    char sin_zero[8];
};
#define IPPROTO_TCP 6            /* [std] */
__QBEGIN
_uint32 htonl(_uint32);          /* [V:libc export] */
_uint16 htons(_uint16);          /* [V:libc export] */
__QEND
#endif
