/* win32_compat.h
 *
 * compatibility stuff for Windows
 *
 * Thanks to Javier Gutiérrez Chamorro for Windows support.
 */

#ifndef WIN32_COMPAT_H
#define WIN32_COMPAT_H 1

#ifdef	__cplusplus
extern "C" {
#endif


#include <process.h>
#include <errno.h>
#include <io.h> /* _findfirst and _findnext set errno iff they return -1 */
#include <fcntl.h>
#include <sys/utime.h>

/* Only old MSVC versions (before VS2015) lack C99 snprintf(). Do not use
   _snprintf() as substitute, since it does not null-terminate the buffer on
   truncation and returns -1 (instead of the needed length), which would
   defeat truncation checks. _snprintf_s() with _TRUNCATE always
   null-terminates and returns -1 on truncation... */
#if defined(_MSC_VER) && _MSC_VER < 1900
#define snprintf(buf, size, ...) _snprintf_s((buf), (size), _TRUNCATE, __VA_ARGS__)
#endif
#define lstat stat

#define realpath(N,R) _fullpath((R),(N),MAXPATHLEN)

#define set_filemode_binary(file) _setmode(_fileno(file), _O_BINARY)

#define round(x) ((int) (x))
#define getuid(x) 0
#define geteuid() 0
#define chown(outfname,st_uid,st_gid) 0

#ifndef S_ISREG
#define S_ISREG(mode)  (((mode) & S_IFMT) == S_IFREG)
#endif

#ifndef S_ISDIR
#define S_ISDIR(mode)  (((mode) & S_IFMT) == S_IFDIR)
#endif

typedef unsigned int uid_t;
typedef unsigned int gid_t;
#ifndef __MINGW32__
typedef unsigned int mode_t;
#endif

#ifndef HOST_TYPE
#if _WIN64
#define HOST_TYPE "Win64"
#elif WIN32
#define HOST_TYPE "Win32"
#endif
#endif


#ifdef	__cplusplus
}
#endif

#endif /* WIN32_COMPAT_H */
