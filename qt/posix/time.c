// SPDX-License-Identifier: GPL-2.0
/*
 * Clocks from the ARM generic timer (Arm ARM D11, "The Generic Timer"):
 * CNTPCT_EL0 counts at CNTFRQ_EL0 Hz from reset. CLOCK_MONOTONIC is that
 * count; CLOCK_REALTIME adds paguro_realtime_base (seconds since the
 * epoch at count 0), 0 until something sets it.
 */
#include <errno.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>

int64_t paguro_realtime_base;

static inline uint64_t counter(void)
{
	uint64_t v;
	__asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(v));
	return v;
}

static inline uint64_t frequency(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
	return v ? v : 24000000; /* 24 MHz on Apple Silicon */
}

static void toTimespec(uint64_t ticks, struct timespec *ts)
{
	uint64_t f = frequency();
	ts->tv_sec = (time_t)(ticks / f);
	ts->tv_nsec = (long)((ticks % f) * 1000000000ull / f);
}

int clock_gettime(clockid_t id, struct timespec *ts)
{
	switch (id) {
	case CLOCK_MONOTONIC:
	case CLOCK_MONOTONIC_RAW:
	case CLOCK_MONOTONIC_COARSE:
	case CLOCK_BOOTTIME:
		toTimespec(counter(), ts);
		return 0;
	case CLOCK_REALTIME:
		toTimespec(counter(), ts);
		ts->tv_sec += (time_t)paguro_realtime_base;
		return 0;
	default:
		errno = EINVAL;
		return -1;
	}
}

int clock_getres(clockid_t id, struct timespec *ts)
{
	if (ts) {
		ts->tv_sec = 0;
		ts->tv_nsec = (long)(1000000000ull / frequency());
		if (!ts->tv_nsec)
			ts->tv_nsec = 1;
	}
	return 0;
}

int gettimeofday(struct timeval *restrict tv, void *restrict tz)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	if (tv) {
		tv->tv_sec = ts.tv_sec;
		tv->tv_usec = ts.tv_nsec / 1000;
	}
	return 0;
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
	uint64_t f = frequency();
	uint64_t end = counter() + (uint64_t)req->tv_sec * f +
		       (uint64_t)req->tv_nsec * f / 1000000000ull;
	while (counter() < end)
		__asm__ volatile("yield");
	if (rem)
		rem->tv_sec = rem->tv_nsec = 0;
	return 0;
}
