// SPDX-License-Identifier: GPL-2.0
/*
 * POSIX calls with nothing behind them on crab-boot: no processes, no
 * users, no writable file system. They fail the way a restricted Unix
 * would, and Qt already handles those failures.
 */
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>

pid_t getpid(void)
{
	return 1;
}

uid_t getuid(void)
{
	return 0;
}

uid_t geteuid(void)
{
	return 0;
}

gid_t getgid(void)
{
	return 0;
}

gid_t getegid(void)
{
	return 0;
}

#include <string.h>
#include <sys/utsname.h>

int uname(struct utsname *u)
{
	strcpy(u->sysname, "Paguro");
	strcpy(u->nodename, "crab-boot");
	strcpy(u->release, "0");
	strcpy(u->version, "crab-boot");
	strcpy(u->machine, "arm64");
	return 0;
}
