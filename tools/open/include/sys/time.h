#ifndef _QO_SYS_TIME_H
#define _QO_SYS_TIME_H
#include "../time.h"
struct timeval { long tv_sec; long tv_usec; };
__QBEGIN
int gettimeofday(struct timeval *, void *);
__QEND
#endif
