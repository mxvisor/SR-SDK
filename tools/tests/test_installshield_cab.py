import tempfile
import unittest
from pathlib import Path
from unittest import mock

import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'image'))
import installshield_cab


class InstallShieldCabTests(unittest.TestCase):
    def test_detects_installshield_cab_signature(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / 'DATA1.CAB'
            path.write_bytes(installshield_cab.MAGIC + b'\0' * 8)

            self.assertTrue(installshield_cab.is_installshield_cab(path))

            path.write_bytes(b'MSCF' + b'\0' * 8)
            self.assertFalse(installshield_cab.is_installshield_cab(path))

    def test_extract_uses_unshield_without_a_shell(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            cabinet = root / 'DATA 1.CAB'
            output = root / 'prepared'
            completed = installshield_cab.subprocess.CompletedProcess([], 0)

            with mock.patch.object(installshield_cab.shutil, 'which',
                                   return_value='/usr/bin/unshield'), \
                    mock.patch.object(installshield_cab.subprocess, 'run',
                                      return_value=completed) as run:
                installshield_cab.extract(str(cabinet), str(output))

            self.assertEqual(
                run.call_args.args[0],
                ['/usr/bin/unshield', '-d', str(output), 'x', str(cabinet)])
            self.assertTrue(output.is_dir())

    def test_missing_unshield_is_reported(self):
        with mock.patch.object(installshield_cab.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(RuntimeError, 'install the `unshield` utility'):
                installshield_cab.list_contents('DATA1.CAB')


if __name__ == '__main__':
    unittest.main()
