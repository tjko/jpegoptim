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
 * Compile with -DNO_SANDBOX to leave this out. It is also left out on Android.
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
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>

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
static int keep_all_fds = 0;


/* A filter that is already installed (by systemd for example) can kill the process for
 * using a system call it does not know, so try the new ones first in a child process.
 */
static int new_syscalls_kill(void)
{
	static int result = -1;
	void (*old_handler)(int);
	int status = 0;
	pid_t pid, res;

	if (result >= 0)
		return result;
	result = 0;
	if (prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 0)
		return result;

	/* waiting fails, if this signal was ignored when program was started */
	old_handler = signal(SIGCHLD, SIG_DFL);
	if ((pid = fork()) == 0) {
		syscall(SYS_landlock_create_ruleset, NULL, 0, LL_CREATE_RULESET_VERSION);
		syscall(SYS_close_range, ~0U, ~0U, 0);
		_exit(0);
	}
	do {
		res = (pid > 0 ? waitpid(pid, &status, 0) : -1);
	} while (res < 0 && pid > 0 && errno == EINTR);
	signal(SIGCHLD, old_handler);
	if (res < 0 || !WIFEXITED(status))
		result = 1;

	return result;
}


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

	if (new_syscalls_kill())
		return -1;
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

	/* A name can refer to an open directory (/dev/fd/3/file.jpg for example). */
	if (!strncmp(path, "/dev/fd/", 8) || !strncmp(path, "/proc/", 6))
		keep_all_fds = 1;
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


/* Do not close other open files, for when the names of files are not known beforehand. */
void sandbox_keep_open_files(void)
{
	keep_all_fds = 1;
}


/* Allow reading a file. */
void sandbox_allow_read(const char *path)
{
	allow_path(path, S_IFREG, LL_FS_READ_FILE);
}


/* Allow reading everything under a directory. */
void sandbox_allow_read_dir(const char *dir)
{
	allow_path((*dir ? dir : "."), S_IFDIR, LL_FS_READ_FILE);
}


/* Allow creating, replacing, and removing files in a directory (and under it). */
void sandbox_allow_write(const char *dir)
{
	allow_path((*dir ? dir : "."), S_IFDIR, LL_FS_READ_FILE | LL_FS_WRITE_FILE | LL_FS_TRUNCATE
		| LL_FS_MAKE_REG | LL_FS_REMOVE_FILE);
}


#ifdef SANDBOX_ARCH
/* These may be missing from old kernel headers, numbers are the same on all architectures. */
#define NR_OPENAT2			437
#define NR_FCHMODAT2			452
#define NR_SETXATTRAT			463
#define NR_REMOVEXATTRAT		466
#define NR_FILE_SETATTR			469

#define SYSCALL_ARG(n)			offsetof(struct seccomp_data, args[n])
#define LOAD(offset)			BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offset)
#define JUMP_IF_EQUAL(value, yes, no)	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, value, yes, no)
#define ALLOW				BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
#define DENY				BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES)
#define DENY_SYSCALL(nr)		JUMP_IF_EQUAL(nr, 0, 1), DENY

/* Deny truncating a file that is not opened for writing. Also deny access mode 3, that
 * needs no access from Landlock, but gives a descriptor for changing attributes.
 */
#define DENY_OPEN(nr, flags_arg) \
	JUMP_IF_EQUAL(nr, 0, 7), \
	LOAD(SYSCALL_ARG(flags_arg)), \
	BPF_STMT(BPF_ALU | BPF_AND | BPF_K, O_TRUNC | 3), \
	JUMP_IF_EQUAL(O_TRUNC | O_RDONLY, 2, 0), \
	JUMP_IF_EQUAL(O_TRUNC | 3, 1, 0), \
	JUMP_IF_EQUAL(3, 0, 1), \
	DENY, \
	ALLOW
#endif


/* Landlock can deny only some types of sockets (depending on the version), and local
 * sockets could be used to ask some other process to do things. No sockets are
 * needed, so deny creating any. Also io_uring is denied as it can create them too.
 *
 * Other things that Landlock does not cover are running a program from an anonymous
 * file (memfd), truncating a file before version 3, changing permissions and other
 * attributes of any file by its name, and typing a command into the terminal with an
 * ioctl. This is only for the most common architectures.
 */
