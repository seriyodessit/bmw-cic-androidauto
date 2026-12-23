/* sys/wait.h - waitpid. WNOHANG = 0x40 [V:car plugin polls cicaalive with it]. Status macros [doc] (SysV). */
#ifndef _QO_SYS_WAIT_H
#define _QO_SYS_WAIT_H
#include "../_qnx_open.h"
#define WNOHANG 0x0040
#define WIFEXITED(s) (((s) & 0xff) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0xff) != 0 && ((s) & 0xff) != 0x7f)
#define WTERMSIG(s) ((s) & 0x7f)
__QBEGIN
pid_t waitpid(pid_t, int *, int);
__QEND
#endif
