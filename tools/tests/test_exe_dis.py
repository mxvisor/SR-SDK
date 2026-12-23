#!/usr/bin/env python3
"""Regression checks for exe_dis.py and the real-mode MZ of exe_image.py."""

import contextlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'analysis'))

import exe_dis  # noqa: E402
import exe_image  # noqa: E402


def mz_image(code, relocations=(), table=0x1C, new_header=b''):
    header = bytearray(0x60)
    size = len(header) + len(code)
    struct.pack_into('<2sHHHH', header, 0, b'MZ', size % 512, (size + 511) // 512, len(relocations), len(header) // 16)
    struct.pack_into('<H', header, 0x18, table)
    for n, site in enumerate(relocations):
        struct.pack_into('<HH', header, table + 4 * n, site & 15, site >> 4)
    if new_header:
        struct.pack_into('<I', header, 0x3C, size)
    return bytes(header) + code + new_header


class ExeDisTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = str(Path(self.directory.name) / 'GAME.EXE')

    def lines(self, data, *args):
        Path(self.path).write_bytes(data)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            exe_dis.main([*args[:-1], self.path, *args[-1].split()])
        return [' '.join(line.split()) for line in out.getvalue().splitlines()]

    def test_mz_is_16_bit_code_relocated_at_the_segment(self):
        code = bytes.fromhex('b80200' '98' '9a04000100' 'e8f7ff')     # mov ax, seg; cbw; call far 1:4; call near start+3
        data = mz_image(code, relocations=(1, 7))
        self.assertEqual(self.lines(data, '--seg', '1000', '10000 0 c'), [
            '>00010000 b80210 mov ax, 0x1002',
            '00010003 98 cbw',
            '00010004 9a04000110 lcall 0x1001, 4 ; 0x10014',
            '00010009 e8f7ff call 0x10003'])
        self.assertEqual(self.lines(data, '1020:0003 0 1'), ['>00010203 1020:0003 98 cbw'])

    def test_near_jump_over_32k_stays_in_its_segment(self):
        code = bytearray(b'\x90' * 0x1A000)
        code[0x12000:0x12003] = b'\xe9\xfd\x8f'            # +9000h: 1B000 linear, 0B000 in the segment 1000h
        data = mz_image(bytes(code))
        self.assertEqual(self.lines(data, '--seg', '1000', '2000:2000 0 1'), ['>00022000 2000:2000 e9fd8f jmp 0x2b000'])
        self.assertEqual(self.lines(data, '--seg', '1000', '1800:A000 0 1'), ['>00022000 1800:A000 e9fd8f jmp 0x1b000'])
        self.assertEqual(self.lines(data, '--seg', '1000', '22000 0 1'), ['>00022000 e9fd8f jmp 0x1b000'])

    def test_mz_needs_a_segment_and_no_new_header(self):
        Path(self.path).write_bytes(mz_image(b'\xc3'))
        with self.assertRaisesRegex(ValueError, '16-bit'):
            exe_image.load(self.path)
        Path(self.path).write_bytes(mz_image(b'\xc3', table=0x40, new_header=b'NE' + bytes(62)))
        with self.assertRaisesRegex(ValueError, 'neither'):
            exe_image.load(self.path, 0x1000)


if __name__ == '__main__':
    unittest.main()
