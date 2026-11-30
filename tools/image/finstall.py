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

"""F Install ver 1: one archive of an installer, cut into the files DISK1,
DISK2, ... of the floppies' roots (one on each disk).

The 16 bytes 03 "F Install ver 1", an unsigned 16-bit count, then for each file
an unsigned 32-bit offset and size (from the archive's start), its 12-byte name
(NUL-padded) and 4 zero bytes; the files are stored, not packed."""
import struct


MAGIC = b'\x03F Install ver 1'


def entries(data):
    """The (name, data) of the files of an "F Install ver 1" archive."""
    count = struct.unpack_from('<H', data, len(MAGIC))[0]
    out = []
    for index in range(count):
        entry = len(MAGIC) + 2 + 24 * index
        offset, size = struct.unpack_from('<II', data, entry)
        name = data[entry + 8:entry + 20].split(b'\0')[0].decode('latin1')
        if not name or offset + size > len(data):
            raise ValueError('bad F Install entry %d' % index)
        out.append((name, data[offset:offset + size]))
    return out

