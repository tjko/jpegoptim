/*******************************************************************
 * JPEGoptim
 * Copyright (c) Timo Kokkonen, 1996-2026.
 * All Rights Reserved.
 *
 * requires libjpeg (Independent JPEG Group's JPEG software
 *                     release 6a or later...)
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

#define _GNU_SOURCE

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif
#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>
#ifdef HAVE_UNISTD_H
#include <unistd.h>
#endif
#if HAVE_DIRENT_H
#include <dirent.h>
#endif
#if HAVE_FCNTL_H
#include <fcntl.h>
#endif
#if HAVE_SYS_STAT_H
#include <sys/stat.h>
#endif
#if HAVE_SYS_TYPES_H
#include <sys/types.h>
#endif
#if HAVE_SYS_WAIT_H
#include <sys/wait.h>
#endif
#if HAVE_GETOPT_H && HAVE_GETOPT_LONG
#include <getopt.h>
#else
#include "getopt.h"
#endif
#include <signal.h>
#include <string.h>
#include <limits.h>
#include <jpeglib.h>
#include <jerror.h>
#include <setjmp.h>
#include <time.h>
#include <math.h>

#include "jpegmarker.h"
#include "jpegmpf.h"
#include "jpegoptim.h"


#define VERSION "1.5.8beta"
#define COPYRIGHT  "Copyright (C) 1996-2026, Timo Kokkonen"

#if HAVE_WAIT && HAVE_FORK
#define PARALLEL_PROCESSING 1
#define MAX_WORKERS 256
#include <poll.h>
#include <errno.h>
#include <strings.h>
#endif

#define IN_BUF_SIZE (256 * 1024)

/* Check for libjpeg-turbo or MozJPEG */
#if defined(HAVE_MOZJPEG)
#define JPEG_LIB_VARIANT "(MozJPEG)"
#elif defined(LIBJPEG_TURBO_VERSION)
#define JPEG_LIB_VARIANT "(libjpeg-turbo)"
#else
#define JPEG_LIB_VARIANT ""
#endif

struct my_error_mgr {
	struct jpeg_error_mgr pub;
	jmp_buf setjmp_buffer;
	int     jump_set;
};
typedef struct my_error_mgr * my_error_ptr;


#ifdef PARALLEL_PROCESSING
struct worker {
	pid_t pid;
	int   read_pipe;
	char  *filename;
	char  *target;
	dev_t dev;
	ino_t ino;
};
struct worker *workers;
int worker_count = 0;
#endif
int worker_mode = 0;	/* set in worker processes */


int verbose_mode = 0;
int quiet_mode = 0;
int preserve_mtime = 0;
int preserve_perms = 0;
int overwrite_mode = 0;
int retry_mode = 0;
int totals_mode = 0;
int stdin_mode = 0;
int stdout_mode = 0;
int noaction = 0;
int quality = -1;
int dest = 0;
int force = 0;
int save_extra = 0;
int save_exif = 1;
int save_iptc = 1;
int save_com = 1;
int save_icc = 1;
int save_xmp = 1;
int save_adobe = 0;
int save_jfxx = 0;
int save_jfif = 1;
int save_mpf = 0;
int save_iso21496 = 0;
int strip_none = 0;
int strip_ai = 0;
double threshold = -1.0;
int csv = 0;
int auto_mode = 0;
int all_normal = 0;
int all_progressive = 0;
int target_size = 0;
#ifdef HAVE_ARITH_CODE
int arith_mode = -1;
#endif
int max_workers = 1;
uint64_t max_pixels = 0;
int nofix_mode = 0;
int files_stdin = 0;
FILE *files_from = NULL;

int compress_err_count = 0;
int decompress_err_count = 0;
int global_error_counter = 0;
char last_error[JMSG_LENGTH_MAX+1];
FILE *jpeg_log_fh;
uint64_t average_count = 0;
double average_rate = 0.0;
double total_save = 0.0;


/* Codes for long arguments that need parsing */
#define MAX_PIXELS 0x4201
#define SAVE_HDR   0x4202

const struct option long_options[] = {
#ifdef HAVE_ARITH_CODE
	{ "all-arith",          0, &arith_mode,          1 },
	{ "all-huffman",        0, &arith_mode,          0 },
#endif
	{ "auto-mode",          0, &auto_mode,           1 },
	{ "all-normal",         0, &all_normal,          1 },
	{ "all-progressive",    0, &all_progressive,     1 },
	{ "csv",                0, 0,                   'b' },
	{ "dest",               1, 0,                   'd' },
	{ "files-stdin",        0, &files_stdin,         1 },
	{ "files-from",         1, 0,                   'F' },
	{ "force",              0, 0,                   'f' },
	{ "help",               0, 0,                   'h' },
	{ "keep-all",           0, &strip_none,          1 },
	{ "keep-hdr",           0, 0,                    SAVE_HDR },
	{ "keep-adobe",         0, &save_adobe,          1 },
	{ "keep-com",           0, &save_com,            1 },
	{ "keep-exif",          0, &save_exif,           1 },
	{ "keep-iptc",          0, &save_iptc,           1 },
	{ "keep-icc",           0, &save_icc,            1 },
	{ "keep-jfif",          0, &save_jfif,           1 },
	{ "keep-jfxx",          0, &save_jfxx,           1 },
	{ "keep-mpf",           0, &save_mpf,            1 },
	{ "keep-iso21496",      0, &save_iso21496,       1 },
	{ "keep-xmp",           0, &save_xmp,            1 },
	{ "max",                1, 0,                   'm' },
	{ "max-pixels",         1, 0,                    MAX_PIXELS },
	{ "noaction",           0, 0,                   'n' },
	{ "nofix",              0, &nofix_mode,          1 },
	{ "overwrite",          0, 0,                   'o' },
	{ "preserve",           0, 0,                   'p' },
	{ "preserve-perms",     0, 0,                   'P' },
	{ "quiet",              0, 0,                   'q' },
	{ "retry",              0, 0,                   'r' },
	{ "save-extra",         0, &save_extra,          1 },
	{ "size",               1, 0,                   'S' },
	{ "stdin",              0, &stdin_mode,          1 },
	{ "stdout",             0, &stdout_mode,         1 },
	{ "strip-all",          0, 0,                   's' },
	{ "strip-none",         0, &strip_none,          1 },
	{ "strip-adobe",        0, &save_adobe,          0 },
	{ "strip-com",          0, &save_com,            0 },
	{ "strip-exif",         0, &save_exif,           0 },
	{ "strip-iptc",         0, &save_iptc,           0 },
	{ "strip-icc",          0, &save_icc,            0 },
	{ "strip-jfif",         0, &save_jfif,           0 },
	{ "strip-jfxx",         0, &save_jfxx,           0 },
	{ "strip-mpf",          0, &save_mpf,            0 },
	{ "strip-iso21496",     0, &save_iso21496,       0 },
	{ "strip-xmp",          0, &save_xmp,            0 },
	{ "strip-ai",           0, &strip_ai,            1 },
	{ "threshold",          1, 0,                   'T' },
	{ "totals",             0, 0,                   't' },
	{ "verbose",            0, 0,                   'v' },
	{ "version",            0, 0,                   'V' },
#ifdef PARALLEL_PROCESSING
	{ "workers",            1, 0,                   'w' },
#endif
	{ 0, 0, 0, 0 }
};


/*****************************************************************/


void free_line_buf(JSAMPARRAY volatile *buf, unsigned int lines)
{
	if (*buf == NULL)
		return;

	for (unsigned int i = 0; i < lines; i++) {
		if ((*buf)[i])
			free((*buf)[i]);
	}
	free(*buf);
	*buf = NULL;
}


METHODDEF(void)	my_error_exit (j_common_ptr cinfo)
{
	my_error_ptr myerr = (my_error_ptr)cinfo->err;

	(*cinfo->err->output_message)(cinfo);
	if (myerr->jump_set)
		longjmp(myerr->setjmp_buffer, 1);
	else
		fatal("fatal error");
}


METHODDEF(void) my_output_message (j_common_ptr cinfo)
{
	char buffer[JMSG_LENGTH_MAX+1];

	(*cinfo->err->format_message)((j_common_ptr)cinfo, buffer);
	buffer[sizeof(buffer) - 1] = 0;

	if (verbose_mode)
		fprintf(jpeg_log_fh, " (%s) ", buffer);

	global_error_counter++;
	strncopy(last_error, buffer, sizeof(last_error));
}


/* Not done in workers: the parent takes one with output as finished and
   waits for it, leaving the slots of others idle. */
static void flush_log(FILE *log_fh)
{
	if (!worker_mode)
		fflush(log_fh);
}


