/* sandbox.c
 *
 * Limit what the program can do, before it starts parsing images.
 *
 * Copyright (C) 2026 Robson Pereira
 * All Rights Reserved.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of JPEGoptim.
 *
 * JPEGoptim is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * JPEGoptim is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with JPEGoptim. If not, see <https://www.gnu.org/licenses/>.
 */

/* On Linux, a process can give up access to everything it does not need, so that
 * a bug in parsing or decoding an image cannot be used to get at the rest of
 * the system. Access to files is limited with Landlock (Linux 5.13 or later), and
 * sockets and running other programs are blocked with a seccomp filter.
 *
 * This is an additional layer of protection, so anything that the kernel does
 * not support (or allow, for example in some containers) is silently skipped.
 * Compile with -DNO_SANDBOX to leave this out.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE	/* for O_PATH */
#endif
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#include <stdio.h>
#include "jpegoptim.h"

#ifdef HAVE_SANDBOX

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>

/* Kernel headers are not always installed (Alpine Linux for example). */
#ifdef __has_include
#if !__has_include(<linux/seccomp.h>)
#define NO_SECCOMP 1
#endif
#endif
#ifndef NO_SECCOMP
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#endif


#if defined(NO_SECCOMP)
/* only Landlock is used */
#elif defined(__x86_64__) && !defined(__ILP32__)
#define SANDBOX_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__) && !defined(__ILP32__) && !defined(__AARCH64EB__)
#define SANDBOX_ARCH AUDIT_ARCH_AARCH64
#endif

/* The tests use this to find out what is included in the program. */
#ifdef SANDBOX_ARCH
__attribute__((used)) static const char sandbox_features[] = "sandbox: landlock seccomp";
#else
__attribute__((used)) static const char sandbox_features[] = "sandbox: landlock";
#endif

/* These are from linux/landlock.h, that may be older than the running kernel... */
#define LL_CREATE_RULESET_VERSION	(1U << 0)
#define LL_RULE_PATH_BENEATH		1

#define LL_FS_WRITE_FILE		(1ULL << 1)
#define LL_FS_READ_FILE			(1ULL << 2)
#define LL_FS_REMOVE_FILE		(1ULL << 5)
#define LL_FS_MAKE_REG			(1ULL << 8)
#define LL_FS_ALL_V1			((1ULL << 13) - 1)
#define LL_FS_REFER			(1ULL << 13)	/* version 2 */
#define LL_FS_TRUNCATE			(1ULL << 14)	/* version 3 */
#define LL_FS_IOCTL_DEV			(1ULL << 15)	/* version 5 */
#define LL_NET_TCP			3		/* version 4: bind, connect */
#define LL_SCOPED			3		/* version 6: abstract sockets, signals */

struct ll_ruleset_attr {
	uint64_t handled_access_fs;
	uint64_t handled_access_net;
	uint64_t scoped;
};

struct ll_path_beneath_attr {
	uint64_t allowed_access;
	int32_t parent_fd;
} __attribute__((packed));

static uint64_t handled_access_fs = 0;
static int ruleset_fd = -1;


/* Create (empty) ruleset that denies everything Landlock can deny. */
static int create_ruleset(void)
{
	static int initialized = 0;
	struct ll_ruleset_attr attr;
	size_t size;
	int version;

	if (initialized)
		return ruleset_fd;
	initialized = 1;

	version = syscall(SYS_landlock_create_ruleset, NULL, 0, LL_CREATE_RULESET_VERSION);
	if (version < 1)
		return -1;

	memset(&attr, 0, sizeof(attr));
	size = sizeof(attr.handled_access_fs);
	attr.handled_access_fs = LL_FS_ALL_V1;
	if (version >= 2)
		attr.handled_access_fs |= LL_FS_REFER;
	if (version >= 3)
		attr.handled_access_fs |= LL_FS_TRUNCATE;
	if (version >= 4) {
		attr.handled_access_net = LL_NET_TCP;
		size = offsetof(struct ll_ruleset_attr, scoped);
	}
	if (version >= 5)
		attr.handled_access_fs |= LL_FS_IOCTL_DEV;
	if (version >= 6) {
		attr.scoped = LL_SCOPED;
		size = sizeof(attr);
	}
	handled_access_fs = attr.handled_access_fs;
	/* file descriptor returned is always close-on-exec */
	ruleset_fd = syscall(SYS_landlock_create_ruleset, &attr, size, 0);

	return ruleset_fd;
}


