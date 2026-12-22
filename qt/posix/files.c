// SPDX-License-Identifier: GPL-2.0
/*
 * File, descriptor and memory-mapping calls. crab-boot has no file system
 * for Qt: its files come from the resource system (qrc), which never
 * reaches these. Paths do not exist (ENOENT), nothing can be written
 * (EROFS), and descriptors 0-2 are the console. Anonymous mappings are
 * heap blocks.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

void paguro_console_write(const char *s, size_t n);

static int isConsole(int fd)
{
	return fd >= 0 && fd <= 2;
}

static int noEntry(void)
{
	errno = ENOENT;
	return -1;
}

static int readOnly(void)
{
	errno = EROFS;
	return -1;
}

static int badFd(void)
{
	errno = EBADF;
	return -1;
}

/* -- paths ---------------------------------------------------------- */

int open(const char *path, int flags, ...) { return noEntry(); }
int openat(int dirfd, const char *path, int flags, ...) { return noEntry(); }
int access(const char *path, int mode) { return noEntry(); }
int stat(const char *restrict path, struct stat *restrict st) { return noEntry(); }
int lstat(const char *restrict path, struct stat *restrict st) { return noEntry(); }
int statvfs(const char *restrict path, struct statvfs *restrict buf) { return noEntry(); }

ssize_t readlink(const char *restrict path, char *restrict buf, size_t len)
{
	return noEntry();
}

char *realpath(const char *restrict path, char *restrict resolved)
{
	errno = ENOENT;
	return NULL;
}

int chdir(const char *path) { return noEntry(); }

char *getcwd(char *buf, size_t size)
{
	if (!buf || size < 2) {
		errno = buf ? ERANGE : EINVAL;
		return NULL;
	}
	strcpy(buf, "/");
	return buf;
}

int mkdir(const char *path, mode_t mode) { return readOnly(); }
int mkdirat(int dirfd, const char *path, mode_t mode) { return readOnly(); }
int rmdir(const char *path) { return readOnly(); }
int unlink(const char *path) { return readOnly(); }
int unlinkat(int dirfd, const char *path, int flags) { return readOnly(); }
int rename(const char *from, const char *to) { return readOnly(); }
int renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath) { return readOnly(); }
int link(const char *from, const char *to) { return readOnly(); }
int linkat(int fd1, const char *p1, int fd2, const char *p2, int flags) { return readOnly(); }
int symlink(const char *target, const char *path) { return readOnly(); }
int chmod(const char *path, mode_t mode) { return readOnly(); }
int truncate(const char *path, off_t length) { return readOnly(); }

DIR *opendir(const char *path)
{
	errno = ENOENT;
	return NULL;
}

struct dirent *readdir(DIR *dir)
{
	return NULL;
}

int closedir(DIR *dir)
{
	return 0;
}

/* -- descriptors ---------------------------------------------------- */

/*
 * Besides the console (0-2) the only descriptors are in-memory pipes,
 * which Qt's event dispatcher uses to wake itself up. One thread: a read
 * from an empty pipe returns EAGAIN instead of blocking.
 */
#define firstPipeFd 3
#define maxPipeFds 16
#define pipeBytes 256

struct pipeBuf {
	unsigned char data[pipeBytes];
	unsigned head, len;
	int ends; /* open descriptors: 0, 1 or 2 */
};

struct fdEntry {
	struct pipeBuf *pipe; /* NULL: closed */
	int writer;
};

static struct pipeBuf pipes[maxPipeFds / 2];
static struct fdEntry fdTable[maxPipeFds];

static struct fdEntry *fdPipe(int fd)
{
	if (fd < firstPipeFd || fd >= firstPipeFd + maxPipeFds)
		return NULL;
	struct fdEntry *e = &fdTable[fd - firstPipeFd];
	return e->pipe ? e : NULL;
}

int pipe(int fds[2])
{
	struct pipeBuf *p = NULL;
	for (unsigned i = 0; i < maxPipeFds / 2 && !p; i++)
		if (!pipes[i].ends)
			p = &pipes[i];
	int got = 0;
	for (int i = 0; i < maxPipeFds && got < 2 && p; i++) {
		if (!fdTable[i].pipe) {
			fds[got] = firstPipeFd + i;
			fdTable[i].writer = got;
			got++;
		}
	}
	if (!p || got < 2) {
		errno = EMFILE;
		return -1;
	}
	p->head = p->len = 0;
	p->ends = 2;
	fdTable[fds[0] - firstPipeFd].pipe = p;
	fdTable[fds[1] - firstPipeFd].pipe = p;
	return 0;
}

int pipe2(int fds[2], int flags)
{
	return pipe(fds);
}

ssize_t read(int fd, void *buf, size_t n)
{
	if (isConsole(fd))
		return 0;
	struct fdEntry *e = fdPipe(fd);
	if (!e || e->writer)
		return badFd();
	struct pipeBuf *p = e->pipe;
	if (!p->len) {
		if (p->ends < 2)
			return 0; /* writer closed: end of file */
		errno = EAGAIN;
		return -1;
	}
	size_t got = 0;
	unsigned char *out = buf;
	while (got < n && p->len) {
		out[got++] = p->data[p->head];
		p->head = (p->head + 1) % pipeBytes;
		p->len--;
	}
	return (ssize_t)got;
}

