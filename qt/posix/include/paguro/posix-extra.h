// SPDX-License-Identifier: GPL-2.0
/*
 * Declarations picolibc lacks but Qt's Unix code uses unconditionally,
 * implemented by libpaguro-posix. Included in every translation unit by
 * qt/toolchain-paguro.cmake (-include), so picolibc's own headers stay
 * untouched.
 */
#ifndef _PAGURO_POSIX_EXTRA_H
#define _PAGURO_POSIX_EXTRA_H

/*
 * picolibc's <poll.h> uses __size_t without including its definition, and
 * declares poll() without C linkage: include it here, fixed up, so later
 * includes find it done.
 */
#include <sys/_types.h>
#ifdef __cplusplus
extern "C" {
#include <poll.h>
}
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* <stdio.h> (POSIX.1-2008) */
int renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath);

#ifdef __cplusplus
}
#endif

#endif
