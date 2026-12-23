#ifndef _QO_SIGNAL_H
#define _QO_SIGNAL_H
#include "_qnx_open.h"
typedef struct { long __bits[2]; } sigset_t;            /* 8 bytes */
union sigval { int sival_int; void *sival_ptr; };
/* siginfo_t: signo@0 code@4 errno@8, union @12 [V:qconn SIGCHLD handler reads si_pid @12].
   Fault part {fltno, fltip, addr} -> si_addr @20 [doc, unverified; only used for a log line]. */
typedef struct {
    int si_signo;
    int si_code;
    int si_errno;
    union {
        int __pad[7];
        struct { pid_t __pid; int __uid; union sigval __value; } __proc;
        struct { int __fltno; void *__fltip; void *__addr; } __fault;
    } __data;
} siginfo_t;
#define si_pid __data.__proc.__pid
#define si_addr __data.__fault.__addr
/* struct sigaction: handler@0, flags@4, mask@8, 16 bytes [V:libc signal()/system(), qconn] */
struct sigaction {
    union { void (*_sa_handler)(int); void (*_sa_sigaction)(int, siginfo_t *, void *); } __sa_un;
    int sa_flags;
    sigset_t sa_mask;
};
#define sa_handler __sa_un._sa_handler
#define sa_sigaction __sa_un._sa_sigaction
#define SA_NOCLDSTOP 0x0001      /* [doc] */
#define SA_SIGINFO 0x0002        /* [V:qconn SIGCHLD handler with flags 2 reads siginfo] */
#define SIG_ERR ((void (*)(int))-1)
#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)   /* [V:libc system() installs handler 1] */
#define SIGHUP 1
#define SIGINT 2                 /* [V:prolific/system()] */
#define SIGQUIT 3                /* [V:system()] */
#define SIGILL 4
#define SIGTRAP 5
#define SIGABRT 6
#define SIGFPE 8
#define SIGKILL 9
#define SIGBUS 10                /* [doc] QNX SysV numbering */
#define SIGSEGV 11               /* [doc] */
#define SIGSYS 12
#define SIGPIPE 13               /* [doc] */
#define SIGALRM 14
#define SIGTERM 15               /* [V:prolific SIGTERM handler 15] */
#define SIGUSR1 16
#define SIGUSR2 17
#define SIGCHLD 18               /* [V:qconn] */
__QBEGIN
void (*signal(int, void (*)(int)))(int);
int sigaction(int, const struct sigaction *, struct sigaction *);
int sigemptyset(sigset_t *);
int sigfillset(sigset_t *);
int sigaddset(sigset_t *, int);
int kill(pid_t, int);
int raise(int);
__QEND
#endif
