/* jpegoptim.h
 *
 * JPEGoptim headers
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

#ifndef JPEGOPTIM_H
#define JPEGOPTIM_H 1

#ifdef	__cplusplus
extern "C" {
#endif


#ifdef WIN32
#include "win32_compat.h"
#define DIR_SEPARATOR_C '\\'
#define DIR_SEPARATOR_S "\\"
#else
#include <sys/param.h>
#include <utime.h>
#define DIR_SEPARATOR_C '/'
#define DIR_SEPARATOR_S "/"
#define set_filemode_binary(file) {}
#endif
#include <sys/types.h>
#include <sys/stat.h>
#include <jpeglib.h>

#ifdef BROKEN_METHODDEF
#undef METHODDEF
#define METHODDEF(x) static x
#endif

#ifndef HAVE_LABS
#define labs abs
#endif

#ifndef MAXPATHLEN
#define MAXPATHLEN 1024
#endif

#define PROGRAMNAME "jpegoptim"


extern int verbose_mode;
extern int quiet_mode;


/* misc.c */
FILE* create_file(const char *name, int exclusive);
FILE *create_temp_file(const char *tmpdir, const char *name, char *filename, size_t filename_len);
int delete_file(const char *name);
long file_size(FILE *fp);
int is_directory(const char *path);
int is_file(const char *filename, struct stat *st);
int file_exists(const char *pathname);
int rename_file(const char *old_path, const char *new_path);
int copy_file(const char *srcname, const char *dstname);
int set_file_times(int fd, const char *filename, const struct stat *stat);
int set_file_mode(int fd, const char *filename, mode_t mode);
int set_file_owner(int fd, const char *filename, uid_t owner, gid_t group);
char *fgetstr(char *s, size_t size, FILE *stream);
char *splitdir(const char *pathname, char *buf, size_t size);
char *splitname(const char *pathname, char *buf, size_t size);
char *strncopy(char *dst, const char *src, size_t size);
char *strncatenate(char *dst, const char *src, size_t size);
void fprint_csv_field(FILE *fp, const char *str);
char *str_add_list(char *dst, size_t size, const char *src, const char *delim);
int str_to_int(const char *str, int *val, int base);
int str_to_double(const char *str, double *val);
#ifndef HAVE_MEMMEM
void* memmem(const void *haystack, size_t haystacklen, const void *needle, size_t needlelen);
#endif
void fatal(const char *format, ...);
/* renamed to avoid clashing with warn() from libc (e.g. Android bionic) */
void jpegoptim_warn(const char *format, ...);
#define warn jpegoptim_warn


/* stripai.c */
int strip_ai_markers(struct jpeg_decompress_struct *dinfo);

/* sandbox.c */
#if defined(__SANITIZE_ADDRESS__)
#define NO_SANDBOX 1 /* leak checking at exit needs more access */
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define NO_SANDBOX 1
#endif
#endif
#if defined(__ANDROID__) && !defined(NO_SANDBOX)
#define NO_SANDBOX 1 /* apps get killed for using system calls that are not allowed */
#endif
#if defined(__linux__) && !defined(NO_SANDBOX) && !defined(BUILD_FOR_OSS_FUZZ)
#include <sys/syscall.h>
#ifdef SYS_landlock_create_ruleset
#define HAVE_SANDBOX 1
#endif
#endif
#ifdef HAVE_SANDBOX
void sandbox_allow_read(const char *path);
void sandbox_allow_read_dir(const char *dir);
void sandbox_allow_write(const char *dir);
void sandbox_keep_open_files(void);
void sandbox_enter(int keep_fd);
#endif

/* jpegdest.c */
void jpeg_memory_dest (j_compress_ptr cinfo, unsigned char * volatile *bufptr,
		size_t *bufsizeptr, size_t incsize);
size_t jpeg_memory_dest_offset(j_compress_ptr cinfo);

/* jpegsrc.c */
void jpeg_custom_src(j_decompress_ptr dinfo, FILE *infile,
		unsigned char * volatile *bufptr, size_t *bufsizeptr, size_t *bufusedptr,
		size_t incsize);
void jpeg_custom_mem_src(j_decompress_ptr dinfo, unsigned char *buf, size_t bufsize);

#ifdef BUILD_FOR_OSS_FUZZ
// Forward declare the main function to allow access from the harness
int optimize(FILE *log_fh, const char *filename, const char *newname,
	const char *tmpdir, struct stat *file_stat,
	double *rate, double *saved,
	int auto_mode, int all_normal, int all_progressive);

/**
 * Fuzzing utility function to set the target size global value
 * @param new_target_size: The value to override the target size with
 */
void fuzz_set_target_size(int new_target_size);
#endif /* BUILD_FOR_OSS_FUZZ */

#ifdef	__cplusplus
}
#endif

#endif /* JPEGOPTIM_H */