/* If a rule cannot be added, the program would not be able to use one of its own
 * files, so in that case continue without Landlock.
 */
static void discard_ruleset(void)
{
	close(ruleset_fd);
	ruleset_fd = -1;
}


/* A file that cannot be opened is ignored here, as that gets reported when the
 * file is actually used. Access to a directory includes everything under it, so
 * type is checked here to not allow a directory when a file is expected.
 */
static void allow_path(const char *path, mode_t type, uint64_t access)
{
	struct ll_path_beneath_attr rule;
	struct stat st;
	int fd;

	if (create_ruleset() < 0)
		return;
	if ((fd = open(path, O_PATH | O_CLOEXEC)) < 0) {
		if (errno == EMFILE || errno == ENFILE || errno == ENOMEM)
			discard_ruleset();
		return;
	}
	if (fstat(fd, &st) != 0 || (st.st_mode & S_IFMT) != type) {
		close(fd);
		return;
	}
	rule.allowed_access = access & handled_access_fs;
	rule.parent_fd = fd;
	/* EBADFD is returned for anonymous files (memfd), which are not restricted anyway. */
	if (syscall(SYS_landlock_add_rule, ruleset_fd, LL_RULE_PATH_BENEATH, &rule, 0) != 0
		&& errno != EBADFD)
		discard_ruleset();
	close(fd);
}


/* Allow reading a file. */
void sandbox_allow_read(const char *path)
{
	allow_path(path, S_IFREG, LL_FS_READ_FILE);
}


/* Allow reading everything under a directory. */
void sandbox_allow_read_dir(const char *dir)
{
	allow_path(dir, S_IFDIR, LL_FS_READ_FILE);
}


/* Allow creating, replacing, and removing files in a directory (and under it). */
void sandbox_allow_write(const char *dir)
{
	allow_path((*dir ? dir : "."), S_IFDIR, LL_FS_READ_FILE | LL_FS_WRITE_FILE | LL_FS_TRUNCATE
		| LL_FS_MAKE_REG | LL_FS_REMOVE_FILE);
}


/* Landlock can deny only some types of sockets (depending on the version), and local
 * sockets could be used to ask some other process to do things. No sockets are
 * needed, so deny creating any. Also io_uring is denied as it can create them too.
 *
 * Other things that Landlock does not cover are running a program from an anonymous
 * file (memfd), truncate() before version 3, and typing a command into the terminal
 * with an ioctl. This is only for the most common architectures.
 */
static void block_syscalls(void)
{
#ifdef SANDBOX_ARCH
	struct sock_filter filter[] = {
		/* 0 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
		/* 1 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SANDBOX_ARCH, 0, 13),
		/* 2 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
		/* 3 */ BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 11, 0),	/* x32 */
		/* 4 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socket, 10, 0),
		/* 5 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socketpair, 9, 0),
		/* 6 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_io_uring_setup, 8, 0),
		/* 7 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_execve, 7, 0),
		/* 8 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_execveat, 6, 0),
		/* 9 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_truncate, 5, 0),
		/* 10 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_ioctl, 0, 3),
		/* 11 */ BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1])),
		/* 12 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, TIOCSTI, 2, 0),
		/* 13 */ BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, TIOCLINUX, 1, 0),
		/* 14 */ BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		/* 15 */ BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
	};
	struct sock_fprog prog = {
		.len = sizeof(filter) / sizeof(filter[0]),
		.filter = filter,
	};

	prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0);
#endif
}


/* Give up everything that has not been allowed. This cannot be undone. */
void sandbox_enter(void)
{
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0) {
		if (create_ruleset() >= 0)
			syscall(SYS_landlock_restrict_self, ruleset_fd, 0);
		block_syscalls();
	}
	if (ruleset_fd >= 0)
		close(ruleset_fd);
	ruleset_fd = -1;
}

#endif /* HAVE_SANDBOX */

/* eof :-) */