static void block_syscalls(void)
{
#ifdef SANDBOX_ARCH
	struct sock_filter filter[] = {
		LOAD(offsetof(struct seccomp_data, arch)),
		JUMP_IF_EQUAL(SANDBOX_ARCH, 1, 0),
		DENY,
		LOAD(offsetof(struct seccomp_data, nr)),
		BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),	/* x32 */
		DENY,

		DENY_SYSCALL(SYS_socket),
		DENY_SYSCALL(SYS_socketpair),
		DENY_SYSCALL(SYS_io_uring_setup),
		DENY_SYSCALL(SYS_execve),
		DENY_SYSCALL(SYS_execveat),

		DENY_SYSCALL(SYS_truncate),
		DENY_SYSCALL(SYS_open_by_handle_at),
		DENY_SYSCALL(NR_OPENAT2),	/* flags cannot be checked, as they are in memory */
#ifdef SYS_open
		DENY_OPEN(SYS_open, 1),
#endif
		DENY_OPEN(SYS_openat, 2),

		/* changing attributes of an open file (fchmod() for example) is still allowed */
#ifdef SYS_chmod
		DENY_SYSCALL(SYS_chmod),
		DENY_SYSCALL(SYS_chown),
		DENY_SYSCALL(SYS_lchown),
		DENY_SYSCALL(SYS_utime),
		DENY_SYSCALL(SYS_utimes),
		DENY_SYSCALL(SYS_futimesat),
#endif
		DENY_SYSCALL(SYS_fchmodat),
		DENY_SYSCALL(NR_FCHMODAT2),
		DENY_SYSCALL(SYS_fchownat),
		DENY_SYSCALL(SYS_setxattr),
		DENY_SYSCALL(SYS_lsetxattr),
		DENY_SYSCALL(NR_SETXATTRAT),
		DENY_SYSCALL(SYS_removexattr),
		DENY_SYSCALL(SYS_lremovexattr),
		DENY_SYSCALL(NR_REMOVEXATTRAT),
		DENY_SYSCALL(NR_FILE_SETATTR),
		/* futimens() uses this without a name */
		JUMP_IF_EQUAL(SYS_utimensat, 0, 6),
		LOAD(SYSCALL_ARG(1)),
		JUMP_IF_EQUAL(0, 0, 2),
		LOAD(SYSCALL_ARG(1) + 4),
		JUMP_IF_EQUAL(0, 1, 0),
		DENY,
		ALLOW,

		JUMP_IF_EQUAL(SYS_ioctl, 0, 4),
		LOAD(SYSCALL_ARG(1)),
		JUMP_IF_EQUAL(TIOCSTI, 1, 0),
		JUMP_IF_EQUAL(TIOCLINUX, 0, 1),
		DENY,
		ALLOW,
	};
	struct sock_fprog prog = {
		.len = sizeof(filter) / sizeof(filter[0]),
		.filter = filter,
	};

	prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0);
#endif
}


/* The sandbox does not limit using files that are already open, so close any that were
 * left open by the program that started this one.
 */
static void close_descriptors(int keep_fd)
{
	const char *preload = getenv("LD_PRELOAD");
	unsigned int first = STDERR_FILENO + 1;

	/* a preloaded library can have its own (fakeroot-tcp for example) */
	if (keep_all_fds || new_syscalls_kill() || (preload && *preload))
		return;
	if (keep_fd >= (int)first) {
		if (keep_fd > (int)first)
			syscall(SYS_close_range, first, keep_fd - 1, 0);
		first = keep_fd + 1;
	}
	syscall(SYS_close_range, first, ~0U, 0);
}


/* On some processors libjpeg reads this to find out if it can use SIMD instructions.
 * It works without too, so errors are ignored.
 */
static void allow_cpuinfo(void)
{
	struct ll_path_beneath_attr rule;

	if (create_ruleset() < 0)
		return;
	if ((rule.parent_fd = open("/proc/cpuinfo", O_PATH | O_CLOEXEC)) < 0)
		return;
	rule.allowed_access = LL_FS_READ_FILE;
	syscall(SYS_landlock_add_rule, ruleset_fd, LL_RULE_PATH_BENEATH, &rule, 0);
	close(rule.parent_fd);
}


/* Give up everything that has not been allowed. This cannot be undone. Only
 * keep_fd (-1 for none) and the standard streams are left open, unless the others
 * could be needed.
 */
void sandbox_enter(int keep_fd)
{
	allow_cpuinfo();
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0) {
		if (create_ruleset() >= 0)
			syscall(SYS_landlock_restrict_self, ruleset_fd, 0);
		block_syscalls();
	}
	if (ruleset_fd >= 0)
		close(ruleset_fd);
	ruleset_fd = -1;
	close_descriptors(keep_fd);
}

#endif /* HAVE_SANDBOX */

/* eof :-) */