void print_usage(void)
{
	fprintf(stdout,PROGRAMNAME " v" VERSION "  " COPYRIGHT "\n");

	fprintf(stdout,
		"Usage: " PROGRAMNAME " [options] <filenames> \n\n"
		"  -d<path>, --dest=<path>\n"
		"                    Specify alternative destination directory for \n"
		"                    optimized files (default is to overwrite originals)\n"
		"  -f, --force       Force optimization\n"
		"  -h, --help        Display this help and exit\n"
		"  -m<quality>, --max=<quality>\n"
		"                    Set maximum image quality factor (disables lossless\n"
		"                    optimization mode, which is by default on)\n"
		"                    Valid quality values: 0 - 100\n"
		"  -n, --noaction    Don't really optimize files, just print results\n"
		"  -S<size>, --size=<size>\n"
		"                    Try to optimize file to given size (disables lossless\n"
		"                    optimization mode). Target size is specified either in\n"
		"                    kilo bytes (1 - n) or as percentage (1%% - 99%%)\n"
		"  -T<threshold>, --threshold=<threshold>\n"
		"                    Keep old file if the gain is below a threshold (%%)\n"
#ifdef PARALLEL_PROCESSING
		"  -w<max>, --workers=<max>\n"
		"                    Set maximum number of parallel processes (default is 1)\n"
#endif
		"  -b, --csv         Print progress info in CSV format\n"
		"  -o, --overwrite   Overwrite target file even if it exists (meaningful\n"
		"                    only when used with -d, --dest option)\n"
		"  -p, --preserve    Preserve file timestamps\n"
		"  -P, --preserve-perms\n"
		"                    Preserve original file permissions by overwriting it\n"
		"  -q, --quiet       Quiet mode\n"
		"  -r, --retry       Try (recursively) optimize until file size does not change anymore\n"
		"  -t, --totals      Print totals after processing all files\n"
		"  -v, --verbose     Enable verbose mode (positively chatty)\n"
		"  -V, --version     Print program version\n\n"
		"  -s, --strip-all   Strip all markers from output file\n"
		"  --strip-none      Do not strip any markers\n"
		"  --strip-adobe     Strip Adobe (APP14) markers from output file\n"
		"  --strip-com       Strip Comment markers from output file\n"
		"  --strip-exif      Strip Exif markers from output file\n"
		"  --strip-icc       Strip ICC profile markers from output file\n"
		"  --strip-iptc      Strip IPTC/Photoshop (APP13) markers from output file\n"
		"  --strip-iso21496  Strip ISO 21496-1 markers (Active HDR)\n"
		"  --strip-jfif      Strip JFIF markers from output file\n"
		"  --strip-jfxx      Strip JFXX (JFIF Extension) markers from output file\n"
		"  --strip-mpf       Strip MPF (Multi-Picture Format) markers\n"
		"  --strip-xmp       Strip XMP markers from output file\n"
		"  --strip-ai        Strip metadata telling the image was generated or edited\n"
		"                    with AI: C2PA manifests (Content Credentials), IPTC\n"
		"                    digital source type and generation parameters\n"
		"\n"
		"  --keep-all        Do not strip any markers (same as --strip-none)\n"
		"  --keep-adobe      Preserve Adobe (APP14) markers\n"
		"  --keep-com        Preserve Comment markers\n"
		"  --keep-exif       Preserve Exif markers\n"
		"  --keep-icc        Preserve ICC profile markers\n"
		"  --keep-iptc       Preserve IPTC/Photoshop (APP13) markers\n"
		"  --keep-iso21496   Preserve ISO 21496-1 markers (Active HDR)\n"
		"  --keep-jfif       Preserve JFIF markers\n"
		"  --keep-jfxx       Preserve JFXX (JFIF Extension) markers\n"
		"  --keep-mpf        Preserve MPF (Multi-Picture Format) markers\n"
		"  --keep-xmp        Preserve XMP markers\n"
		"  --keep-hdr        Preserve HDR (UltraHDR and Active HDR) markers\n"
		"\n"
		"  --all-normal      Force all output files to be non-progressive\n"
		"  --all-progressive Force all output files to be progressive\n"
		"  --auto-mode       Select normal or progressive based on which produces\n"
		"                    smaller output file\n"
#ifdef HAVE_ARITH_CODE
		"  --all-arith       Force all output files to use arithmetic coding\n"
		"  --all-huffman     Force all output files to use Huffman coding\n"
#endif
		"  --stdout          Send output to standard output (instead of a file)\n"
		"  --stdin           Read input from standard input (instead of a file)\n"
		"  --files-stdin     Read names of files to process from stdin\n"
		"  --files-from=FILE Read names of files to process from a file\n"
		"  --max-pixels=<megapixels>\n"
		"                    Set maximum allowed input image size (in megapixels)\n"
		"  --nofix           Skip processing of input files if they contain any errors\n"
		"  --save-extra      Preserve extraneous data after the end of image\n"
		"\n\n");
}


void print_version()
{
	struct jpeg_error_mgr jerr;

#ifdef  __DATE__
	printf(PROGRAMNAME " v%s  %s (%s)\n",VERSION, HOST_TYPE, __DATE__);
#else
	printf(PROGRAMNAME " v%s  %s\n", VERSION, HOST_TYPE);
#endif
	printf(COPYRIGHT "\n\n");
	printf("This program comes with ABSOLUTELY NO WARRANTY. This is free software,\n"
		"and you are welcome to redistribute it under certain conditions.\n"
		"See the GNU General Public License for more details.\n\n");

	if (!jpeg_std_error(&jerr))
		fatal("jpeg_std_error() failed");

	printf("\nlibjpeg version: %s %s\n%s\n",
	       jerr.jpeg_message_table[JMSG_VERSION], JPEG_LIB_VARIANT,
	       jerr.jpeg_message_table[JMSG_COPYRIGHT]);
}


