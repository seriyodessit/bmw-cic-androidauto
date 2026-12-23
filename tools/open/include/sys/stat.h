#ifndef _QO_SYS_STAT_H
#define _QO_SYS_STAT_H
#include "../_qnx_open.h"
/* struct stat, 32-bit off_t variant: 72 bytes; st_ino@0 st_ino_hi@4 st_size@8 st_size_hi@12,
   blocks_hi@68 [V:libc fstat reply size 72, __stat_check offsets 4/8/12/68]. Middle fields [doc]. */
struct stat {
    ino_t st_ino; ino_t st_ino_hi;
    off_t st_size; off_t st_size_hi;
    dev_t st_dev; dev_t st_rdev;
    uid_t st_uid; gid_t st_gid;
    time_t st_mtime, st_atime, st_ctime;
    mode_t st_mode;
    nlink_t st_nlink;
    blksize_t st_blocksize;
    long st_nblocks;
    blksize_t st_blksize;
    long st_blocks; long st_blocks_hi;
};
#define S_IFMT 0xF000
#define S_IFREG 0x8000
#define S_IFDIR 0x4000
#define S_IFLNK 0xA000
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
__QBEGIN
int stat(const char *, struct stat *);
int fstat(int, struct stat *);
int lstat(const char *, struct stat *);
int mkdir(const char *, mode_t);
int chmod(const char *, mode_t);
mode_t umask(mode_t);
__QEND
#endif
