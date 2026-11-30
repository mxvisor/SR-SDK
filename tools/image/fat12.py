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

"""FAT12 floppy images: their files, read from the image; nothing is mounted."""
import struct


def files(image):
    """The files of a FAT12 image: [(name, data)]."""
    with open(image, 'rb') as stream:
        disk = stream.read()
    if disk[510:512] != b'\x55\xaa':
        raise ValueError('%s: no FAT boot sector' % image)
    bps = struct.unpack_from('<H', disk, 11)[0]
    spc = disk[13]
    reserved = struct.unpack_from('<H', disk, 14)[0]
    fats = disk[16]
    root_entries = struct.unpack_from('<H', disk, 17)[0]
    total = struct.unpack_from('<H', disk, 19)[0] or struct.unpack_from('<I', disk, 32)[0]
    fat_size = struct.unpack_from('<H', disk, 22)[0] or struct.unpack_from('<I', disk, 36)[0]
    root_sectors = (root_entries * 32 + bps - 1) // bps
    root_off = (reserved + fats * fat_size) * bps
    data_off = root_off + root_sectors * bps
    clusters = (total - (reserved + fats * fat_size + root_sectors)) // spc
    if clusters >= 4085:
        raise ValueError('%s: not a FAT12 image' % image)
    fat_off = reserved * bps
    fat = disk[fat_off:fat_off + fat_size * bps]

    def entry(n):
        i = n + n // 2
        value = fat[i] | (fat[i + 1] << 8)
        return value >> 4 if n & 1 else value & 0xfff

    def chain(start):
        n = start
        seen = set()
        while 2 <= n < 0xff8:
            if n in seen:
                raise ValueError('%s: cluster loop' % image)
            seen.add(n)
            yield n
            n = entry(n)

    def file_data(start, size):
        return b''.join(disk[data_off + (n - 2) * spc * bps:
                              data_off + (n - 1) * spc * bps] for n in chain(start))[:size]

    files = []

    def directory(off, size, prefix):
        for pos in range(off, off + size, 32):
            item = disk[pos:pos + 32]
            if len(item) < 32 or item[0] == 0:
                break
            if item[0] == 0xe5 or item[11] & 0x0f == 0x0f or item[11] & 0x08:
                continue
            name = item[:8].decode('latin1').rstrip()
            ext = item[8:11].decode('latin1').rstrip()
            name = name + ('.' + ext if ext else '')
            if name in ('.', '..'):
                continue
            cluster = struct.unpack_from('<H', item, 26)[0]
            length = struct.unpack_from('<I', item, 28)[0]
            if item[11] & 0x10:
                directory(data_off + (cluster - 2) * spc * bps, spc * bps, prefix + name + '/')
            else:
                files.append((prefix + name, file_data(cluster, length)))

    directory(root_off, root_entries * 32, '')
    return files