void parse_arguments(int argc, char **argv, char *dest_path, size_t dest_path_len)
{
	int opt_index;
	int i, c;

	while(1) {
		opt_index=0;
		if ((c = getopt_long(argc,argv,"d:hm:nstqvfVpProT:S:bw:",
						long_options, &opt_index)) == -1)
			break;

		switch (c) {

		case 'm':
		        {
				int tmpvar;

				if (str_to_int(optarg, &tmpvar, 10)) {
					if (tmpvar < 0 || tmpvar > 100)
						fatal("invalid value for -m, --max specified (valid range 0..100)");
					quality=tmpvar;
				}
				else
					fatal("invalid argument for -m, --max");
			}
			break;

		case 'd':
		        {
				/* Use the allocating form of realpath(), as a caller
				   supplied buffer would need to be at least PATH_MAX
				   bytes, which can be larger than MAXPATHLEN... */
				char *dpath = realpath(optarg, NULL);

				if (!dpath)
					fatal("invalid destination directory: %s", optarg);
				if (!is_directory(dpath))
					fatal("destination not a directory: %s", dpath);
				if (strlen(dpath) + strlen(DIR_SEPARATOR_S) >= dest_path_len)
					fatal("destination directory path too long: %s", optarg);
				strncopy(dest_path, dpath, dest_path_len);
				free(dpath);
				strncatenate(dest_path, DIR_SEPARATOR_S, dest_path_len);
				if (verbose_mode)
					fprintf(stderr,"Destination directory: %s\n",dest_path);
				dest=1;
			}
			break;

		case 'v':
			verbose_mode++;
			break;

		case 'h':
			print_usage();
			exit(0);
			break;

		case 'q':
			quiet_mode=1;
			break;

		case 'r':
			retry_mode=1;
			break;

		case 't':
			totals_mode=1;
			break;

		case 'n':
			noaction=1;
			break;

		case 'f':
			force=1;
			break;

		case 'b':
			csv=1;
			quiet_mode=1;
			break;

		case 'V':
			print_version();
			exit(0);
			break;

		case 'o':
			overwrite_mode=1;
			break;

		case 'p':
			preserve_mtime=1;
			break;

		case 'P':
			preserve_perms=1;
			break;

		case 's':
			save_exif=0;
			save_iptc=0;
			save_com=0;
			save_icc=0;
			save_xmp=0;
			save_adobe=0;
			save_jfif=0;
			save_jfxx=0;
			save_mpf=0;
			save_iso21496=0;
			break;

		case 'T':
		        {
				double tmpvar;
				if (str_to_double(optarg, &tmpvar)) {
					if (tmpvar < 0.0 || tmpvar > 100.0)
						fatal("invalid value for -T, --threshold specified (valid range 0..100)");
					threshold=tmpvar;
				}
				else fatal("invalid argument for -T, --threshold");
			}
			break;

		case 'S':
		        {
				char *endp = NULL;
				long tmpvar = strtol(optarg, &endp, 10);

				if (endp == optarg || tmpvar <= 0)
					fatal("invalid argument for -S, --size: %s", optarg);
				if (endp[0] == '%' && endp[1] == 0) {
					/* Target size given as percentage (1% - 99%) */
					if (tmpvar >= 100)
						fatal("invalid percentage for -S, --size: %s", optarg);
					target_size = -tmpvar;
				} else if (endp[0] == 0) {
					/* Target size given in kilobytes */
					if (tmpvar > INT_MAX)
						fatal("invalid argument for -S, --size: %s", optarg);
					target_size = tmpvar;
				} else {
					fatal("invalid argument for -S, --size: %s", optarg);
				}
				quality=100;
			}
			break;

#ifdef PARALLEL_PROCESSING
		case 'w':
		        {
				int tmpvar;
				if (str_to_int(optarg, &tmpvar, 10)) {
					if (tmpvar <= 0 || tmpvar > MAX_WORKERS)
						fatal("invalid value for -w, --workers specified");
					max_workers = tmpvar;
				}
				else fatal("invalid argument for -w, --workers");
			}
			break;
#endif

		case 'F':
		        {
				if (optarg[0] == '-' && optarg[1] == 0) {
					files_stdin = 1;
					break;
				}
				if (!is_file(optarg, NULL))
					fatal("argument for --files-from must be a file");
				if ((files_from = fopen(optarg, "r")) == NULL)
					fatal("cannot open file: '%s'", optarg);
			}
			break;

		case MAX_PIXELS:
		        {
				int tmpvar;
				if (str_to_int(optarg, &tmpvar, 10)) {
					if (tmpvar < 0)
						fatal("invalid value for --max-pixels specified");
					max_pixels = (uint64_t)tmpvar * 1000000;
				}
				else fatal("invalid argument for --max-pixels");
			}
			break;

		case SAVE_HDR:
		        {
				save_iso21496 = 1;
				save_mpf = 1;
				save_xmp = 1;
				save_extra = 1;
			}
			break;

		case '?':
			exit(1);

		}
	}


	/* check for '-' option indicating input is from stdin... */
	i = optind;
	while (argv[i]) {
		if (argv[i][0]=='-' && argv[i][1]==0)
			stdin_mode=1;
		i++;
	}

	if (stdin_mode)
		stdout_mode=1;
	if (files_stdin)
		files_from = stdin;
	if (stdin_mode && files_from == stdin)
		fatal("cannot specify both --stdin and --files-stdin");
#ifdef PARALLEL_PROCESSING
	if (stdout_mode && max_workers > 1) {
		/* Parallel workers would write to stdout concurrently,
		   interleaving (corrupting) the output stream... */
		warn("--stdout is incompatible with parallel workers, using only one worker");
		max_workers = 1;
	}
#endif
	if (all_normal && all_progressive)
		fatal("cannot specify both --all-normal and --all-progressive");
	if (auto_mode && (all_normal || all_progressive))
		fatal("cannot specify --all-normal or --all-progressive if using --auto-mode");

	if (strip_none) {
		if (stdin_mode) {
			warn("currently --stdin does not support preserving MPF markers");
		} else {
			save_mpf = 1;
		}
	}
	if (save_iso21496) {
		if (!save_mpf) {
			if (verbose_mode)
				fprintf(stderr, "Enabling --keep-mpf (required by --keep-iso21496)\n");
			save_mpf = 1;
		}
	}
	if (save_mpf) {
		if (!save_extra) {
			if (verbose_mode)
				fprintf(stderr, "Enabling --save-extra (required by --keep-mpf)\n");
			save_extra = 1;
		}
	}

	if (stdin_mode) {
		if (save_mpf || save_iso21496)
			fatal("cannot specify --keep-mpf or --keep-iso21496 if using reading from stdin");
		if (save_extra)
			fatal("cannot specify --save-extra if using reading from stdin");
	}
}


void own_signal_handler(int a)
{
	if (verbose_mode > 1)
		fprintf(stderr,PROGRAMNAME ": died from signal: %d\n",a);
	exit(2);
}


void write_markers(struct jpeg_decompress_struct *dinfo,
		struct jpeg_compress_struct *cinfo, size_t *mpf_offset)
{
	jpeg_saved_marker_ptr mrk;
	int write_marker;
	const char *s_name;

	if (!cinfo || !dinfo || !mpf_offset)
		fatal("invalid call to write_markers()");
	*mpf_offset = 0;

	mrk=dinfo->marker_list;
	while (mrk) {
		write_marker = 0;
		s_name = jpeg_special_marker_name(mrk);

		/* Check for markers to save... */

		if (save_com && mrk->marker == JPEG_COM)
			write_marker++;

		if (save_iptc && !strncmp(s_name, "IPTC", 5))
			write_marker++;

		if (save_exif && !strncmp(s_name, "Exif", 5))
			write_marker++;

		if (save_icc && !strncmp(s_name, "ICC", 4))
			write_marker++;

		if (save_mpf && !strncmp(s_name, "MPF", 4) && *mpf_offset == 0) {
			write_marker++;
			*mpf_offset = jpeg_memory_dest_offset(cinfo) + 4;
			if (verbose_mode > 3)
				fprintf(jpeg_log_fh, " (MPF offset: 0x%04lx)", *mpf_offset);
		}

		if (save_iso21496 && !strncmp(s_name, "ISO21496-1", 10))
			write_marker++;

		if (save_xmp && !strncmp(s_name, "XMP", 4))
			write_marker++;

		if (save_jfxx && !strncmp(s_name, "JFXX", 5))
			write_marker++;

		if (save_adobe && !strncmp(s_name, "Adobe", 6))
			write_marker++;

		if (strip_none)
			write_marker++;


		/* libjpeg emits some markers automatically so skip these to avoid duplicates... */

		if (!strncmp(s_name, "JFIF", 5))
			write_marker=0;


		if (verbose_mode > 2)
			fprintf(jpeg_log_fh, " (Marker %s [%s]: %s)", jpeg_marker_name(mrk->marker),
				s_name, (write_marker ? "Keep" : "Discard"));
		if (write_marker)
			jpeg_write_marker(cinfo, mrk->marker, mrk->data, mrk->data_length);

		mrk=mrk->next;
	}
}


int parse_markers(const struct jpeg_decompress_struct *dinfo,
		char *str, unsigned int str_size, unsigned int *markers_total_size,
		const unsigned char *imagebuffer, size_t imagebuffersize, mpf_marker_t *mpf_info)
{
	jpeg_saved_marker_ptr m;
	int count = 0;
	char *seen;
	size_t marker_types = jpeg_special_marker_types_count();
	int mpf_count = 0;
	int com_seen = 0;
	int special;

	if ((seen = calloc(marker_types, 1)) == NULL) {
		strncopy(last_error, "not enough memory", sizeof(last_error));
		return -1;
	}

	str[0] = 0;
	*markers_total_size = 0;

	m = dinfo->marker_list;
	while (m) {
		count++;
		*markers_total_size += m->data_length;

		if (m->marker == JPEG_COM) {
			if (!com_seen) {
				str_add_list(str, str_size, "COM", ",");
				com_seen = 1;
			}
		}
		else if ((special = jpeg_special_marker(m)) >= 0) {
			const char *marker_name = jpeg_special_marker_types[special].name;

			if (!seen[special])
				str_add_list(str, str_size, marker_name, ",");
			seen[special]++;

			if (!strncmp(marker_name, "MPF", 4)) {
				mpf_count++;
				if (save_mpf) {
					size_t marker_offset = 0;
					int res = 0;

					int found = find_mpf_marker(imagebuffer, imagebuffersize, &marker_offset);
					if (found < 1) {
						strncopy(last_error, "failed to get MPF marker offset", sizeof(last_error));
						res = -2;
					}
					else if (found > 1) {
						strncopy(last_error, "multiple MPF markers found", sizeof(last_error));
						res = -3;
					}
					else if (!valid_mpf_marker(m, marker_offset, mpf_info, true)) {
						strncopy(last_error, "invalid MPF marker", sizeof(last_error));
						res = -4;
					}

					if (res) {
						free(seen);
						return res;
					}
				}
			}
		}
		else {
			/* Unknown marker */
			if (verbose_mode)
				str_add_list(str, str_size, jpeg_marker_name(m->marker), ",");
		}

		m = m->next;
	}

	free(seen);

	if (mpf_count > 0 && strip_none && !save_mpf) {
		/* This can only happen if --strip-none and --stdin are used and image
		   contains MPF marker... */
		strncopy(last_error, "Preserveing MPF not supported without --keep-mpf",
			sizeof(last_error));
		return -5;
	}

	return count;
}



