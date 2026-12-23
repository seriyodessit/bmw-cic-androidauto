#ifndef _QO_DEVCTL_H
#define _QO_DEVCTL_H
#include "_qnx_open.h"
#include "errno.h"
__QBEGIN
int devctl(int fd, int dcmd, void *data, size_t nbytes, int *info);   /* [doc] returns EOK or errno */
__QEND
#endif
