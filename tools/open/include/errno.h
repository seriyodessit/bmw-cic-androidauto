/* errno.h - QNX 6.3 errno */
#ifndef _QO_ERRNO_H
#define _QO_ERRNO_H
#include "_qnx_open.h"
__QBEGIN
extern int *__get_errno_ptr(void);   /* [V:libc export; prolific/umass use it] */
__QEND
#define errno (*__get_errno_ptr())   /* thread-safe form */
#define EOK 0
#define EPERM 1
#define ENOENT 2
#define ESRCH 3
#define EINTR 4          /* [V:libusbdi URB ABORTED -> 4] */
#define EIO 5
#define ENXIO 6
#define E2BIG 7
#define ENOEXEC 8
#define EBADF 9
#define ECHILD 10
#define EAGAIN 11        /* [V:pthread_mutex_lock count overflow -> 11] */
#define EWOULDBLOCK EAGAIN
#define ENOMEM 12
#define EACCES 13
#define EFAULT 14
#define EBUSY 16         /* [V:libusbdi URB in progress -> 16] */
#define EEXIST 17
#define EXDEV 18         /* [doc; upstream car log "rename err=18"] */
#define ENODEV 19
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22        /* [V:pthread_attr_setdetachstate -> 22] */
#define ENFILE 23
#define EMFILE 24
#define ENOTTY 25
#define EFBIG 27
#define ENOSPC 28
#define ESPIPE 29
#define EROFS 30
#define EMLINK 31
#define EPIPE 32
#define EDOM 33
#define ERANGE 34
#define EDEADLK 45       /* [V:pthread_mutex_lock -> 45] */
#define ENOTSUP 48
#define EOVERFLOW 79     /* [V:libc __stat_check] */
#define ENOSYS 89
#define EINPROGRESS 236
#define ETIMEDOUT 260    /* [V:libusbdi URB TIMEOUT -> 0x104] */
#endif