int optimize(FILE *log_fh, const char *filename, const char *newname,
	const char *tmpdir, struct stat *file_stat,
	double *rate, double *saved,
	int auto_mode, int all_normal, int all_progressive)
{
	FILE *infile = NULL;
	FILE *outfile = NULL;
	const char *outfname = NULL;
	char tmpfilename[MAXPATHLEN];
	struct jpeg_decompress_struct dinfo;
	struct jpeg_compress_struct cinfo;
	struct my_error_mgr jcerr, jderr;
	mpf_marker_t mpf_info;
	size_t out_mpf_marker_offset = 0;

	/* These buffers are (re)allocated between setjmp() and a possible
	   longjmp() from the libjpeg error handlers, and then freed at
	   exit_point after the jump. They must be volatile-qualified, as
	   otherwise their values are indeterminate after longjmp()
	   (C11 7.13.2.1), risking double-free or leak. */
	JSAMPARRAY volatile buf = NULL;
	unsigned char * volatile outbuffer = NULL;
	unsigned char * volatile inbuffer = NULL;
	unsigned char * volatile tmpbuffer = NULL;
	unsigned char * volatile extrabuffer = NULL;

	size_t outbuffersize = 0;
	size_t inbuffersize = 0;
	size_t inbufferused = 0;
	size_t tmpbuffersize = 0;
	size_t extrabuffersize = 0;
	int write_error = 0;

	jvirt_barray_ptr *coef_arrays = NULL;
	char marker_str[256];
	int marker_in_count = 0;
	unsigned int marker_in_size = 0;

	int64_t in_image_size = 0;
	int64_t infilesize = 0;
	int64_t insize = 0, outsize = 0, lastsize = 0;
	int oldquality, searchdone;
	int64_t tried[101] = { 0 };	/* output sizes by quality, for -S */
	int out_quality = -1;		/* quality of the image in outbuffer */
	int tmp_quality = -1;		/* quality of the image in tmpbuffer */
	double ratio;
	size_t last_retry_size = 0;
	int retry_count = 0;
	int retry = 0;
	int ai_stripped = 0;
	int keep_decoded = 0;
	int res = -1;

	jpeg_log_fh = log_fh;
	last_error[0] = 0;

	/* Initialize decompression object */
	dinfo.err = jpeg_std_error(&jderr.pub);
	jpeg_create_decompress(&dinfo);
	jderr.pub.error_exit=my_error_exit;
	jderr.pub.output_message=my_output_message;
	jderr.jump_set = 0;

	/* Initialize compression object */
	cinfo.err = jpeg_std_error(&jcerr.pub);
	jpeg_create_compress(&cinfo);
	jcerr.pub.error_exit=my_error_exit;
	jcerr.pub.output_message=my_output_message;
	jcerr.jump_set = 0;

	if (rate)
		*rate = 0.0;
	if (saved)
		*saved = 0.0;

	if (filename) {
		if ((infile = fopen(filename, "rb")) == NULL) {
			warn("cannot open file: %s", filename);
			res = 1;
			goto exit_point;
		}
		if ((infilesize = file_size(infile)) < 0) {
			fclose(infile);
			warn("failed to stat() input file: %s", filename);
			res = 1;
			goto exit_point;
		}
	} else {
		infile = stdin;
		set_filemode_binary(infile);
	}

retry_point:

	if (setjmp(jderr.setjmp_buffer)) {
		/* Error handler for decompress */
	abort_decompress:
		jpeg_abort_decompress(&dinfo);
		fclose(infile);
		free_line_buf(&buf, dinfo.output_height);
		if (!quiet_mode || csv)
			fprintf(log_fh,csv ? ",,,,,\"error: %s\"\n" : " [ERROR: %s]\n", last_error);
		jderr.jump_set=0;
		res = 1;
		goto exit_point;
	} else {
		jderr.jump_set=1;
	}


	/* Prepare to decompress */
	if (!retry) {
		if (!quiet_mode || csv) {
			if (csv) {
				fprint_csv_field(log_fh, (filename ? filename : "stdin"));
				fputc(',', log_fh);
			} else {
				fprintf(log_fh, "%s ", (filename ? filename : "stdin"));
			}
			flush_log(log_fh);
		}

		if (stdin_mode || stdout_mode) {
			inbuffersize = IN_BUF_SIZE;
		} else {
			inbuffersize = (infilesize < IN_BUF_SIZE ? IN_BUF_SIZE : (size_t)infilesize);
		}
		if (inbuffer)
			free(inbuffer);
		if (!(inbuffer=calloc(inbuffersize, 1))) {
			strncopy(last_error, "not enough memory", sizeof(last_error));
			goto abort_decompress;
		}
	}
	global_error_counter=0;
	jpeg_save_markers(&dinfo, JPEG_COM, 0xffff);
	for (int i = 0; i < 16; i++) {
		jpeg_save_markers(&dinfo, JPEG_APP0 + i, 0xffff);
	}
	if (!retry) {
		jpeg_custom_src(&dinfo, infile, &inbuffer, &inbuffersize, &inbufferused, IN_BUF_SIZE);
	} else {
		/* Only the --retry shrink loop (retry == 2) deliberately re-compresses
		   its own previous output. The lossless fallback (retry == 1) and the
		   auto-mode alternate pass (retry == 3) must start from the original
		   image, as recompressing already lossy-compressed data would cause
		   generation loss. */
		if (retry == 2)
			jpeg_custom_mem_src(&dinfo, tmpbuffer, tmpbuffersize);
		else
			jpeg_custom_mem_src(&dinfo, inbuffer, inbufferused);
	}
	jpeg_read_header(&dinfo, TRUE);

	if (!retry) {
		if (verbose_mode > 1) {
			fprintf(log_fh,"(coding: %s) ", (dinfo.arith_code == TRUE ? "Arithmetic" : "Huffman"));
		}

		if (!quiet_mode || csv) {
			fprintf(log_fh,csv ? "%dx%d,%dbit,%c," : "%dx%d %dbit %c ",(int)dinfo.image_width,
				(int)dinfo.image_height,(int)dinfo.num_components*8,
				(dinfo.progressive_mode?'P':'N'));
			flush_log(log_fh);
		}
	}

	if (max_pixels > 0) {
		if ((uint64_t)dinfo.image_width * dinfo.image_height > max_pixels) {
			strncopy(last_error, "too large input image", sizeof(last_error));
			goto abort_decompress;
		}
	}

	/* Decompress the image */
	if (quality >= 0 && retry != 1) {
		jpeg_start_decompress(&dinfo);

		/* Allocate line buffer to store the decompressed image */
		if (!(buf = calloc(dinfo.output_height, sizeof(JSAMPROW)))) {
			strncopy(last_error, "not enough memory", sizeof(last_error));
			goto abort_decompress;
		}
		for (int i = 0; i < dinfo.output_height; i++) {
			if (!(buf[i]=calloc((size_t)dinfo.output_width * dinfo.out_color_components,
					    sizeof(JSAMPLE)))) {
				strncopy(last_error, "not enough memory", sizeof(last_error));
				goto abort_decompress;
			}
		}

		while (dinfo.output_scanline < dinfo.output_height) {
			jpeg_read_scanlines(&dinfo,&buf[dinfo.output_scanline],
					dinfo.output_height-dinfo.output_scanline);
		}
		/* Read the EOI marker as well, to get the correct size of the image.
		   Our source managers never suspend, but don't loop forever if one does... */
		while (1) {
			int ret = jpeg_consume_input(&dinfo);

			if (ret == JPEG_REACHED_EOI || ret == JPEG_SUSPENDED)
				break;
		}
	} else {
		coef_arrays = jpeg_read_coefficients(&dinfo);
		if (!coef_arrays) {
			strncopy(last_error, "failed to read coefficients", sizeof(last_error));
			goto abort_decompress;
		}
	}

	/* Check for known (Exif, IPTC, ICC , XMP, ...) markers */
	marker_in_count = parse_markers(&dinfo, marker_str, sizeof(marker_str),	&marker_in_size,
					(retry == 2 ? tmpbuffer : inbuffer),
					(retry == 2 ? tmpbuffersize :inbuffersize),
					&mpf_info);
	if (marker_in_count < 0)
		goto abort_decompress;
	if (!retry) {
		if (!quiet_mode)
			fprintf(log_fh,"%s",marker_str);
		if (verbose_mode > 1)
			fprintf(log_fh," (%d markers found with total size of %u bytes)",
				marker_in_count,marker_in_size);
		flush_log(log_fh);
	}
	if (strip_ai) {
		int n = strip_ai_markers(&dinfo);

		if (n > 0) {
			if (verbose_mode && !retry)
				fprintf(log_fh, " (%d AI metadata removed) ", n);
			ai_stripped = 1;
		}
	}

	if (!retry) {
		in_image_size = inbufferused - dinfo.src->bytes_in_buffer;
		if(verbose_mode > 2)
			fprintf(log_fh, " (input image size: %"PRId64" (%ld))", in_image_size, inbufferused);
		if (stdin_mode) {
			insize = in_image_size;
		} else {
			insize = infilesize;
			if (in_image_size > 0 && in_image_size < insize) {
				if (!quiet_mode)
					fprintf(log_fh, " (%"PRId64" bytes extraneous data found after end of image) ",
						insize - in_image_size);
				if (nofix_mode)
					global_error_counter++;
				if (save_extra) {
					extrabuffersize = insize - in_image_size;
					if (extrabuffer)
						free(extrabuffer);
					if (!(extrabuffer = calloc(extrabuffersize, 1))) {
						strncopy(last_error, "not enough memory", sizeof(last_error));
						goto abort_decompress;
					}
					if (fseek(infile, in_image_size, SEEK_SET)) {
						strncopy(last_error, "failed to seek input file", sizeof(last_error));
						goto abort_decompress;
					}
					if (fread(extrabuffer, extrabuffersize, 1, infile) != 1) {
						strncopy(last_error, "failed to read input file", sizeof(last_error));
						goto abort_decompress;
					}
				}
			}
		}
		if (!quiet_mode) {
			fprintf(log_fh,(global_error_counter==0 ? " [OK] " : " [WARNING] "));
			flush_log(log_fh);
		}

		if (nofix_mode && global_error_counter != 0) {
			/* Skip files containing any errors (or warnings) */
			strncopy(last_error, "skipped due to decoding errors", sizeof(last_error));
			goto abort_decompress;
		}

		if (dest && !noaction) {
			if (file_exists(newname) && !overwrite_mode) {
				strncopy(last_error, "target file already exists", sizeof(last_error));
				goto abort_decompress;
			}
		}
	}


compress_point:

	/* Prepare to compress... */
	if (setjmp(jcerr.setjmp_buffer)) {
	abort_compress:
		/* Error handler for compress failures */
		if (!quiet_mode)
			fprintf(log_fh," [Compress ERROR: %s]\n",last_error);
		jpeg_abort_compress(&cinfo);
		jpeg_abort_decompress(&dinfo);
		fclose(infile);
		free_line_buf(&buf, dinfo.output_height);
		jcerr.jump_set=0;
		res = 2;
		goto exit_point;
	} else {
		jcerr.jump_set=1;
	}

	lastsize = 0;
	searchdone = 0;
	if (!retry) {
		oldquality = 200;
		if (target_size != 0) {
			/* Always start with quality 100 if -S option specified... */
			quality = 100;
		}
	}


binary_search_loop:

	if (target_size != 0 && !retry) {
		if (quality == tmp_quality) {
			unsigned char *b = outbuffer;
			size_t s = outbuffersize;

			outbuffer = tmpbuffer;
			outbuffersize = tmpbuffersize;
			tmpbuffer = b;
			tmpbuffersize = s;
			tmp_quality = out_quality;
			out_quality = quality;
		}
		if (tried[quality] > 0) {
			outsize = tried[quality];
			goto check_target_size;
		}
		/* Keep the previous image, the search often returns to it */
		if (tmpbuffer)
			free(tmpbuffer);
		tmpbuffer = outbuffer;
		tmpbuffersize = outbuffersize;
		tmp_quality = out_quality;
		outbuffer = NULL;
	}

	/* Allocate memory buffer that should be large enough to store the output JPEG... */
	if (outbuffer)
		free(outbuffer);
	outbuffersize = insize + 32768;
	if (!(outbuffer=calloc(outbuffersize, 1))) {
		warn("not enough memory");
		strncopy(last_error, "not enough memory", sizeof(last_error));
		goto abort_compress;
	}

	/* setup custom "destination manager" for libjpeg to write to our buffer */
	jpeg_memory_dest(&cinfo, &outbuffer, &outbuffersize, 65536);


	if (quality >= 0 && retry != 1) {
		/* Lossy "optimization" ... */

		cinfo.in_color_space=dinfo.out_color_space;
		cinfo.input_components=dinfo.output_components;
		cinfo.image_width=dinfo.image_width;
		cinfo.image_height=dinfo.image_height;
		jpeg_set_defaults(&cinfo);
		jpeg_set_quality(&cinfo,quality,TRUE);
#ifdef HAVE_JINT_DC_SCAN_OPT_MODE
		if (jpeg_c_int_param_supported(&cinfo, JINT_DC_SCAN_OPT_MODE))
			jpeg_c_set_int_param(&cinfo, JINT_DC_SCAN_OPT_MODE, 1);
#endif
		if (all_normal || (!dinfo.progressive_mode && !all_progressive)) {
			/* Explicitly disable progressive mode. */
			cinfo.scan_info = NULL;
			cinfo.num_scans = 0;
		} else if (all_progressive || dinfo.progressive_mode) {
			/* Enable progressive mode. */
			jpeg_simple_progression(&cinfo);
		}
		cinfo.optimize_coding = TRUE;
#ifdef HAVE_ARITH_CODE
		if (arith_mode >= 0)
			cinfo.arith_code = (arith_mode > 0 ? TRUE : FALSE);
#endif
		if (dinfo.saw_JFIF_marker && (save_jfif || strip_none)) {
			cinfo.write_JFIF_header = TRUE;
		} else {
			cinfo.write_JFIF_header = FALSE;
		}
		if (dinfo.saw_Adobe_marker && (save_adobe || strip_none)) {
			/* If outputting Adobe marker, don't write JFIF marker... */
			cinfo.write_JFIF_header = FALSE;
		}

		jpeg_start_compress(&cinfo,TRUE);

		/* Write markers */
		write_markers(&dinfo, &cinfo, &out_mpf_marker_offset);

		/* Write image */
		while (cinfo.next_scanline < cinfo.image_height) {
			jpeg_write_scanlines(&cinfo,&buf[cinfo.next_scanline],
					cinfo.image_height - cinfo.next_scanline);
		}

	} else {
		/* Lossless optimization ... */

		jpeg_copy_critical_parameters(&dinfo, &cinfo);
#ifdef HAVE_JINT_DC_SCAN_OPT_MODE
		if (jpeg_c_int_param_supported(&cinfo, JINT_DC_SCAN_OPT_MODE))
			jpeg_c_set_int_param(&cinfo, JINT_DC_SCAN_OPT_MODE, 1);
#endif
		if (all_normal || (!dinfo.progressive_mode && !all_progressive)) {
			/* Explicitly disable progressive mode. */
			cinfo.scan_info = NULL;
			cinfo.num_scans = 0;
#ifdef HAVE_JINT_DC_SCAN_OPT_MODE
			/* MozJPEG leaves this on if cinfo was used for a progressive
			   image before, and then reads scans it has already freed. */
			if (jpeg_c_bool_param_supported(&cinfo, JBOOLEAN_OPTIMIZE_SCANS))
				jpeg_c_set_bool_param(&cinfo, JBOOLEAN_OPTIMIZE_SCANS, FALSE);
#endif
		} else if (all_progressive || dinfo.progressive_mode) {
			/* Enable progressive mode. */
			jpeg_simple_progression(&cinfo);
		}
		cinfo.optimize_coding = TRUE;
#ifdef HAVE_ARITH_CODE
		if (arith_mode >= 0)
			cinfo.arith_code = (arith_mode > 0 ? TRUE : FALSE);
#endif
		if (dinfo.saw_JFIF_marker && (save_jfif || strip_none)) {
			cinfo.write_JFIF_header = TRUE;
		} else {
			cinfo.write_JFIF_header = FALSE;
		}
		if (dinfo.saw_Adobe_marker && (save_adobe || strip_none)) {
			/* If outputting Adobe marker, don't write JFIF marker... */
			cinfo.write_JFIF_header = FALSE;
		}

		/* Write image */
		jpeg_write_coefficients(&cinfo, coef_arrays);

		/* Write markers */
		write_markers(&dinfo, &cinfo, &out_mpf_marker_offset);

	}

	jpeg_finish_compress(&cinfo);
	outsize = outbuffersize + extrabuffersize;
	if (verbose_mode > 2)
		fprintf(log_fh, " (output image size: %"PRId64" (%lu))", outsize, extrabuffersize);
	if (target_size != 0 && !retry) {
		tried[quality] = outsize;
		out_quality = quality;
	}

check_target_size:
	if (target_size != 0 && !retry) {
		/* Perform (binary) search to try to reach target file size... */

		int64_t osize = outsize/1024;
		int64_t isize = insize/1024;
		int64_t tsize = target_size;

		if (verbose_mode > 1)
			fprintf(log_fh, "(size=%"PRId64")",outsize);
		if (tsize < 0) {
			/* 64-bit intermediate, as target_size * insize can overflow
			   a 32-bit long (files > ~21MB on ILP32/LLP64 platforms) */
			tsize = ((int64_t)(-target_size) * insize / 100) / 1024;
			if (tsize < 1)
				tsize = 1;
		}

		if (osize == tsize || searchdone || tsize > isize) {
			if (searchdone < 42 && lastsize > 0) {
				if (llabs(osize-tsize) > llabs(lastsize-tsize)) {
					if (verbose_mode)
						fprintf(log_fh,"(revert to %d)",oldquality);
					searchdone = 42;
					quality = oldquality;
					goto binary_search_loop;
				}
			}
			if (out_quality != quality) {
				/* Only the size is known, the image is gone */
				tried[quality] = 0;
				goto binary_search_loop;
			}
			if (verbose_mode)
				fprintf(log_fh," ");

		} else {
			int newquality;
			double dif = abs(oldquality-quality) / 2.0;

			if (osize > tsize)
				newquality = quality - dif;
			else
				newquality = quality + dif + 0.5;

			if (dif < 1.0)
				searchdone = 1;
			if (newquality < 0) {
				newquality = 0;
				searchdone = 1;
			}
			if (newquality > 100) {
				newquality = 100;
				searchdone = 1;
			}

			oldquality = quality;
			quality = newquality;
			lastsize = osize;
			if (verbose_mode)
				fprintf(log_fh,"(try %d)",quality);
			goto binary_search_loop;
		}
	}

	if (save_mpf && out_mpf_marker_offset != 0) {
		/* Update main image size and offsets for seconday image(s) in MPF marker */
		int r;
		if ((r = patch_mpf_marker(outbuffer, outbuffersize, &mpf_info, out_mpf_marker_offset,
							(retry == 2 ? tmpbuffersize : in_image_size)))) {
			snprintf(last_error, sizeof(last_error), "failed to update new MPF marker: %d", r);
			goto abort_compress;
		}
	}

	/* Auto-mode compresses the original image again (--retry has replaced
	   it by now with its own output) */
	keep_decoded = (auto_mode && !retry && !retry_mode);
	if (!keep_decoded) {
		jpeg_finish_decompress(&dinfo);
		free_line_buf(&buf, dinfo.output_height);
	}

	if (retry_mode) {
		if ((retry == 0 || retry == 2) && quality >= 0 && outsize <= insize) {
			/* Retry compression until output file stops getting smaller
			   or we hit max limit of iterations (10)... */
			if (retry_count == 0)
				last_retry_size = outsize + 1;
			if (++retry_count < 10 && outsize < last_retry_size) {
				if (tmpbuffer)
					free(tmpbuffer);
				tmpbuffer = outbuffer;
				tmpbuffersize = outbuffersize;
				outbuffer = NULL;
				last_retry_size = outsize;
				retry = 2;
				if (verbose_mode)
					fprintf(log_fh, "(retry%d: %"PRId64") ", retry_count, outsize);
				goto retry_point;
			}
		}
		if (retry == 2) {
			if (verbose_mode)
				fprintf(log_fh, "(retry done: %"PRId64") ", outsize);
			if (outsize > last_retry_size) {
				if (outbuffer)
					free(outbuffer);
				outbuffer = tmpbuffer;
				outbuffersize = tmpbuffersize;
				outsize = outbuffersize + extrabuffersize;
				tmpbuffer = NULL;
			}
		}
	}

	/* If auto_mode, try both progressive and non-progressive... */
	if (auto_mode) {
		int newmode = (dinfo.progressive_mode ? 0 : 1);
		if (retry != 3) {
			if (newmode)
				all_progressive = 1;
			else
				all_normal = 1;
			if (tmpbuffer)
				free(tmpbuffer);
			tmpbuffer = outbuffer;
			tmpbuffersize = outbuffersize;
			outbuffer = NULL;
			last_retry_size = outsize;
			retry = 3;
			if (verbose_mode)
				fprintf(log_fh, "(retry w/%s) ", (newmode ? "progressive" : "normal"));
			if (keep_decoded)
				goto compress_point;
			goto retry_point;
		} else {
			if (verbose_mode > 1)
				fprintf(log_fh, "(automode done: %"PRId64") ", outsize);
			auto_mode = 0;
			if (outsize > last_retry_size) {
				if (verbose_mode)
					fprintf(log_fh, "(revert to %s) ", (!newmode ? "progressive" : "normal"));
				all_progressive = 0;
				all_normal = 0;
				if (outbuffer)
					free(outbuffer);
				outbuffer = tmpbuffer;
				outbuffersize = tmpbuffersize;
				outsize = outbuffersize + extrabuffersize;
				tmpbuffer = NULL;
			}
		}
	}

	/* In case "lossy" compression resulted larger file than original, retry with "lossless"... */
	if (quality >= 0 && outsize >= insize && retry != 1) {
		retry = 1;
		if (verbose_mode)
			fprintf(log_fh, "(retry w/lossless) ");
		goto retry_point;
	}

	fclose(infile);

	ratio = (insize - outsize) * 100.0 / insize;
	if (!quiet_mode || csv)
		fprintf(log_fh,csv ? "%"PRId64",%"PRId64",%0.2f," : "%"PRId64" --> %"PRId64" bytes (%0.2f%%), ",
			insize, outsize, ratio);
	if (rate) {
		*rate = (ratio < 0 ? 0.0 : ratio);
	}

	/* Removed AI metadata must not survive in the original file */
	if ((outsize < insize && ratio >= threshold) || force || ai_stripped) {
		if (saved) {
			*saved = (insize - outsize) / 1024.0;
		}
		if (!quiet_mode || csv)
			fprintf(log_fh,csv ? "optimized\n" : "optimized.\n");
		if (noaction) {
			res = 0;
			goto exit_point;
		}

		if (stdout_mode) {
			outfname=NULL;
			set_filemode_binary(stdout);
			if (fwrite(outbuffer,outbuffersize,1,stdout) != 1)
				fatal("%s, write failed to stdout",(stdin_mode ? "stdin" : filename));
			if (save_extra && extrabuffersize > 0) {
				if (fwrite(extrabuffer, extrabuffersize, 1, stdout) != 1)
					fatal("%s, write failed to stdout", (stdin_mode ? "stdin" : filename));
			}
		} else {
			if (preserve_perms && !dest) {
				/* make backup of the original file before overwriting it... */
				int newlen = snprintf(tmpfilename, sizeof(tmpfilename),
						"%s.jpegoptim.bak", newname);
				if (newlen < 0 || (size_t)newlen >= sizeof(tmpfilename))
					fatal("temp filename too long: %s", tmpfilename);

				if (verbose_mode > 1)
					fprintf(log_fh,"%s, creating backup as: %s\n", filename, tmpfilename);
				if (file_exists(tmpfilename))
					fatal("%s, backup file already exists: %s", filename, tmpfilename);
				if (copy_file(newname,tmpfilename))
					fatal("%s, failed to create backup: %s", filename, tmpfilename);
				if ((outfile=create_file(newname, 0))==NULL)
					fatal("%s, error opening output file: %s", filename, newname);
				outfname = newname;
			} else {
				if (!(outfile = create_temp_file(tmpdir, "jpegoptim", tmpfilename, sizeof(tmpfilename))))
					fatal("error creating temporary file: %s", tmpfilename);
				outfname = tmpfilename;
			}
			int outfd = fileno(outfile);

			/* write "new" image to a file... */
			if (verbose_mode > 1)
				fprintf(log_fh,"writing %lu bytes to file: %s\n", outbuffersize, outfname);
			if (fwrite(outbuffer, outbuffersize, 1, outfile) != 1) {
				write_error = 1;
			} else if (save_extra && extrabuffersize > 0) {
				if (verbose_mode > 1)
					fprintf(log_fh,"writing %lu bytes to file: %s\n", extrabuffersize, outfname);
				if (fwrite(extrabuffer, extrabuffersize, 1, outfile) != 1)
					write_error = 1;
			}
			if (fflush(outfile) != 0)
				write_error = 1;

			if (!(preserve_perms && !dest) && !write_error) {
				/* set file mode */
				if (verbose_mode > 1)
					fprintf(log_fh,"set file permissions same as in original: %s\n", outfname);
				if (set_file_mode(outfd, outfname, file_stat->st_mode & 0777) != 0)
					warn("failed to set output file mode");

				/* preserve file group (and owner if run by root) */
				if (set_file_owner(outfd, outfname, (geteuid()==0 ? file_stat->st_uid : -1),
						   file_stat->st_gid) != 0)
					warn("failed to reset output file group/owner");
			}

			if (preserve_mtime && !write_error) {
				/* preserve file modification time */
				if (verbose_mode > 1)
					fprintf(log_fh,"set file modification time same as in original: %s\n",
						outfname);
				if (set_file_times(outfd, outfname, file_stat) != 0)
					warn("failed to reset output file time/date");
			}

			if (fclose(outfile) != 0)
				write_error = 1;

			if (write_error) {
				if (preserve_perms && !dest) {
					/* original file was truncated already, so restore it from the backup... */
					warn("%s, write failed, restoring from backup: %s", filename, tmpfilename);
					if (rename_file(tmpfilename, newname))
						fatal("write failed to file: %s (failed to restore backup: %s)",
							newname, tmpfilename);
					/* sandbox does not allow changing these by name... */
					FILE *restored = fopen(newname, "rb");
					int fd = (restored ? fileno(restored) : -1);

					if (set_file_mode(fd, newname, (file_stat->st_mode & 0777)) != 0)
						warn("failed to restore file mode: %s", newname);
					if (set_file_owner(fd, newname,
							   (geteuid()==0 ? file_stat->st_uid : -1),
							   file_stat->st_gid) != 0)
						warn("failed to restore file group/owner: %s", newname);
					fatal("write failed to file: %s (original restored)", newname);
				}
				/* remove the incomplete temporary file... */
				delete_file(outfname);
				fatal("write failed to temporary file: %s", outfname);
			}


			if (preserve_perms && !dest) {
				/* original file was already replaced, remove backup... */
				if (verbose_mode > 1)
					fprintf(log_fh,"removing backup file: %s\n", tmpfilename);
				if (delete_file(tmpfilename))
					warn("failed to remove backup file: %s", tmpfilename);
			} else {
				/* make temp file to be the original file... */
				if (verbose_mode > 1)
					fprintf(log_fh,"renaming: %s to %s\n", outfname, newname);
				if (rename_file(outfname, newname))
					fatal("cannot rename temp file");
			}
		}
	} else {
		if (!quiet_mode || csv)
			fprintf(log_fh,csv ? "skipped\n" : "skipped.\n");
		if (stdout_mode) {
			set_filemode_binary(stdout);
			if (fwrite(inbuffer, in_image_size, 1, stdout) != 1)
				fatal("%s, write failed to stdout", (stdin_mode ? "stdin" : filename));
			if (save_extra && extrabuffersize > 0) {
				if (fwrite(extrabuffer, extrabuffersize, 1, stdout) != 1)
					fatal("%s, write failed to stdout", (stdin_mode ? "stdin" : filename));
			}
		}
	}

	res = 0;

 exit_point:
	if (inbuffer)
		free(inbuffer);
	if (outbuffer)
		free(outbuffer);
	if (tmpbuffer)
		free(tmpbuffer);
	if (extrabuffer)
		free(extrabuffer);
	jpeg_destroy_compress(&cinfo);
	jpeg_destroy_decompress(&dinfo);

	return res;
}


