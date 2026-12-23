/* arpa/inet.h - subset. Written from scratch. */
#ifndef _QO_ARPA_INET_H
#define _QO_ARPA_INET_H
#include "../netinet/in.h"
__QBEGIN
int inet_aton(const char *, struct in_addr *);   /* [V:libc export] */
__QEND
#endif