ssize_t write(int fd, const void *buf, size_t n)
{
	if (isConsole(fd)) {
		paguro_console_write(buf, n);
		return (ssize_t)n;
	}
	struct fdEntry *e = fdPipe(fd);
	if (!e || !e->writer)
		return badFd();
	struct pipeBuf *p = e->pipe;
	if (p->len == pipeBytes) {
		errno = EAGAIN;
		return -1;
	}
	size_t put = 0;
	const unsigned char *in = buf;
	while (put < n && p->len < pipeBytes) {
		p->data[(p->head + p->len) % pipeBytes] = in[put++];
		p->len++;
	}
	return (ssize_t)put;
}

int close(int fd)
{
	if (isConsole(fd))
		return 0;
	struct fdEntry *e = fdPipe(fd);
	if (!e)
		return badFd();
	e->pipe->ends--;
	e->pipe = NULL;
	return 0;
}

off_t lseek(int fd, off_t offset, int whence)
{
	if (!isConsole(fd) && !fdPipe(fd))
		return badFd();
	errno = ESPIPE;
	return -1;
}

int fstat(int fd, struct stat *st)
{
	if (!isConsole(fd) && !fdPipe(fd))
		return badFd();
	memset(st, 0, sizeof(*st));
	st->st_mode = isConsole(fd) ? (S_IFCHR | 0600) : (S_IFIFO | 0600);
	return 0;
}

int isatty(int fd)
{
	if (isConsole(fd))
		return 1;
	errno = fdPipe(fd) ? ENOTTY : EBADF;
	return 0;
}

int fcntl(int fd, int cmd, ...)
{
	/* Flags (O_NONBLOCK, FD_CLOEXEC) change nothing here. */
	return (isConsole(fd) || fdPipe(fd)) ? 0 : badFd();
}

int flock(int fd, int op) { return badFd(); }
int fsync(int fd) { return isConsole(fd) ? 0 : badFd(); }
int fchmod(int fd, mode_t mode) { return badFd(); }
int ftruncate(int fd, off_t length) { return badFd(); }

/*
 * Called while poll() waits; returns nonzero to end the wait early. The
 * platform plugin uses it to poll crab-boot's input devices, which have
 * no descriptors.
 */
__attribute__((weak)) int paguro_poll_idle(void)
{
	return 0;
}

static short pollReady(const struct pollfd *f)
{
	if (isConsole(f->fd))
		return f->events & POLLOUT;
	struct fdEntry *e = fdPipe(f->fd);
	if (!e)
		return POLLNVAL;
	struct pipeBuf *p = e->pipe;
	if (e->writer)
		return (f->events & POLLOUT) && p->len < pipeBytes ? POLLOUT : 0;
	if (p->len)
		return f->events & (POLLIN | POLLRDNORM);
	return p->ends < 2 ? POLLHUP : 0;
}

static uint64_t nowMs(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

int poll(struct pollfd *fds, nfds_t n, int timeout)
{
	uint64_t end = timeout > 0 ? nowMs() + (uint64_t)timeout : 0;
	for (;;) {
		int ready = 0;
		for (nfds_t i = 0; i < n; i++) {
			fds[i].revents = fds[i].fd < 0 ? 0 : pollReady(&fds[i]);
			if (fds[i].revents)
				ready++;
		}
		if (ready)
			return ready;
		/* Input is polled on every pass of the event loop, even one
		 * that does not wait (animations keep the timeout at 0). */
		if (paguro_poll_idle() || timeout == 0)
			return 0;
		if (timeout > 0 && nowMs() >= end)
			return 0;
		__asm__ volatile("yield");
	}
}

/* -- memory mappings ------------------------------------------------ */

/*
 * Only anonymous mappings exist: zeroed, page-aligned heap blocks. The JS
 * engine reserves its regions this way. munmap must name a whole
 * mapping; a part of one is left in place (and stays allocated).
 */
#define pageSize 16384u

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset)
{
	if (!(flags & MAP_ANONYMOUS) || (flags & MAP_FIXED) || !len) {
		errno = (flags & MAP_ANONYMOUS) ? EINVAL : ENODEV;
		return MAP_FAILED;
	}
	void *p = NULL;
	size_t size = (len + pageSize - 1) & ~(size_t)(pageSize - 1);
	if (posix_memalign(&p, pageSize, size)) {
		errno = ENOMEM;
		return MAP_FAILED;
	}
	memset(p, 0, size);
	return p;
}

int munmap(void *addr, size_t len)
{
	/* A whole mapping starts page aligned at a block posix_memalign
	 * returned; anything else is a partial unmap, ignored. */
	(void)len;
	return 0;
}

int mprotect(void *addr, size_t len, int prot)
{
	return 0;
}

/* -- signals and miscellany ----------------------------------------- */

int sigaction(int sig, const struct sigaction *restrict act, struct sigaction *restrict old)
{
	if (old)
		memset(old, 0, sizeof(*old));
	return 0;
}

size_t confstr(int name, char *buf, size_t len)
{
	errno = EINVAL;
	return 0;
}

int gethostname(char *name, size_t len)
{
	strncpy(name, "crab-boot", len);
	if (len)
		name[len - 1] = '\0';
	return 0;
}

/*
 * Destructors of thread_local objects: the only thread never exits, so
 * there is nothing to run them for.
 */
int __cxa_thread_atexit(void (*dtor)(void *), void *obj, void *dso)
{
	return 0;
}
