/* sandbox_test.c
 *
 * Check that the sandbox blocks what it should, and nothing that is needed.
 *
 * Copyright (C) 2026 Robson Pereira
 * All Rights Reserved.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of JPEGoptim.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include "jpegoptim.h"

#ifdef HAVE_SANDBOX

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>

static int failures = 0;

static void allowed(const char *what, int res)
{
	if (res < 0) {
		printf("FAILED: cannot %s: %s\n", what, strerror(errno));
		failures++;
	}
}

static void denied(const char *what, int res)
{
	if (res >= 0) {
		printf("FAILED: can %s\n", what);
		failures++;
	} else if (errno != EACCES && errno != EPERM) {
		printf("FAILED: unexpected error from %s: %s\n", what, strerror(errno));
		failures++;
	}
}

/* Arguments are an input file, a directory for output, and a file that is not used. */
int main(int argc, char **argv)
{
	const char *preload = getenv("LD_PRELOAD");
	int landlock, seccomp, close_range, fd, other_fd, kept_fd, dup_fd, pair[2];
	/* replaces this program, if running it is not denied */
	char *args[] = { "/bin/sh", "-c", "echo 'FAILED: can run a program'; exit 1", NULL };
	char name[4096], name2[4096];

	if (argc != 4)
		return 2;

	/* installing a missing filter fails with EFAULT, if filters are supported */
	landlock = (syscall(SYS_landlock_create_ruleset, NULL, 0, 1) >= 1);
	seccomp = (prctl(PR_SET_SECCOMP, 2, NULL, 0, 0) != 0 && errno == EFAULT);
#if !(defined(__x86_64__) || defined(__aarch64__)) || defined(__ILP32__) || defined(__AARCH64EB__)
	seccomp = 0;
#elif defined(__has_include)
#if !__has_include(<linux/seccomp.h>)
	seccomp = 0;	/* filter was not included in the program either */
#endif
#endif
	/* closes nothing, as there are no descriptors in this range */
	close_range = ((!preload || !*preload) && syscall(SYS_close_range, ~0U, ~0U, 0) == 0);
	printf("landlock: %d, seccomp: %d, close_range: %d\n", landlock, seccomp, close_range);

	snprintf(name, sizeof(name), "%s/new", argv[2]);
	snprintf(name2, sizeof(name2), "%s/renamed", argv[2]);
	sandbox_allow_read(argv[1]);
	sandbox_allow_write(argv[2]);
	other_fd = open(argv[3], O_WRONLY | O_APPEND);
	kept_fd = open(argv[1], O_RDONLY);
	dup_fd = dup(other_fd);
	if (other_fd < 0 || kept_fd < 0 || dup_fd < 0)
		return 2;
	sandbox_enter(kept_fd);

	if (close_range && (fcntl(other_fd, F_GETFD) != -1 || fcntl(dup_fd, F_GETFD) != -1)) {
		printf("FAILED: other file is still open\n");
		failures++;
	}

	allowed("use descriptor that is kept", lseek(kept_fd, 0, SEEK_CUR));
	allowed("read input", open(argv[1], O_RDONLY));
	if (access("/proc/cpuinfo", F_OK) == 0)
		allowed("read /proc/cpuinfo", open("/proc/cpuinfo", O_RDONLY));
	allowed("create output", fd = open(name, O_RDWR | O_CREAT | O_TRUNC, 0600));
	allowed("write output", write(fd, "x", 1));
	allowed("change mode of output", fchmod(fd, 0644));
	allowed("change owner of output", fchown(fd, -1, getegid()));
	allowed("change time of output", futimens(fd, NULL));
	allowed("truncate output", open(name, O_WRONLY | O_TRUNC));
	allowed("rename output", rename(name, name2));
	allowed("remove output", unlink(name2));

	if (landlock) {
		denied("read other file", open(argv[3], O_RDONLY));
		denied("write to other file", open(argv[3], O_WRONLY));
		denied("write to input", open(argv[1], O_WRONLY));
		denied("remove input", unlink(argv[1]));
		denied("list files", open("/", O_RDONLY | O_DIRECTORY));
	}
	if (seccomp) {
		denied("create a socket", socket(AF_UNIX, SOCK_STREAM, 0));
		denied("create a pair of sockets", socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
		denied("truncate input", truncate(argv[1], 0));
		denied("truncate input by opening it", open(argv[1], O_RDONLY | O_TRUNC));
		denied("truncate input with access mode 3", open(argv[1], 3 | O_TRUNC));
#ifdef SYS_open
		denied("truncate input with open()", syscall(SYS_open, argv[1], O_RDONLY | O_TRUNC));
#endif
		denied("open other file with access mode 3", open(argv[3], 3));
		denied("use openat2()", syscall(437, AT_FDCWD, argv[1], NULL, 0));
		denied("change mode of other file", chmod(argv[3], 0777));
		denied("change mode with fchmodat()", fchmodat(AT_FDCWD, argv[3], 0777, 0));
		denied("change owner of other file", chown(argv[3], -1, getegid()));
		denied("change owner with fchownat()", fchownat(AT_FDCWD, argv[3], -1, getegid(), 0));
		denied("change time of other file", utimensat(AT_FDCWD, argv[3], NULL, 0));
		denied("set attribute of other file", syscall(SYS_setxattr, argv[3], "user.x", "x", 1, 0));
		denied("remove attribute of other file", syscall(SYS_removexattr, argv[3], "user.x"));
		denied("type into the terminal", ioctl(0, TIOCSTI, "x"));
		/* these fail with some other error, if only Landlock is used */
		denied("use execve()", syscall(SYS_execve, NULL, NULL, NULL));
		denied("use execveat()", syscall(SYS_execveat, -1, "", NULL, NULL, AT_EMPTY_PATH));
		fflush(stdout);
		denied("run a program", execv(args[0], args));
	}

	return (failures ? 1 : 0);
}

#else

int main(void)
{
	printf("sandbox is not supported\n");
	return 0;
}

#endif

/* eof :-) */
