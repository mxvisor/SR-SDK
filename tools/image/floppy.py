#
#  Copyright (C) 2026 mxvisor
#
#  Permission is hereby granted, free of charge, to any person obtaining a copy of
#  this software and associated documentation files (the "Software"), to deal in
#  the Software without restriction, including without limitation the rights to
#  use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
#  of the Software, and to permit persons to whom the Software is furnished to do
#  so, subject to the following conditions:
#
#  The above copyright notice and this permission notice shall be included in all
#  copies or substantial portions of the Software.
#
#  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
#  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
#  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
#  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
#  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
#  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
#  SOFTWARE.
#

"""A set of DOS floppy images, as the game's installer leaves the game directory
(image.py floppy OUT_DIR IMAGE...; floppy= of distrib.cfg).

The images are FAT12 floppies (fat12.py).  Every *.HUF archive (huf.py) is
unpacked in the alphabetical order of their names, whatever the disk and
directory order is (the installer keeps a list of them and appends the type-5
entries to the file the preceding type-1 entry made).  The result is written
to OUT_DIR: the files of the archives at their paths.  What else the installer
writes (a batch file, empty directories) is the game's: extra_files= and
empty_dirs= of its distrib.cfg (distrib_cd.py).

A set with no HUF archive may hold one archive of another installer, cut into
the files DISK1, DISK2, ... of the disks' roots (one on each disk): their
concatenation is unpacked when it is a known one (finstall.py).  A set with
neither may hold LHA archives (lha.py): each is unpacked into OUT_DIR, in the
order of the disks."""
import os
import re

import fat12
import finstall
import huf
import lha


def split_archive(images):
    """The archive cut into DISK1, DISK2, ... of the roots, joined; b'' when there is none."""
    parts = {}
    for image in images:
        for name, data in fat12.files(image):
            match = re.match(r'DISK(\d+)$', name.upper())
            if match:
                parts[int(match.group(1))] = data
    if not parts or sorted(parts) != list(range(1, len(parts) + 1)):
        return b''
    return b''.join(parts[number] for number in sorted(parts))


def unpack(images, out):
    archives = []
    lhas = []
    for image in images:
        for name, data in fat12.files(image):
            if name.upper().endswith('.HUF'):
                archives.append((name, data))
            elif lha.is_lha(data):
                lhas.append((name, data))
    archives.sort(key=lambda item: item[0].upper())
    if lhas and not archives:
        for name, data in lhas:
            lha.extract(data, out)
            print('floppy: %s' % name)
        count = sum(len(files) for _, _, files in os.walk(out))
        size = sum(os.path.getsize(os.path.join(root, name))
                   for root, _, files in os.walk(out) for name in files)
        print('floppy: %d files, %.1f MB' % (count, size / 1e6))
        return
    files = {}
    if not archives:
        joined = split_archive(images)
        if not joined.startswith(finstall.MAGIC):
            raise ValueError('no HUF archive and no known archive in DISK1, DISK2, ...')
        for name, data in finstall.entries(joined):
            if '/' in name or '\\' in name or name in ('.', '..'):
                raise ValueError('bad path %s' % name)
            files[name.upper()] = data
        print('floppy: F Install archive of %d disks' % len(images))
    current = None
    for name, data in archives:
        for flag, path, unpacked in huf.entries(data):
            path = path.replace('\\', '/').upper()
            if path.startswith('/') or '..' in path.split('/'):
                raise ValueError('%s: bad path %s' % (name, path))
            if flag == 1:
                current = path
                files[current] = bytearray(unpacked)
            else:
                if current is None:
                    raise ValueError('%s: append without a file' % name)
                files[current].extend(unpacked)
        print('floppy: %s' % name)
    for path, data in files.items():
        target = os.path.join(out, *path.split('/'))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, 'wb') as stream:
            stream.write(data)
    print('floppy: %d files, %.1f MB' % (len(files), sum(len(data) for data in files.values()) / 1e6))
