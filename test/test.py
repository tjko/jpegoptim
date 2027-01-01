#!/usr/bin/env python3
#
# test.py -- Unit tests for jpegoptim
#
# Copyright (C) 2023-2025 Timo Kokkonen <tjko@iki.fi>
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.
#

"""jpegoptim unit tester"""

import ctypes
import errno
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest

try:
    import resource
except ImportError:  # not available on Windows
    resource = None

# program that checks what is blocked by the sandbox (see Makefile)
SANDBOX_TEST = os.environ.get('SANDBOX_TEST', './sandbox_test')


def jpeg_segment(marker, data):
    """build a JPEG marker segment"""
    return struct.pack('>BBH', 0xFF, marker, len(data) + 2) + data


def xmp_segment(properties, attributes=''):
    """build an XMP (APP1) segment"""
    packet = ('<?xpacket begin="" id="W5M0MpCehiHzreSzNTczkc9d"?>'
              '<x:xmpmeta xmlns:x="adobe:ns:meta/">'
              '<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
              '<rdf:Description rdf:about=""'
              ' xmlns:dc="http://purl.org/dc/elements/1.1/"'
              ' xmlns:dcterms="http://purl.org/dc/terms/"'
              ' xmlns:Iptc4xmpExt="http://iptc.org/std/Iptc4xmpExt/2008-02-29/"'
              f'{attributes}>{properties}</rdf:Description>'
              '</rdf:RDF></x:xmpmeta><?xpacket end="w"?>')
    return jpeg_segment(0xE1, b'http://ns.adobe.com/xap/1.0/\0' + packet.encode())


def exif_segment(user_comment):
    """build an Exif (APP1) segment with Orientation and UserComment tags"""
    comment = b'ASCII\0\0\0' + user_comment.encode()
    tiff = b'MM\0\x2a' + struct.pack('>I', 8)
    # IFD0 at offset 8: Orientation and Exif IFD pointer
    tiff += struct.pack('>H', 2)
    tiff += struct.pack('>HHIHH', 0x0112, 3, 1, 6, 0)
    tiff += struct.pack('>HHII', 0x8769, 4, 1, 8 + 2 + 2 * 12 + 4)
    tiff += struct.pack('>I', 0)
    # Exif IFD: UserComment, with its value right after
    tiff += struct.pack('>H', 1)
    tiff += struct.pack('>HHII', 0x9286, 7, len(comment), len(tiff) + 12 + 4)
    tiff += struct.pack('>I', 0)
    tiff += comment
    return jpeg_segment(0xE1, b'Exif\0\0' + tiff)


AI_TYPE = 'http://cv.iptc.org/newscodes/digitalsourcetype/trainedAlgorithmicMedia'
CAMERA_TYPE = 'http://cv.iptc.org/newscodes/digitalsourcetype/digitalCapture'
C2PA_REF = 'self#jumbf=/c2pa/urn:uuid:5f5bba8c-9184-44c6-b9a7-62cfda37b343/c2pa.claim'
A1111_PARAMS = ('a cat\nNegative prompt: blurry\nSteps: 20, Sampler: Euler a, '
                'CFG scale: 7, Seed: 1234, Model hash: abcdef1234')


