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

"""What the build must do on a Windows host: read UTF-8 files whatever the
locale is, and do without symbolic links."""

import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS / 'image'))
import cdimage


class Utf8Tests(unittest.TestCase):
    def test_cfg_is_read_as_utf8_in_another_locale(self):
        with tempfile.TemporaryDirectory() as temporary:
            cfg = Path(temporary) / 'distrib.cfg'
            cfg.write_bytes('# образ диска\nimage=../iso/диск.bin\npatch=../iso/a.zip\n'.encode())
            script = ('import sys; sys.path.insert(0, sys.argv[1]); import disc_tree; '
                      'print(ascii([disc_tree.read_cfg(sys.argv[2])["image"], '
                      'disc_tree.read_patches(sys.argv[2]), disc_tree.read_floppies(sys.argv[2])]))')
            environment = dict(os.environ, LC_ALL='C', PYTHONCOERCECLOCALE='0')
            result = subprocess.run([sys.executable, '-X', 'utf8=0', '-c', script, str(TOOLS), str(cfg)],
                                    env=environment, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
            self.assertEqual(result.stdout.decode().strip(),
                             ascii(['../iso/диск.bin', [('../iso/a.zip', '')], []]))


class LinkTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.image = Path(temporary.name) / 'disc.bin'
        self.image.write_bytes(b'first')
        self.out = Path(temporary.name) / 'cd'
        self.out.mkdir()
        refused = mock.patch.object(cdimage.os, 'symlink', side_effect=OSError('no privilege'))
        refused.start()
        self.addCleanup(refused.stop)

    def link(self):
        self.assertEqual(cdimage.link_next_to(str(self.image), str(self.out)), 'disc.bin')
        return self.out / 'disc.bin'

    def test_hard_link_without_the_right_to_symlinks(self):
        self.assertTrue(self.link().samefile(self.image))

    def test_copy_on_another_drive_follows_the_image(self):
        with mock.patch.object(cdimage.os, 'link', side_effect=OSError('another drive')):
            copy = self.link()
            self.assertFalse(copy.samefile(self.image))
            self.assertEqual(copy.read_bytes(), b'first')
            with mock.patch.object(cdimage.shutil, 'copy2') as again:
                self.link()
            again.assert_not_called()
            self.image.write_bytes(b'another disc')
            self.assertEqual(self.link().read_bytes(), b'another disc')


class CompactTests(unittest.TestCase):
    def test_new_output_replaces_the_old_llasm(self):
        # Windows: os.rename fails when the new name is taken
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / 'MAIN.asm').write_text('new')
            (root / 'MAIN.llasm').write_text('old')
            (root / 'seg01.llinc').write_text('db 0\ndb 0\ndb 0\n')
            script = ('import os, runpy, sys\n'
                      'def rename(source, target):\n'
                      '    if os.path.exists(target): raise FileExistsError(target)\n'
                      '    os.replace(source, target)\n'
                      'os.rename = rename\n'
                      'sys.argv = sys.argv[1:]\n'
                      'runpy.run_path(sys.argv[0], run_name="__main__")\n')
            subprocess.run([sys.executable, '-c', script, str(TOOLS / 'compact_source.py'), '--module', 'MAIN'],
                           cwd=root, check=True)
            self.assertEqual((root / 'MAIN.llasm').read_text(), 'new')
            self.assertEqual((root / 'seg01.llinc').read_text(), 'db 0 dup 3\n')


if __name__ == '__main__':
    unittest.main()
