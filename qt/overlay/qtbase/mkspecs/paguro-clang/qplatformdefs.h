// Copyright (C) 2026 The Paguro project
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

// Paguro: crab-boot's bare-metal environment, picolibc plus the POSIX-lite
// layer in qt/posix. Modeled on the RTEMS mkspec.

#ifndef Q_PAGURO_PLATFORMDEFS_H
#define Q_PAGURO_PLATFORMDEFS_H

#include "qglobal.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>

#include <errno.h>

// No sockets.
#define QT_NO_SOCKET_H
#include "../common/posix/qplatformdefs.h"

#undef QT_OPEN_LARGEFILE
#define QT_OPEN_LARGEFILE 0

#endif // Q_PAGURO_PLATFORMDEFS_H