#ifdef PARALLEL_PROCESSING
int wait_for_worker(FILE *log_fh)
{
	FILE *p;
	struct worker *w;
	struct pollfd pfds[MAX_WORKERS];
	int pfd_slot[MAX_WORKERS];
	char buf[1024];
	int wstatus;
	pid_t pid;
	int nfds, i, j, e;
	int state = 0;
	double val;
	double rate = 0.0;
	double saved = 0.0;


	/* Wait for activity on worker pipes. Pipe must be drained before
	   calling wait(), as worker cannot exit if it is blocked writing
	   to a full pipe... */
	nfds = 0;
	for (j = 0; j < MAX_WORKERS; j++) {
		if (workers[j].pid < 0)
			continue;
		pfds[nfds].fd = workers[j].read_pipe;
		pfds[nfds].events = POLLIN;
		pfd_slot[nfds] = j;
		nfds++;
	}
	if (nfds < 1)
		return -1;

	while (poll(pfds, nfds, -1) < 0) {
		if (errno != EINTR)
			fatal("poll() failed");
	}

	/* Prefer a worker that has already exited (closed its pipe)... */
	w = NULL;
	for (i = 0; i < nfds; i++) {
		if (pfds[i].revents & POLLHUP) {
			j = pfd_slot[i];
			w = &workers[j];
			break;
		}
	}
	if (!w) {
		for (i = 0; i < nfds; i++) {
			if (pfds[i].revents & (POLLIN | POLLERR)) {
				j = pfd_slot[i];
				w = &workers[j];
				break;
			}
		}
	}
	if (!w)
		fatal("poll() returned no active worker");
	pid = w->pid;

	p = fdopen(w->read_pipe, "r");
	if (!p) fatal("fdopen failed()");
	while (fgets(buf, sizeof(buf), p)) {
		if (verbose_mode > 2)
			fprintf(log_fh, "worker[%d] PIPE: %s", pid, buf);
		if (state == 0 && buf[0] == '\n') {
			state=1;
			continue;
		}
		if (state == 1 && !strncmp(buf, "STAT", 4)) {
			state=2;
			continue;
		}
		if (state >= 2) {
			if (sscanf(buf, "%lf", &val) == 1) {
				if (state == 2) {
					rate = val;
				}
				else if (state == 3) {
					saved = val;
					average_count++;
					average_rate += rate;
					total_save += saved;
				}
			}
			state++;
			continue;
		}
		if (state == 0)
			fprintf(log_fh, "%s", buf);
	}
	fclose(p);

	if (waitpid(pid, &wstatus, 0) < 0)
		fatal("waitpid() failed for worker[%d]", pid);

	if (WIFEXITED(wstatus)) {
		e = WEXITSTATUS(wstatus);
		if (verbose_mode)
			fprintf(log_fh, "worker[%d] [slot=%d] exited: %d\n",
				pid, j, e);
		if (e == 1) {
			decompress_err_count++;
		} else if (e == 2) {
			compress_err_count++;
		} else if (e != 0) {
			/* worker died via fatal() or other unexpected error,
			   count it so program exit status reflects the failure... */
			compress_err_count++;
			warn("worker[%d] failed with status: %d", pid, e);
		}
	} else {
		fatal("worker[%d] killed while processing: %s", pid, w->filename);
	}

	free(w->filename);
	w->filename = NULL;
	if (w->target)
		free(w->target);
	w->target = NULL;
	w->pid = -1;
	w->read_pipe = -1;
	worker_count --;

	return pid;
}