class JpegoptimTests(unittest.TestCase):
    """jpegoptim test cases"""

    program = '../jpegoptim'
    debug = False

    def setUp(self):
        if "JPEGOPTIM" in os.environ:
            self.program = os.environ["JPEGOPTIM"]
        if "DEBUG" in os.environ:
            self.debug = True

    def run_test(self, args, check=True, directory=None):
        """execute jpegoptim for a test"""
        command = [self.program] + args
        if directory:
            if not os.path.isdir(directory):
                os.makedirs(directory)
            command.extend(['-o', '-d', directory])
        if self.debug:
            print(f'\nRun command: {" ".join(command)}')
        res = subprocess.run(command, encoding="utf-8", check=check,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        output = res.stdout
        if self.debug:
            print(f'Result: {res.returncode}')
            print(f'---\n{output}\n---\n')
        return output, res.returncode


    def test_version(self):
        """test version information output"""
        output, _ = self.run_test(['--version'])
        self.assertIn('GNU General Public License', output)
        self.assertRegex(output, r'jpegoptim v\d+\.\d+\.\d+')

    def test_noarguments(self):
        """test running withouth arguments"""
        output, res = self.run_test([], check=False)
        self.assertEqual(1, res)
        self.assertRegex(output, r'file argument\(?s\)? missing')

    def test_default(self):
        """test default optimization"""
        output, _ = self.run_test(['jpegoptim_test1.jpg'], directory='tmp/default')
        self.assertTrue(os.path.exists('tmp/default/jpegoptim_test1.jpg'))
        self.assertRegex(output, r'\s\[OK\]\s.*\soptimized\.\s*$')
        # check that output file is indeed smaller than the input file
        self.assertGreater(os.path.getsize('jpegoptim_test1.jpg'),
                           os.path.getsize('tmp/default/jpegoptim_test1.jpg'))

        # check that output file is valid and "optimized"
        output, _ = self.run_test(['-n', 'tmp/default/jpegoptim_test1.jpg'], check=False)
        self.assertRegex(output, r'\s\[OK\]\s.*\sskipped\.\s*$')

    def test_lossy(self):
        """test lossy optimization"""
        output, _ = self.run_test(['-m', '10', 'jpegoptim_test1.jpg'],
                                  directory='tmp/lossy')
        self.assertTrue(os.path.exists('tmp/lossy/jpegoptim_test1.jpg'))
        self.assertRegex(output, r'\s\[OK\]\s.*\soptimized\.\s*$')
        # check that output file is indeed smaller than the input file
        self.assertGreater(os.path.getsize('jpegoptim_test1.jpg'),
                           os.path.getsize('tmp/lossy/jpegoptim_test1.jpg'))

        # check that output file is valid and "optimized"
        output, _ = self.run_test(['-n', 'tmp/lossy/jpegoptim_test1.jpg'], check=False)
        self.assertRegex(output, r'\s\[OK\]\s.*\sskipped\.\s*$')

    def test_size_search(self):
        """test that the --size search keeps the last two images and reuses them"""
        for target in ('30%', '50%'):
            with self.subTest(target=target):
                output, _ = self.run_test(['-v', '-v', '-v', '-S', target, 'jpegoptim_test1.jpg'],
                                          directory='tmp/size')
                # qualities in the order they were tried, and which ones were compressed
                steps = [[100, False]]
                sizes = {}
                for match in re.finditer(r'\((?:try|revert to) (\d+)\)|\(output image size: (\d+)',
                                         output):
                    if match.group(1):
                        steps.append([int(match.group(1)), False])
                    else:
                        steps[-1][1] = True
                        sizes[steps[-1][0]] = int(match.group(2))

                compressed = []
                for number, (quality, done) in enumerate(steps):
                    if quality not in compressed:
                        self.assertTrue(done)
                    elif done:
                        # only the selected quality, when its image is gone
                        self.assertEqual(len(steps) - 1, number)
                        self.assertNotIn(quality, compressed[-2:])
                    if done:
                        compressed.append(quality)

                # the output is the image of the selected quality
                size = int(re.search(r'--> (\d+) bytes', output).group(1))
                self.assertEqual(sizes[steps[-1][0]], size)
                self.assertEqual(size, os.path.getsize('tmp/size/jpegoptim_test1.jpg'))

    def test_optimized(self):
        """test already optimized image"""
        output, _ = self.run_test(['jpegoptim_test2.jpg'],
                                  directory='tmp/optimized')
        self.assertRegex(output, r'\s\[OK\]\s.*\sskipped\.\s*$')

    def test_lossy_trailing_data(self):
        """test that size of the image is correct if there is data after it"""
        # with these the last bits of the image are read without reaching the EOI marker
        path = 'tmp/trailing/jpegoptim_test2.jpg'
        for first, second in ((75, 70), (75, 74), (65, 60)):
            self.run_test([f'-m{first}', '-f', 'jpegoptim_test2.jpg'], directory='tmp/trailing')
            self.run_test([f'-m{second}', '-f', path])
            with open(path, 'ab') as f:
                f.write(b'x' * 20000)
            output, _ = self.run_test(['-n', '-m40', path])
            self.assertIn('(20000 bytes extraneous data', output)

    def test_broken(self):
        """test broken image"""
        output, _ = self.run_test(['jpegoptim_test2-broken.jpg'],
                                    directory='tmp/broken', check=False)
        self.assertRegex(output, r'\s\[WARNING\]\s.*\sskipped\.\s*$')

    def test_quiet(self):
        """test quiet mode"""
        # check that this image has a marker that is printed without --quiet
        output, _ = self.run_test(['-n', 'jpegoptim_test1.jpg'])
        self.assertIn('Exif', output)

        output, _ = self.run_test(['-n', '--quiet', 'jpegoptim_test1.jpg'])
        self.assertEqual('', output)

        # CSV output has no markers either
        output, _ = self.run_test(['-n', '--csv', 'jpegoptim_test1.jpg'])
        self.assertRegex(output, r'^jpegoptim_test1\.jpg,\d+x\d+,24bit,P,[\d,.]+,optimized\s*$')

    def test_dest_forward_slashes(self):
        """test that -d works when the input path uses forward slashes"""
        os.makedirs('tmp/slash_src', exist_ok=True)
        shutil.copyfile('jpegoptim_test1.jpg', 'tmp/slash_src/photo.jpg')
        paths = ['tmp/slash_src/photo.jpg']
        if os.name == 'nt':
            paths.append(r'tmp\slash_src/photo.jpg')
        for path in paths:
            with self.subTest(path=path):
                shutil.rmtree('tmp/slash_dst', ignore_errors=True)
                self.run_test([path], directory='tmp/slash_dst')
                self.assertTrue(os.path.isfile('tmp/slash_dst/photo.jpg'))
        # the source file must be left alone
        self.assertEqual(os.path.getsize('jpegoptim_test1.jpg'),
                         os.path.getsize('tmp/slash_src/photo.jpg'))
        self.assertEqual(['photo.jpg'], os.listdir('tmp/slash_src'))

    def test_inplace_forward_slashes(self):
        """test that the temporary file is created next to the input file"""
        os.makedirs('tmp/slash_inplace', exist_ok=True)
        shutil.copyfile('jpegoptim_test1.jpg', 'tmp/slash_inplace/photo.jpg')
        output, _ = self.run_test(['-vv', 'tmp/slash_inplace/photo.jpg'])
        self.assertIn(' to file: tmp/slash_inplace/jpegoptim-', output)

    def test_drive_relative(self):
        """test drive-relative input paths (C:file.jpg) with and without -d"""
        drive = os.path.splitdrive(os.getcwd())[0]
        if len(drive) != 2:
            self.skipTest('needs a drive letter')
        shutil.rmtree('tmp/drive_dst', ignore_errors=True)
        self.run_test([drive + 'jpegoptim_test1.jpg'], directory='tmp/drive_dst')
        self.assertEqual(['jpegoptim_test1.jpg'], os.listdir('tmp/drive_dst'))

        # the file has to be in the current directory
        fd, path = tempfile.mkstemp(suffix='.jpg', dir='.')
        os.close(fd)
        self.addCleanup(os.remove, path)
        shutil.copyfile('jpegoptim_test1.jpg', path)
        output, _ = self.run_test(['-vv', drive + os.path.basename(path)])
        self.assertIn(f' to file: {drive}jpegoptim-', output)

    def make_image(self, name, *segments):
        """create an already optimized test image with the given markers"""
        with open('jpegoptim_test2.jpg', 'rb') as f:
            data = f.read()
        os.makedirs('tmp', exist_ok=True)
        path = os.path.join('tmp', name)
        with open(path, 'wb') as f:
            f.write(data[:2] + b''.join(segments) + data[2:])
        return path

    def run_strip_ai(self, path, args, directory):
        """optimize an image with --strip-ai, returning the output and the result file"""
        output, _ = self.run_test(['--strip-ai'] + args + [path], directory=directory)
        with open(os.path.join(directory, os.path.basename(path)), 'rb') as f:
            return output, f.read()

    def test_strip_ai_c2pa(self):
        """test removal of C2PA manifests"""
        self.run_test(['-f', '--strip-none', 'jpegoptim_test1.jpg'],
                      directory='tmp/c2pa_keep')
        with open('tmp/c2pa_keep/jpegoptim_test1.jpg', 'rb') as f:
            self.assertIn(b'jumdc2pa', f.read())
        _, data = self.run_strip_ai('jpegoptim_test1.jpg', ['--strip-none'],
                                    'tmp/c2pa_strip')
        self.assertNotIn(b'jumdc2pa', data)
        self.assertIn(b'http://ns.adobe.com/xap/1.0/', data)

    def test_strip_ai_xmp(self):
        """test removal of AI digital source type and C2PA references from XMP"""
        path = self.make_image('xmp_ai.jpg', xmp_segment(
            f'<dc:title>Holiday</dc:title><dcterms:provenance>{C2PA_REF}</dcterms:provenance>',
            f' Iptc4xmpExt:DigitalSourceType="{AI_TYPE}"'))
        output, data = self.run_strip_ai(path, [], 'tmp/xmp_ai')
        self.assertRegex(output, r'\soptimized\.\s*$')
        self.assertNotIn(b'trainedAlgorithmicMedia', data)
        self.assertNotIn(b'c2pa', data)
        self.assertIn(b'<dc:title>Holiday</dc:title>', data)
        self.assertIn(b'xmlns:Iptc4xmpExt="http://iptc.org/std/Iptc4xmpExt/2008-02-29/">', data)

        path = self.make_image('xmp_ai_element.jpg', xmp_segment(
            f'<Iptc4xmpExt:DigitalSourceType>{AI_TYPE}</Iptc4xmpExt:DigitalSourceType>'
            '<dc:title>Holiday</dc:title>'))
        _, data = self.run_strip_ai(path, [], 'tmp/xmp_ai')
        self.assertNotIn(b'DigitalSourceType', data)
        self.assertIn(b'"><dc:title>Holiday</dc:title></rdf:Description>', data)

    def test_strip_ai_exif(self):
        """test removal of generation parameters from Exif"""
        path = self.make_image('exif_ai.jpg', exif_segment(A1111_PARAMS))
        _, data = self.run_strip_ai(path, [], 'tmp/exif_ai')
        self.assertNotIn(b'Negative prompt', data)
        # the comment is blanked in place, the rest of Exif is untouched
        exif = exif_segment(A1111_PARAMS)
        blank = exif.replace(A1111_PARAMS.encode(), bytes(len(A1111_PARAMS)))
        self.assertIn(blank, data)

    def test_strip_ai_none(self):
        """test that --strip-ai does not touch images without AI metadata"""
        segments = (exif_segment('Holiday'),
                    xmp_segment('<dc:title>Holiday</dc:title>',
                                f' Iptc4xmpExt:DigitalSourceType="{CAMERA_TYPE}"'))
        path = self.make_image('camera.jpg', *segments)
        output, _ = self.run_test(['--strip-ai', path], directory='tmp/camera')
        self.assertRegex(output, r'\sskipped\.\s*$')
        output, data = self.run_strip_ai(path, ['-f'], 'tmp/camera')
        self.assertIn(b''.join(segments), data)

    def test_strip_ai_threshold(self):
        """test that images with AI metadata are written regardless of threshold"""
        path = self.make_image('threshold.jpg', exif_segment(A1111_PARAMS))
        output, _ = self.run_test(['-T', '99', path], directory='tmp/threshold')
        self.assertRegex(output, r'\sskipped\.\s*$')
        output, data = self.run_strip_ai(path, ['-T', '99'], 'tmp/threshold')
        self.assertRegex(output, r'\soptimized\.\s*$')
        self.assertNotIn(b'Negative prompt', data)

    def run_workers(self, args, workers):
        """run jpegoptim with given number of workers"""
        command = [self.program, f'-w{workers}'] + args
        if self.debug:
            print(f'\nRun command: {" ".join(command)}')
        # timeout, as a bug in the pipe handling would show up as a hang
        res = subprocess.run(command, encoding="utf-8", errors="replace", check=False,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
        if self.debug:
            print(f'Result: {res.returncode}\n---\n{res.stderr}\n---\n')
        return res

    def make_files(self, directory, names, source='jpegoptim_test2.jpg'):
        """create fresh directory with copies of a test image"""
        shutil.rmtree(directory, ignore_errors=True)
        os.makedirs(directory)
        paths = [os.path.join(directory, name) for name in names]
        for path in paths:
            shutil.copyfile(source, path)
        return paths

    @unittest.skipUnless(hasattr(os, 'fork'), '--workers not supported on this platform')
    def test_workers_same_target(self):
        """test that workers do not overwrite each other's output"""
        first = self.make_files('tmp/workers_a', ['x.jpg'], 'jpegoptim_test1.jpg')
        second = self.make_files('tmp/workers_b', ['x.jpg'])
        outputs = []
        for workers in (1, 4):
            shutil.rmtree('tmp/workers_dest', ignore_errors=True)
            os.makedirs('tmp/workers_dest')
            res = self.run_workers(['-f', '-d', 'tmp/workers_dest'] + first + second, workers)
            self.assertEqual(1, res.returncode)
            self.assertIn('target file already exists', res.stdout)
            self.assertEqual(['x.jpg'], os.listdir('tmp/workers_dest'))
            with open('tmp/workers_dest/x.jpg', 'rb') as f:
                outputs.append(f.read())
        self.assertEqual(outputs[0], outputs[1])

        # same file given more than once, also through a hard link
        for options in ([], ['-P']):
            path = self.make_files('tmp/workers_a', ['x.jpg'])[0]
            link = os.path.join('tmp/workers_a', 'y.jpg')
            os.link(path, link)
            os.utime(path, (1000000000, 1000000000))
            res = self.run_workers(['-f', '-p'] + options + [path, link] * 10, 4)
            self.assertEqual(0, res.returncode)
            self.assertEqual('', res.stderr)
            self.assertEqual(20, res.stdout.count(' [OK] '))
            self.assertEqual(20, res.stdout.count(' optimized.'))
            self.assertEqual(['x.jpg', 'y.jpg'], sorted(os.listdir('tmp/workers_a')))
            self.assertEqual(1000000000, os.path.getmtime(path))

    def test_auto_mode_progressive(self):
        """test lossless auto-mode with a progressive input file"""
        directory = 'tmp/progressive'
        self.run_test(['-f', '--all-progressive', 'jpegoptim_test1.jpg'], directory=directory)
        output, _ = self.run_test(['-v', '--auto-mode', f'{directory}/jpegoptim_test1.jpg'],
                                  directory='tmp/auto')
        self.assertRegex(output, r'\(retry w/normal\).*-->')

    def test_auto_mode_lossy(self):
        """test that lossy auto-mode gives the smaller one of normal and progressive"""
        def optimize(source, *args):
            self.run_test(['-f', *args, source], directory='tmp/auto_lossy/out')
            with open('tmp/auto_lossy/out/jpegoptim_test2.jpg', 'rb') as f:
                return f.read()

        for mode in ('normal', 'progressive'):
            directory = f'tmp/auto_lossy/{mode}'
            self.run_test(['-f', f'--all-{mode}', 'jpegoptim_test2.jpg'], directory=directory)
            source = f'{directory}/jpegoptim_test2.jpg'
            # with higher qualities the image gets larger and lossless is used instead
            for quality in (20, 50, 70):
                with self.subTest(mode=mode, quality=quality):
                    normal = optimize(source, '--all-normal', f'-m{quality}')
                    progressive = optimize(source, '--all-progressive', f'-m{quality}')
                    auto = optimize(source, '--auto-mode', f'-m{quality}')
                    smaller = min(normal, progressive, key=len)
                    if mode == 'progressive':
                        self.assertEqual(smaller, auto)
                    else:
                        # MozJPEG gives a slightly different progressive image
                        # when a normal one was compressed before it
                        self.assertAlmostEqual(len(smaller), len(auto), delta=len(smaller) // 100)

    @unittest.skipUnless(resource is not None and hasattr(signal, 'SIGXFSZ'),
                         'file size limits not supported on this platform')
    def test_preserve_perms_write_failure(self):
        """test that a failed write (disk full) with -P does not truncate the file"""
        os.makedirs('tmp/diskfull', exist_ok=True)
        path = 'tmp/diskfull/photo.jpg'
        shutil.copyfile('jpegoptim_test2.jpg', path)
        with open(path, 'rb') as f:
            original = f.read()

        # Simulate full disk: writes beyond the limit fail with EFBIG. The limit is
        # set so that only the last byte of the backup copy does not fit, which
        # is only reported when the (buffered) output file is closed.
        limit = len(original) - 1

        def limit_file_size():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))

        command = [self.program, '-P', '-f', path]
        if self.debug:
            print(f'\nRun command: {" ".join(command)}')
        res = subprocess.run(command, encoding="utf-8", check=False,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             preexec_fn=limit_file_size)
        if self.debug:
            print(f'Result: {res.returncode}\n---\n{res.stdout}\n---\n')

        self.assertNotEqual(0, res.returncode)
        with open(path, 'rb') as f:
            self.assertEqual(original, f.read())
        # no leftover backup (or temporary) files
        self.assertEqual(['photo.jpg'], os.listdir('tmp/diskfull'))

    @unittest.skipUnless(resource is not None and hasattr(signal, 'SIGXFSZ'),
                         'file size limits not supported on this platform')
    def test_preserve_perms_restore(self):
        """test that file restored from the backup has its original permissions"""
        os.makedirs('tmp/restore', exist_ok=True)
        path = 'tmp/restore/photo.jpg'
        images = []
        for mode in ('--all-normal', '--all-progressive'):
            res = subprocess.run([self.program, '-q', '-f', mode, '--stdout', 'jpegoptim_test2.jpg'],
                                 check=True, stdout=subprocess.PIPE)
            images.append((len(res.stdout), mode, res.stdout))
        original, mode = min(images)[2], max(images)[1]
        with open(path, 'wb') as f:
            f.write(original)
        os.chmod(path, 0o640)

        # There is room for the backup, but not for the image as it gets larger in the other mode...
        def limit_file_size():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (len(original), len(original)))

        res = subprocess.run([self.program, '-P', '-f', mode, path],
                             encoding='utf-8', check=False, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, preexec_fn=limit_file_size)
        self.assertNotEqual(0, res.returncode)
        self.assertIn('original restored', res.stdout)
        with open(path, 'rb') as f:
            self.assertEqual(original, f.read())
        self.assertEqual(0o640, os.stat(path).st_mode & 0o777)

    def process_status(self, pid):
        """read status of a process"""
        with open(f'/proc/{pid}/status', encoding='utf-8') as f:
            lines = [line.split() for line in f]
        return {x[0]: int(x[1]) for x in lines if len(x) == 2 and x[1].isdigit()}

    @unittest.skipUnless(sys.platform == 'linux', 'sandbox is only supported on Linux')
    def test_sandbox(self):
        """test that the sandbox is entered before reading the image"""
        with open(shutil.which(self.program) or self.program, 'rb') as f:
            program = f.read()
        if b'sandbox: landlock' not in program:
            self.skipTest('sandbox is not included in this program')
        # Trying to install a missing filter fails with EFAULT, if filters are supported...
        seccomp = False
        if b'sandbox: landlock seccomp' in program:
            libc = ctypes.CDLL(None, use_errno=True)
            libc.prctl(22, 2, None, 0, 0)  # PR_SET_SECCOMP, SECCOMP_MODE_FILTER
            seccomp = ctypes.get_errno() == errno.EFAULT
        # Filters can be inherited (in a container for example), but older kernels
        # do not tell the number of them...
        inherited = self.process_status('self')
        if 'NoNewPrivs:' not in inherited:
            self.skipTest('kernel does not report status of the sandbox')
        expected = {'NoNewPrivs:': 1}
        if seccomp and 'Seccomp_filters:' in inherited:
            expected['Seccomp_filters:'] = inherited['Seccomp_filters:'] + 1
        elif seccomp:
            expected['Seccomp:'] = 2
        # Other files left open should be closed, if the kernel supports close_range()
        # (and there is no preloaded library that could use them)...
        close_range = ctypes.CDLL(None).syscall(436, 0xffffffff, 0xffffffff, 0)
        if close_range == 0 and not os.environ.get('LD_PRELOAD'):
            expected['files'] = ['0', '1', '2']
        with open('jpegoptim_test1.jpg', 'rb') as f:
            image = f.read()

        # Program waits for the image, nothing is sent before the sandbox is seen...
        os.makedirs('tmp', exist_ok=True)
        with open('tmp/not-used', 'wb') as other, \
             subprocess.Popen([self.program, '--stdin', '--stdout'], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              pass_fds=[other.fileno()]) as proc:
            for _ in range(100):
                status = self.process_status(proc.pid)
                status['files'] = sorted(os.listdir(f'/proc/{proc.pid}/fd'))
                status = {key: status.get(key) for key in expected}
                if status == expected:
                    break
                time.sleep(0.05)
            output, _ = proc.communicate(image)

        self.assertEqual(expected, status)
        self.assertEqual(0, proc.returncode)
        self.assertEqual(b'\xff\xd8', output[:2])

    def test_replaced_file(self):
        """test that a file replaced while processing an earlier one is still processed"""
        os.makedirs('tmp/replaced', exist_ok=True)
        files = [f'tmp/replaced/{name}.jpg' for name in ('first', 'second', 'new')]
        for file in files:
            shutil.copyfile('jpegoptim_test1.jpg', file)
        with subprocess.Popen([self.program, '-q', '--stdout', files[0], files[1]],
                              bufsize=0, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
            # The first image does not fit in the pipe, so program waits until it is read...
            output = proc.stdout.read(1)
            os.replace(files[2], files[1])
            rest, errors = proc.communicate()
        output += rest

        self.assertEqual(b'', errors)
        self.assertEqual(0, proc.returncode)
        # same image twice
        self.assertEqual(output[:len(output) // 2], output[len(output) // 2:])

    @unittest.skipUnless(os.path.exists(SANDBOX_TEST), 'sandbox_test has not been built')
    def test_sandbox_access(self):
        """test that the sandbox blocks access to what is not needed"""
        os.makedirs('tmp/sandbox/out', exist_ok=True)
        files = ['tmp/sandbox/input.jpg', 'tmp/sandbox/other.jpg']
        for file in files:
            shutil.copyfile('jpegoptim_test1.jpg', file)
        res = subprocess.run([SANDBOX_TEST, files[0], 'tmp/sandbox/out', files[1]],
                             encoding='utf-8', check=False, stdin=subprocess.DEVNULL,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if self.debug:
            print(f'\n{res.stdout}')
        self.assertEqual(0, res.returncode, res.stdout)
        for file in files:
            self.assertEqual(os.path.getsize('jpegoptim_test1.jpg'), os.path.getsize(file))


if __name__ == '__main__':
    unittest.main()

# eof :-)
