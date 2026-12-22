// SPDX-License-Identifier: GPL-2.0
/* Single-thread pthreads, see include/pthread.h. */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
	return EAGAIN;
}

int pthread_join(pthread_t t, void **ret)
{
	return ESRCH;
}

int pthread_detach(pthread_t t)
{
	return ESRCH;
}

pthread_t pthread_self(void)
{
	return 1;
}

int pthread_equal(pthread_t a, pthread_t b)
{
	return a == b;
}

void pthread_exit(void *ret)
{
	for (;;)
		__asm__ volatile("wfe");
}

/* crab-boot: lowest address and size of the boot CPU's stack. */
__attribute__((weak)) void paguro_stack_bounds(void **lo, size_t *size)
{
	*lo = 0;
	*size = 0;
}

int pthread_attr_init(pthread_attr_t *a)
{
	a->stackaddr = 0;
	a->stacksize = 0;
	return 0;
}

int pthread_attr_getstack(const pthread_attr_t *a, void **addr, size_t *size)
{
	*addr = a->stackaddr;
	*size = a->stacksize;
	return 0;
}

int pthread_getattr_np(pthread_t t, pthread_attr_t *a)
{
	if (t != pthread_self())
		return ESRCH;
	paguro_stack_bounds(&a->stackaddr, &a->stacksize);
	return a->stacksize ? 0 : ENOSYS;
}
int pthread_attr_destroy(pthread_attr_t *a) { return 0; }
int pthread_attr_setdetachstate(pthread_attr_t *a, int s) { return 0; }
int pthread_attr_setstacksize(pthread_attr_t *a, size_t s) { return 0; }

int pthread_mutexattr_init(pthread_mutexattr_t *a)
{
	a->type = PTHREAD_MUTEX_DEFAULT;
	return 0;
}

int pthread_mutexattr_destroy(pthread_mutexattr_t *a) { return 0; }

int pthread_mutexattr_settype(pthread_mutexattr_t *a, int type)
{
	a->type = type;
	return 0;
}

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a)
{
	m->type = a ? a->type : PTHREAD_MUTEX_DEFAULT;
	m->count = 0;
	return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *m) { return 0; }

int pthread_mutex_trylock(pthread_mutex_t *m)
{
	if (m->count && m->type != PTHREAD_MUTEX_RECURSIVE)
		return EBUSY;
	m->count++;
	return 0;
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
	/* The only thread already holds it: it would wait forever. */
	return pthread_mutex_trylock(m) ? EDEADLK : 0;
}

int pthread_mutex_unlock(pthread_mutex_t *m)
{
	if (!m->count)
		return EPERM;
	m->count--;
	return 0;
}

int pthread_condattr_init(pthread_condattr_t *a) { return 0; }
int pthread_condattr_destroy(pthread_condattr_t *a) { return 0; }
int pthread_condattr_setclock(pthread_condattr_t *a, clockid_t c) { return 0; }
int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) { return 0; }
int pthread_cond_destroy(pthread_cond_t *c) { return 0; }
int pthread_cond_signal(pthread_cond_t *c) { return 0; }
int pthread_cond_broadcast(pthread_cond_t *c) { return 0; }

/* Nobody else can signal: a spurious wakeup, which callers must handle. */
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
	return 0;
}

/* The deadline is CLOCK_REALTIME unless setclock said otherwise; both
 * clocks advance at the same rate here (posix/time.c). */
int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *at)
{
	struct timespec now;
	for (;;) {
		clock_gettime(CLOCK_REALTIME, &now);
		if (now.tv_sec > at->tv_sec ||
		    (now.tv_sec == at->tv_sec && now.tv_nsec >= at->tv_nsec))
			return ETIMEDOUT;
		__asm__ volatile("yield");
	}
}

int pthread_rwlock_init(pthread_rwlock_t *l, const pthread_rwlockattr_t *a)
{
	l->readers = l->writer = 0;
	return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t *l) { return 0; }

int pthread_rwlock_rdlock(pthread_rwlock_t *l)
{
	if (l->writer)
		return EDEADLK;
	l->readers++;
	return 0;
}

int pthread_rwlock_wrlock(pthread_rwlock_t *l)
{
	if (l->writer || l->readers)
		return EDEADLK;
	l->writer = 1;
	return 0;
}

int pthread_rwlock_unlock(pthread_rwlock_t *l)
{
	if (l->writer)
		l->writer = 0;
	else if (l->readers)
		l->readers--;
	else
		return EPERM;
	return 0;
}

int pthread_once(pthread_once_t *once, void (*fn)(void))
{
	if (!*once) {
		*once = 1;
		fn();
	}
	return 0;
}

static const void *keyValue[PTHREAD_KEYS_MAX];
static uint8_t keyUsed[PTHREAD_KEYS_MAX];

int pthread_key_create(pthread_key_t *key, void (*dtor)(void *))
{
	for (unsigned i = 0; i < PTHREAD_KEYS_MAX; i++) {
		if (!keyUsed[i]) {
			keyUsed[i] = 1;
			keyValue[i] = 0;
			*key = i;
			return 0;
		}
	}
	return EAGAIN;
}

int pthread_key_delete(pthread_key_t key)
{
	if (key >= PTHREAD_KEYS_MAX || !keyUsed[key])
		return EINVAL;
	keyUsed[key] = 0;
	return 0;
}

void *pthread_getspecific(pthread_key_t key)
{
	return key < PTHREAD_KEYS_MAX ? (void *)keyValue[key] : 0;
}

int pthread_setspecific(pthread_key_t key, const void *v)
{
	if (key >= PTHREAD_KEYS_MAX || !keyUsed[key])
		return EINVAL;
	keyValue[key] = v;
	return 0;
}

int sched_yield(void)
{
	return 0;
}
