/* sys/neutrino.h - intentionally minimal.
 * ClockCycles(): on QNX/SH it is an INLINE in the QNX headers (libc.so.2 exports no ClockCycles and no
 * car binary references it by name). The inline's trap could not be identified from the car binaries,
 * so it is NOT provided here. cic_entropy.h falls back to clock_gettime(CLOCK_MONOTONIC) when
 * CIC_NO_CLOCKCYCLES is defined (the open build defines it). See NOTES_A.md. */
#ifndef _QO_SYS_NEUTRINO_H
#define _QO_SYS_NEUTRINO_H
#include "../_qnx_open.h"
#endif
