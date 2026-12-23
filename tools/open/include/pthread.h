/* pthread.h - QNX 6.3 pthreads (libc.so.2) */
#ifndef _QO_PTHREAD_H
#define _QO_PTHREAD_H
#include "_qnx_open.h"
#include "time.h"
#include "sched.h"
typedef int pthread_t;                         /* thread id */
typedef struct { int __count; unsigned __owner; } pthread_mutex_t;   /* sync_t, 8 bytes */
typedef struct { int __count; unsigned __owner; } pthread_cond_t;    /* sync_t, 8 bytes */
/* [V:libc .data] _Salloc_mutex/_malloc_mutex/_key_mutex = {0x80000000, 0xffffffff} */
#define PTHREAD_MUTEX_INITIALIZER { (int)0x80000000, 0xffffffffu }
/* [V:libc pthread_cond_init -> SyncTypeCreate(type -5); libaoi.so.1 static cond {0xfffffffb,0xffffffff}] */
#define PTHREAD_COND_INITIALIZER  { (int)0xfffffffb, 0xffffffffu }
/* pthread_attr_t: 76 bytes [V:prolific puts a local sched_param right after its attr at +76;
   libc: flags @0 (detach bit 0), stacksize @4] */
typedef struct {
    int __flags;
    size_t __stacksize;
    void *__stackaddr;
    void (*__exitfunc)(void *);
    int __policy;
    struct sched_param __param;
    unsigned __guardsize;
    int __spare[3];
} pthread_attr_t;
typedef struct { int __flags; int __spare; } pthread_mutexattr_t;
typedef struct { int __flags; int __spare; } pthread_condattr_t;
typedef int pthread_key_t;
#define PTHREAD_CREATE_JOINABLE 0      /* [V:libc pthread_attr_setdetachstate accepts 0/1, bit0] */
#define PTHREAD_CREATE_DETACHED 1      /* [V:same; prolific uses 1] */
__QBEGIN
int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int pthread_join(pthread_t, void **);
int pthread_detach(pthread_t);
pthread_t pthread_self(void);
void pthread_exit(void *) __attribute__((noreturn));
int pthread_attr_init(pthread_attr_t *);
int pthread_attr_destroy(pthread_attr_t *);
int pthread_attr_setdetachstate(pthread_attr_t *, int);
int pthread_attr_setstacksize(pthread_attr_t *, size_t);
int pthread_mutex_init(pthread_mutex_t *, const pthread_mutexattr_t *);
int pthread_mutex_destroy(pthread_mutex_t *);
int pthread_mutex_lock(pthread_mutex_t *);
int pthread_mutex_trylock(pthread_mutex_t *);
int pthread_mutex_unlock(pthread_mutex_t *);
int pthread_cond_init(pthread_cond_t *, const pthread_condattr_t *);
int pthread_cond_destroy(pthread_cond_t *);
int pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
int pthread_cond_timedwait(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
int pthread_cond_signal(pthread_cond_t *);
int pthread_cond_broadcast(pthread_cond_t *);
__QEND
#endif
