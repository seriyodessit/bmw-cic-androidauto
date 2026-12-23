#ifndef _QO_SCHED_H
#define _QO_SCHED_H
#include "_qnx_open.h"
/* QNX struct sched_param: 40 bytes [V: pthread_attr_t layout 76 bytes = 20 + 40 + 16, see pthread.h] */
struct sched_param {
    _int32 sched_priority;
    _int32 sched_curpriority;
    _int32 __spare[8];
};
#define SCHED_FIFO 1              /* [doc] */
#define SCHED_RR 2                /* [doc; prolific uses 2] */
#define SCHED_OTHER 3
__QBEGIN
int sched_yield(void);
int sched_get_priority_max(int);
int sched_get_priority_min(int);
int getprio(pid_t);              /* [doc] QNX: priority of the process's calling thread, -1 on error */
int setprio(pid_t, int);         /* [doc] QNX */
__QEND
#endif
