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

"""LHA (LZH) archives on a game's floppies: the "-lh0-" to "-lh7-", "-lzs-" and
"-lz5-" methods, header levels 0 to 3.  They are unpacked with 7z (7z, 7za or
7zr, as the patch archives of disc_tree.py): the archive is read from the
floppy, written beside the output and handed to it."""
import os
import shutil
import subprocess

METHODS = (b'-lh0-', b'-lh1-', b'-lh2-', b'-lh3-', b'-lh4-', b'-lh5-', b'-lh6-',
           b'-lh7-', b'-lzs-', b'-lz5-')


def is_lha(data):
    """The data is an LHA archive: a level 0/1/2 header has the method at
    offset 2, a level 3 one at offset 3."""
    return len(data) > 8 and (data[2:7] in METHODS or data[3:8] in METHODS)


def extract(data, out):
    """Unpacks an LHA archive into the directory out with 7z."""
    exe = shutil.which('7z') or shutil.which('7za') or shutil.which('7zr')
    if not exe:
        raise ValueError('an LHA archive needs 7z (7z, 7za or 7zr) in PATH')
    path = os.path.join(out, '.floppy.lha')
    try:
        with open(path, 'wb') as stream:
            stream.write(data)
        run = subprocess.run([exe, 'x', '-y', '-bd', '-o' + out, path],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if run.returncode:
            raise ValueError('cannot unpack LHA: %s'
                             % (run.stderr or run.stdout).decode('latin1', 'replace').strip())
    finally:
        if os.path.exists(path):
            os.unlink(path)
