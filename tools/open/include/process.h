/* process.h - QNX spawn*(). P_NOWAIT = 1 [V:car plugin spawns cicaalive/dspload with it]. */
#ifndef _QO_PROCESS_H
#define _QO_PROCESS_H
#include "_qnx_open.h"
#define P_WAIT 0                 /* [doc] */
#define P_NOWAIT 1               /* [V:AAPlugin on the car] */
__QBEGIN
pid_t spawnv(int, const char *, char * const *);
pid_t spawnl(int, const char *, const char *, ...);
__QEND
#endif