/* Check if a running worker is already processing the same target file. Two
   workers could otherwise both find that the target does not exist, or one
   could read a file the other one is in the middle of overwriting (-P). */
int target_in_use(const char *target, const struct stat *file_stat)
{
	if (!target)
		return 0;

	for (int i = 0; i < MAX_WORKERS; i++) {
		if (workers[i].pid < 0 || !workers[i].target)
			continue;
		/* ignore case, as a false match only causes an extra wait */
		if (!strcasecmp(workers[i].target, target))
			return 1;
		/* -P writes to the original file, which can have other names (hard links) */
		if (preserve_perms && !dest && workers[i].dev == file_stat->st_dev &&
			workers[i].ino == file_stat->st_ino)
			return 1;
	}

	return 0;
}
#endif


#ifdef HAVE_SANDBOX
/* Allow access to a file, and to the directory where it gets replaced
   (unless there is a separate destination directory, or nothing is written).
   If file is not processed right away (later is set), it could get replaced before
   that, so then allow reading the directory (and everything under it). */
static void sandbox_allow_file(const char *filename, int later)
{
	char dir[MAXPATHLEN + 1];

	/* anything else gets skipped later (access to a directory would include
	   everything under it), and so does a file that cannot be read */
	if (!is_file(filename, NULL) || faccessat(AT_FDCWD, filename, R_OK, AT_EACCESS) != 0)
		return;
	sandbox_allow_read(filename);
	if (!splitdir(filename, dir, sizeof(dir)))
		return;
	if (!noaction && !stdout_mode && !dest)
		sandbox_allow_write(dir);
	else if (later)
		sandbox_allow_read_dir(dir);
}

