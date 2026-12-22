// SPDX-License-Identifier: GPL-2.0
/*
 * stdin, stdout and stderr for picolibc's stdio, and process exit.
 * Output goes to paguro_console_write(), which crab-boot provides (its
 * text console or the serial port); without it output is dropped. There
 * is no input stream: keys reach Qt through the platform plugin.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

__attribute__((weak)) void paguro_console_write(const char *s, size_t n)
{
}

__attribute__((weak, noreturn)) void paguro_exit(int status)
{
	for (;;)
		__asm__ volatile("wfe");
}

static int consolePut(char c, FILE *f)
{
	paguro_console_write(&c, 1);
	return (unsigned char)c;
}

static int consoleGet(FILE *f)
{
	return EOF;
}

static FILE console = FDEV_SETUP_STREAM(consolePut, consoleGet, NULL, _FDEV_SETUP_RW);

FILE *const stdin = &console;
FILE *const stdout = &console;
FILE *const stderr = &console;

void _exit(int status)
{
	paguro_exit(status);
}
