// SPDX-License-Identifier: GPL-2.0
#pragma once

#include "types.h"

/*
 * Two lines for the user while the menu is up (a kernel loading, why it
 * did not start), shown by whichever front end draws the menu: it sets
 * itself as the sink. Without a sink the lines only reach the boot log.
 * `warn` marks the first line as an error.
 */
void menuNotice(bool warn, const char *l1, const char *l2);
void menuSetNoticeSink(void (*sink)(bool warn, const char *l1, const char *l2));