static void sandbox_allow_dest(const char *dest_path)
{
	if (!noaction && !stdout_mode && dest)
		sandbox_allow_write(dest_path);
}

/* Limit access to only the files that are going to be processed, and their directories. */
static void sandbox_all_files(int argc, char **argv, int arg_idx, const char *dest_path)
{
	char namebuf[MAXPATHLEN + 2];
	struct stat st;
	off_t pos;

	if (!files_from) {
		int later = (argc - arg_idx > 1);

		for (; arg_idx < argc; arg_idx++)
			sandbox_allow_file(argv[arg_idx], later);
	} else if (fstat(fileno(files_from), &st) == 0 && S_ISREG(st.st_mode)
		   && (pos = ftello(files_from)) >= 0) {
		while (fgetstr(namebuf, sizeof(namebuf), files_from))
			sandbox_allow_file(namebuf, 1);
		clearerr(files_from);
		if (fseeko(files_from, pos, SEEK_SET) != 0)
			fatal("cannot rewind list of files");
	} else {
		/* names are not known beforehand, when reading them from a pipe... */
		sandbox_keep_open_files();
		sandbox_allow_read_dir("/");
		if (!noaction && !stdout_mode && !dest)
			sandbox_allow_write("/");
	}
	sandbox_allow_dest(dest_path);
	sandbox_enter(files_from ? fileno(files_from) : -1);
}
#endif


