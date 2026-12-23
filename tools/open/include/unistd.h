#ifndef _QO_UNISTD_H
#define _QO_UNISTD_H
#include "_qnx_open.h"
#define _POSIX_VERSION 200112L   /* [doc] QNX 6.3 */
#define SEEK_SET 0               /* [std] */
#define SEEK_CUR 1
#define SEEK_END 2
#define F_OK 0                   /* [std] */
#define X_OK 1
#define W_OK 2
#define R_OK 4
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
__QBEGIN
ssize_t read(int, void *, size_t);
ssize_t write(int, const void *, size_t);
int close(int);
off_t lseek(int, off_t, int);
int unlink(const char *);
int rmdir(const char *);
int access(const char *, int);
unsigned int sleep(unsigned int);
int usleep(unsigned int);        /* QNX 6.3: useconds_t is _Uint32t */
pid_t getpid(void);
pid_t getppid(void);
uid_t getuid(void);
uid_t geteuid(void);
int fsync(int);
void sync(void);
ssize_t readlink(const char *, char *, size_t);
int ftruncate(int, off_t);
void _exit(int) __attribute__((noreturn));
int dup(int);
int dup2(int, int);
int pipe(int *);
int chdir(const char *);
char *getcwd(char *, size_t);
int isatty(int);
long sysconf(int);
__QEND
#endif
