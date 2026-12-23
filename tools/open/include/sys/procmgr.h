/* sys/procmgr.h - procmgr_daemon() [V:libc export]. flags 0 = chdir("/"), close every fd,
 * fds 0-2 -> /dev/null, umask(0); the parent's waitpid() returns status [doc]. */
#ifndef _QO_SYS_PROCMGR_H
#define _QO_SYS_PROCMGR_H
#include "../_qnx_open.h"
__QBEGIN
int procmgr_daemon(int status, unsigned flags);
__QEND
#endif
