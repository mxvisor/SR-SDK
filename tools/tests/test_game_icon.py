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

"""The picture of an icon, with the entries of older and of newer Pillow."""

import sys
import tempfile
import unittest
from collections import namedtuple
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import game_icon

Entry = namedtuple('Entry', 'width height bpp')
ENTRIES = [Entry(16, 16, 32), Entry(32, 32, 4), Entry(32, 32, 8)]


class LargestEntryTests(unittest.TestCase):
    def check(self, entries):
        picture = mock.Mock()
        ico = SimpleNamespace(entry=entries, getimage=mock.Mock(return_value=picture))
        with tempfile.NamedTemporaryFile(suffix='.ico') as stream, \
                mock.patch.object(game_icon.Image, 'open', return_value=SimpleNamespace(ico=ico)):
            self.assertIs(game_icon.load(stream.name), picture.convert.return_value)
        ico.getimage.assert_called_once_with((32, 32), 8)

    def test_named_tuples(self):
        self.check(ENTRIES)

    def test_dictionaries(self):
        self.check([entry._asdict() for entry in ENTRIES])


if __name__ == '__main__':
    unittest.main()
