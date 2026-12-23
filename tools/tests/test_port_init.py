import argparse
import contextlib
import hashlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import port_init
import rawbin


def pe_image(machine=0x014C, magic=0x010B, is_dll=False):
    optional_size = 0xE0 if magic == 0x010B else 0xF0
    data = bytearray(0x80 + 24 + optional_size)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 0x3C, 0x80)
    data[0x80:0x84] = b'PE\0\0'
    characteristics = 0x0102 | (port_init.PE_DLL if is_dll else 0)
    struct.pack_into('<HHIIIHH', data, 0x84, machine, 1, 0, 0, 0, optional_size, characteristics)
    optional = 0x98
    struct.pack_into('<H', data, optional, magic)
    struct.pack_into('<I', data, optional + 16, 0x1000)
    if magic == 0x010B:
        struct.pack_into('<I', data, optional + 28, 0x400000)
        struct.pack_into('<I', data, optional + 92, 0)
    else:
        struct.pack_into('<Q', data, optional + 24, 0x140000000)
        struct.pack_into('<I', data, optional + 108, 0)
    struct.pack_into('<H', data, optional + 68, 2)
    return data


class PortInitTests(unittest.TestCase):
    def classify(self, directory, name, data):
        path = directory / name
        path.write_bytes(data)
        record, errors = port_init._classify(path, directory)
        self.assertEqual(errors, [])
        return record

    def test_scanner_ranks_x86_game_exe_above_support_driver(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self.classify(root, 'GAME.EXE', pe_image())
            self.classify(root, 'VIDEO.SYS', pe_image())

            report = port_init.scan_directory(root)

            self.assertEqual(report['candidates'][0]['path'], 'GAME.EXE')
            self.assertEqual(report['candidates'][0]['role_hint'], 'executable-candidate')
            self.assertEqual(report['candidates'][0]['id'], 1)
            self.assertEqual(report['support_files_ignored'], 1)

    def test_setup_path_reduces_executable_candidate_score(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            game = self.classify(root, 'GAME.EXE', pe_image())
            setup_path = root / 'SETUP' / 'LAUNCHER.EXE'
            setup_path.parent.mkdir()
            setup_path.write_bytes(pe_image())
            setup, errors = port_init._classify(setup_path, root)

            self.assertEqual(errors, [])
            self.assertEqual(setup['score'], game['score'] - 35)
            self.assertTrue(any('installer, launcher or patch' in reason
                                for reason in setup['reasons']))

    def test_platform_pools_exclude_dll_and_unsupported_architecture_as_main(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            dll = self.classify(root, 'GAME.DLL', pe_image(is_dll=True))
            x64 = self.classify(root, '64BIT.EXE', pe_image(machine=0x8664, magic=0x020B))
            report = {'candidates': [dll, x64]}

            self.assertEqual(port_init._main_candidates(report, 'win32'), [])
            self.assertEqual(port_init._module_candidates(report, 'win32'), [dll])

    def test_detects_mz_le_and_malformed_pe_signatures(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            mz = bytearray(0x40)
            mz[:2] = b'MZ'
            le = bytearray(0x44)
            le[:2] = b'MZ'
            struct.pack_into('<I', le, 0x3C, 0x40)
            le[0x40:0x44] = b'LE\0\0'
            malformed_pe = bytearray(0x84)
            malformed_pe[:2] = b'MZ'
            struct.pack_into('<I', malformed_pe, 0x3C, 0x80)
            malformed_pe[0x80:0x84] = b'PE\0\0'

            self.assertEqual(self.classify(root, 'DOS.EXE', mz)['format'], 'MZ')
            self.assertEqual(self.classify(root, 'PROTECTED.EXE', le)['format'], 'LE')
            self.assertEqual(self.classify(root, 'BROKEN.EXE', malformed_pe)['format'], 'PE (malformed)')

    def test_verifies_selected_hash_against_extracted_disc_file(self):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            disc_file = project / 'build' / 'disc' / 'GAME.EXE'
            disc_file.parent.mkdir(parents=True)
            disc_file.write_bytes(b'original executable')
            candidate = {
                'path': 'GAME.EXE',
                'sha256': hashlib.sha256(disc_file.read_bytes()).hexdigest(),
            }

            port_init._verify_disc_candidates(project, candidate, [])
            disc_file.write_bytes(b'changed executable')
            with self.assertRaises(port_init.PortInitError):
                port_init._verify_disc_candidates(project, candidate, [])

    def test_selects_primary_installshield_cab_volume(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / 'DATA1.CAB').write_bytes(port_init.installshield_cab.MAGIC + b'\0' * 8)
            (root / 'DATA2.CAB').write_bytes(port_init.installshield_cab.MAGIC + b'\0' * 8)
            (root / 'SUPPORT.CAB').write_bytes(port_init.installshield_cab.MAGIC + b'\0' * 8)

            self.assertEqual(port_init._find_installers(root), (['DATA1.CAB'], []))

    def prepare(self, root, requested=(), choose=None):
        """_prepare_scan of an image whose files are two InstallShield sets."""
        image = root / 'GAME.cue'
        image.write_bytes(b'fixture')

        def unpack_disc(command, **_kwargs):
            scan_root = Path(command[command.index('--extract') + 1])
            for name in ('GAME/DATA1.CAB', 'DIRECTX/DATA1.CAB'):
                path = scan_root / name
                path.parent.mkdir(parents=True)
                path.write_bytes(port_init.installshield_cab.MAGIC + b'\0' * 8)
            return port_init.subprocess.CompletedProcess(command, 0)

        with mock.patch.object(port_init.subprocess, 'run', side_effect=unpack_disc), \
                mock.patch.object(port_init, '_unpack_installers') as unpack:
            result = port_init._prepare_scan(image, root / 'out', requested, choose)
        return result[2], result[3], unpack.call_args.args[1]

    def test_several_installers_are_listed_and_the_extracted_disc_is_kept(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            installers, alternatives, unpacked = self.prepare(root)

            self.assertEqual((installers, unpacked), ([], []))
            self.assertEqual(alternatives, ['DIRECTX/DATA1.CAB', 'GAME/DATA1.CAB'])
            self.assertTrue((root / 'out' / 'prepared' / 'GAME' / 'DATA1.CAB').is_file())

    def test_an_installer_is_chosen_by_option_or_prompt(self):
        def prompt(answer):
            return lambda alternatives: port_init._choose_installer(alternatives, lambda _text: answer)

        for requested, choose, expected in (
                (['game/data1.cab'], None, ['GAME/DATA1.CAB']),
                (['none'], port_init._refuse_installers, []),
                ([], prompt('2'), ['GAME/DATA1.CAB']),
                ([], prompt(''), [])):
            with self.subTest(requested=requested, expected=expected), \
                    tempfile.TemporaryDirectory() as temporary, \
                    contextlib.redirect_stdout(io.StringIO()):
                installers, alternatives, unpacked = self.prepare(Path(temporary), requested, choose)
                self.assertEqual((installers, alternatives, unpacked), (expected, [], expected))

        for requested, choose in ((['OTHER.CAB'], None), ([], prompt('3')), ([], port_init._refuse_installers)):
            with self.subTest(requested=requested), tempfile.TemporaryDirectory() as temporary, \
                    contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaises(port_init.PortInitError):
                    self.prepare(Path(temporary), requested, choose)

    def test_szdd_files_are_reported_with_their_expand_word(self):
        def packed(missing, content):
            return port_init.szdd.SIGNATURE + b'A' + missing + struct.pack('<I', 1000) + content

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / 'BIN').mkdir()
            (root / 'BIN' / 'GAME.EX_').write_bytes(packed(b'\0', b'\xffMZ\x90\0\3\0\0\0'))
            (root / 'README.IN_').write_bytes(packed(b'\0', b'\xffplain...'))
            (root / 'BROKEN.DL_').write_bytes(port_init.szdd.SIGNATURE + b'A')

            report = port_init.scan_directory(root)
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                port_init._display_report(report, root)

            self.assertEqual(report['candidates'], [])
            self.assertEqual(
                [(item['original_name'], item['is_executable'], item['expand'])
                 for item in report['compressed_files']],
                [(None, False, 'README.IN_=<original name>'), ('GAME.EXE', True, 'BIN/GAME.EX_')])
            self.assertIn('expand=BIN/GAME.EX_', output.getvalue())

    def test_cue_sheet_of_several_files_is_a_disc_image(self):
        with tempfile.TemporaryDirectory() as temporary:
            source, out = Path(temporary) / 'iso', Path(temporary) / 'cd'
            source.mkdir()
            out.mkdir()
            (source / 'Game (Track 1).bin').write_bytes(b'data')
            (source / 'Game (Track 2).bin').write_bytes(b'audio')
            sheet = source / 'Game.cue'
            sheet.write_text('FILE "GAME (TRACK 1).BIN" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n'
                             'FILE "Game (Track 2).bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n')

            cue = rawbin.sheet_to_cue(str(sheet), str(out), 'disc', log=lambda _text: None)

            self.assertEqual(cue, str(out / 'disc.cue'))
            _, tracks = rawbin.parse_cue(cue)
            self.assertEqual([Path(track['path']).read_bytes() for track in tracks], [b'data', b'audio'])
            (source / 'Game (Track 2).bin').unlink()
            with self.assertRaises(SystemExit):
                rawbin.sheet_to_cue(str(sheet), str(out), 'disc')

    def test_installer_extraction_uses_sdk_image_command(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            installer = root / 'DATA1.CAB'
            installer.write_bytes(port_init.installshield_cab.MAGIC + b'\0' * 8)
            completed = port_init.subprocess.CompletedProcess([], 0)
            with mock.patch.object(port_init.subprocess, 'run', return_value=completed) as run:
                port_init._unpack_installers(root, ['DATA1.CAB'])

            command = run.call_args.args[0]
            self.assertEqual(command[-3:], ['installer', str(installer), str(root)])

    def test_init_creates_confirmed_skeleton_with_verified_hash(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            image = root / 'GAME.iso'
            image.write_bytes(b'fixture image')
            target = root / 'game-recomp'
            executable = bytes(pe_image())

            def prepare_scan(_source, out_dir, _requested, _choose):
                out_dir = Path(out_dir)
                scan_root = out_dir / 'disc'
                scan_root.mkdir(parents=True)
                (scan_root / 'GAME.EXE').write_bytes(executable)
                return out_dir, scan_root, [], []

            def create_skeleton(stage, _name, _platform, _image, _main, _env, _installers):
                game = stage / 'game'
                game.mkdir()
                (game / 'game.cfg').write_text(
                    'platform=win32\nmodules=Game-main\ninput_exe=disc:GAME.EXE\n',
                    encoding='utf-8',
                )
                (game / 'Game_hooks.h').write_text(
                    '#define GAME_MAIN_FILENAME "GAME.EXE"\n',
                    encoding='utf-8',
                )
                disc_file = stage / 'build' / 'disc' / 'GAME.EXE'
                disc_file.parent.mkdir(parents=True)
                disc_file.write_bytes(executable)

            args = argparse.Namespace(
                directory=str(target),
                image=str(image),
                platform='win32',
                exe_module=[],
                installer=[],
                dll=[],
                main=1,
                confirm=True,
                env=None,
                name='test-game',
            )
            with mock.patch.object(port_init, '_prepare_scan', side_effect=prepare_scan), \
                    mock.patch.object(port_init, '_run_new_game', side_effect=create_skeleton), \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(port_init.command_init(args), 0)

            self.assertEqual((target / 'game' / 'game.cfg').read_text(encoding='utf-8').splitlines()[-1],
                             'input_exe=disc:GAME.EXE')
            self.assertIn('GAME.EXE', (target / 'game' / 'Game_hooks.h').read_text(encoding='utf-8'))
            self.assertTrue((target / 'build' / 'port-probe' / 'report.json').is_file())
            self.assertFalse((target / '.probe').exists())
            plain = root / 'plain'
            plain.mkdir()
            self.assertEqual(target.stat().st_mode, plain.stat().st_mode)


if __name__ == '__main__':
    unittest.main()