#ifndef BUILD_FOR_OSS_FUZZ // Libfuzzer provides its own fuzzer
/****************************************************************************/
int main(int argc, char **argv)
{
	struct stat file_stat;
	char tmpfilename[MAXPATHLEN + 1],tmpdir[MAXPATHLEN + 1];
	char newname[MAXPATHLEN + 1], dest_path[MAXPATHLEN + 1];
	char namebuf[MAXPATHLEN + 2];
	const char *filename;
	int arg_idx;
	int res;
	double rate, saved;
	FILE *log_fh;
#ifdef PARALLEL_PROCESSING
	struct worker *w;
	int pipe_fd[2];
	pid_t pid;


	/* Allocate table to keep track of child processes... */
	if (!(workers = calloc(MAX_WORKERS, sizeof(struct worker))))
		fatal("not enough memory");
	for (int i = 0; i < MAX_WORKERS; i++) {
		workers[i].pid = -1;
		workers[i].read_pipe = -1;
	}
#endif

	umask(077);
	signal(SIGINT,own_signal_handler);
	signal(SIGTERM,own_signal_handler);

	/* Parse command line parameters */
	parse_arguments(argc, argv, dest_path, sizeof(dest_path));
	log_fh = (stdout_mode ? stderr : stdout);
	if (quiet_mode)
		verbose_mode = 0;

	if (verbose_mode) {
		if (quality >= 0 && target_size == 0)
			fprintf(log_fh, "Image quality limit set to: %d\n", quality);
		if (threshold >= 0)
			fprintf(log_fh, "Compression threshold (%%) set to: %0.1lf\n", threshold);
		if (all_normal)
			fprintf(log_fh, "All output files will be non-progressive\n");
		if (all_progressive)
			fprintf(log_fh, "All output files will be progressive\n");
		if (target_size > 0)
			fprintf(log_fh, "Target size for output files set to: %d Kbytes.\n",
				target_size);
		if (target_size < 0)
			fprintf(log_fh, "Target size for output files set to: %d%%\n",
				-target_size);
#ifdef PARALLEL_PROCESSING
		if (max_workers > 0)
			fprintf(log_fh, "Using maximum of %d parallel threads\n", max_workers);
#endif
	}


	if (stdin_mode) {
		/* Process just one file, if source is stdin... */
#ifdef HAVE_SANDBOX
		sandbox_enter(-1);
#endif
		res = optimize(stderr, NULL, NULL, NULL, &file_stat, NULL, NULL,
			auto_mode, all_normal, all_progressive);
		return (res == 0 ? 0 : 1);
	}

	arg_idx = (optind > 0 ? optind : 1);
	if (files_from == NULL && argc <= arg_idx) {
		if (!quiet_mode)
			fprintf(stderr, PROGRAMNAME ": file argument(s) missing\n"
				"Try '" PROGRAMNAME " --help' for more information.\n");
		exit(1);
	}


#ifdef HAVE_SANDBOX
	/* When using workers, each worker limits itself to the file it is processing... */
	if (max_workers <= 1)
		sandbox_all_files(argc, argv, arg_idx, dest_path);
#endif

	/* Main loop to process input files */
	do {
		if (files_from) {
			if (!fgetstr(namebuf, sizeof(namebuf), files_from))
				break;
			filename = namebuf;
		} else {
			filename = argv[arg_idx];
		}

		if (*filename == 0)
			continue;
		if (verbose_mode > 1)
			fprintf(log_fh, "processing file: %s\n", filename);
		if (strnlen(filename, MAXPATHLEN + 1) > MAXPATHLEN) {
			warn("skipping too long filename: %s", filename);
			continue;
		}

		if (noaction) {
			newname[0] = 0;
		} else {
			/* generate tmp dir & new filename */
			if (dest) {
				strncopy(tmpdir, dest_path, sizeof(tmpdir));
				strncopy(newname, dest_path, sizeof(newname));
				if (!splitname(filename, tmpfilename, sizeof(tmpfilename)))
					fatal("splitname() failed for: %s", filename);
				/* Check that the destination path fits in the buffer, as
				   silent truncation could write to a wrong destination file... */
				if (strlen(dest_path) + strlen(tmpfilename) >= sizeof(newname)) {
					warn("skipping, destination path too long: %s%s",
						dest_path, tmpfilename);
					continue;
				}
				strncatenate(newname, tmpfilename, sizeof(newname));
			} else {
				if (!splitdir(filename, tmpdir, sizeof(tmpdir)))
					fatal("splitdir() failed for: %s", filename);
				strncopy(newname, filename, sizeof(newname));
			}
		}

		if (file_exists(filename)) {
			if (!is_file(filename, &file_stat)) {
				if (is_directory(filename))
					warn("skipping directory: %s", filename);
				else
					warn("skipping special file: %s", filename);
				continue;
			}
		} else {
			warn("file not found: %s", filename);
			continue;
		}

#ifdef PARALLEL_PROCESSING
		if (max_workers > 1) {
			/* Multi process mode, run up to max_workers processes simultaneously... */
			char *target = NULL;

			if (!noaction) {
				if (!dest)
					target = realpath(filename, NULL);
				if (!target && !(target = strdup(newname)))
					fatal("not enough memory");
			}
			while (worker_count >= max_workers || target_in_use(target, &file_stat)) {
				// wait for a worker to exit...
				wait_for_worker(log_fh);
			}
			/* read the times again, a worker could have been writing to the file */
			if (!is_file(filename, &file_stat)) {
				warn("file not found: %s", filename);
				if (target)
					free(target);
				continue;
			}
			if (pipe(pipe_fd) < 0)
				fatal("failed to open pipe");
			/* flush any buffered output so child process does not
			   inherit it (and print it again when exiting) ... */
			fflush(NULL);
			pid = fork();
			if (pid < 0)
				fatal("fork() failed");
			if (pid == 0) {
				/* Child process starts here... */
				worker_mode = 1;
				if (files_from)
					fclose(files_from);
				close(pipe_fd[0]);
				FILE *p;

				if (!(p = fdopen(pipe_fd[1],"w")))
					fatal("worker: fdopen failed");
#ifdef HAVE_SANDBOX
				sandbox_allow_file(filename, 0);
				sandbox_allow_dest(dest_path);
				sandbox_enter(pipe_fd[1]);
#endif

				res = optimize(p, filename, newname, tmpdir, &file_stat, &rate, &saved,
					auto_mode, all_normal, all_progressive);
				if (res == 0)
					fprintf(p, "\n\nSTATS\n%lf\n%lf\n", rate, saved);
				exit(res);
			} else {
				/* Parent continues here... */
				int j;

				close(pipe_fd[1]);

				w = NULL;
				for (j = 0; j < MAX_WORKERS; j++) {
					if (workers[j].pid < 0) {
						w = &workers[j];
						break;
					}
				}
				if (!w)
					fatal("no space to start a new worker (%d)", worker_count);
				w->pid = pid;
				w->read_pipe = pipe_fd[0];
				if (!(w->filename = strdup(filename)))
					fatal("not enough memory");
				w->target = target;
				w->dev = file_stat.st_dev;
				w->ino = file_stat.st_ino;
				worker_count++;
				if (verbose_mode > 0)
					fprintf(log_fh, "worker[%d] [slot=%d] started\n", pid, j);;
			}

		} else
#endif
		{
			/* Single process mode, process one file at a time... */

			res = optimize(log_fh, filename, newname, tmpdir, &file_stat, &rate, &saved,
				auto_mode, all_normal, all_progressive);
			if (res == 0) {
				average_count++;
				average_rate += rate;
				total_save += saved;
			} else if (res == 1) {
				decompress_err_count++;
			} else if (res == 2) {
				compress_err_count++;
			}
		}

	} while (files_from || ++arg_idx < argc);


#ifdef PARALLEL_PROCESSING
	/* Wait for any child processes to exit... */
	if (max_workers > 1) {
		if (verbose_mode) {
			fprintf(log_fh, "Waiting for %d workers to finish...\n", worker_count);
		}
		while ((pid = wait_for_worker(log_fh)) > 0) {
			if (verbose_mode > 2)
				fprintf(log_fh, "worker[%d] done\n", pid);
		}
	}
#endif

	if (totals_mode && !quiet_mode)
		fprintf(log_fh, "Average ""compression"" (%"PRId64" files): %0.2f%% (total saved %0.0fk)\n",
			average_count, (average_count == 0 ? 0.0 : average_rate/average_count), total_save);


	return (decompress_err_count > 0 || compress_err_count > 0 ? 1 : 0);;
}
#else
void fuzz_set_target_size(const int new_target_size)
{
	target_size = new_target_size;
	if (new_target_size != 0) {
		/* As with the CLI -S handler: the size search always
		   starts at quality 100. */
		quality = 100;
	}
}
#endif /* BUILD_FOR_OSS_FUZZ */
/* eof :-) */
