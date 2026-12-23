#!/usr/bin/env python3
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

"""Inspect executable candidates and create a confirmed initial port skeleton."""

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SDK_ROOT = Path(__file__).resolve().parent.parent
IMAGE_TOOL = SDK_ROOT / 'tools' / 'image' / 'image.py'
NEW_GAME = SDK_ROOT / 'tools' / 'new_game.sh'
ANALYSIS = SDK_ROOT / 'tools' / 'analysis'
IMAGE_TOOLS = SDK_ROOT / 'tools' / 'image'
sys.path.insert(0, str(ANALYSIS))
sys.path.insert(0, str(IMAGE_TOOLS))

import exe_image  # noqa: E402
import installshield  # noqa: E402
import installshield_cab  # noqa: E402
import leparse  # noqa: E402
import neparse  # noqa: E402
import pe_exports  # noqa: E402
import pe_imports  # noqa: E402
import szdd  # noqa: E402
import wise  # noqa: E402

IMAGE_EXTENSIONS = {'.bin', '.ccd', '.cue', '.img', '.iso', '.mdf', '.mds', '.nrg'}
PE_DLL = 0x2000
SUBSYSTEMS = {
    1: 'native',
    2: 'windows-gui',
    3: 'windows-console',
    5: 'os2-console',
    7: 'posix-console',
}
MACHINES = {
    0x014C: 'x86',
    0x8664: 'x86-64',
    0x01C0: 'arm',
    0x01C4: 'armv7',
    0xAA64: 'arm64',
}
IDENTIFIER = re.compile(r'^[A-Z_][A-Z0-9_]*$')
INSTALLER_NAMES = ('setup', 'install', 'uninst', 'autorun', 'launcher', 'patch')
NO_INSTALLER = 'none'
SUPPORT_EXTENSIONS = {'.cpl', '.drv', '.mpd', '.ocx', '.sys', '.vxd'}


class PortInitError(Exception):
    pass


def _u16(data, offset):
    return struct.unpack_from('<H', data, offset)[0]


def _u32(data, offset):
    return struct.unpack_from('<I', data, offset)[0]


def _pe_metadata(data, path):
    pe_offset = _u32(data, 0x3C)
    if pe_offset + 24 > len(data) or data[pe_offset:pe_offset + 4] != b'PE\0\0':
        raise ValueError('truncated or invalid PE header')

    machine, _, _, _, _, optional_size, characteristics = struct.unpack_from(
        '<HHIIIHH', data, pe_offset + 4)
    optional = pe_offset + 24
    if optional + optional_size > len(data) or optional_size < 70:
        raise ValueError('truncated PE optional header')
    magic = _u16(data, optional)
    if magic == 0x10B:
        image_base = _u32(data, optional + 28)
        directory_count_offset, directories_offset = 92, 96
        image_format = 'PE32'
    elif magic == 0x20B:
        image_base = struct.unpack_from('<Q', data, optional + 24)[0]
        directory_count_offset, directories_offset = 108, 112
        image_format = 'PE32+'
    else:
        raise ValueError('unknown PE optional-header magic 0x%X' % magic)
    if optional_size < directories_offset:
        raise ValueError('PE optional header is too short for data directories')

    entry_rva = _u32(data, optional + 16)
    subsystem = _u16(data, optional + 68)
    directory_count = _u32(data, optional + directory_count_offset)
    directories = []
    for index in range(min(directory_count, 16)):
        offset = optional + directories_offset + index * 8
        if offset + 8 > optional + optional_size:
            break
        directories.append(struct.unpack_from('<II', data, offset))

    is_dll = bool(characteristics & PE_DLL)
    metadata = {
        'machine': MACHINES.get(machine, '0x%04X' % machine),
        'subsystem': SUBSYSTEMS.get(subsystem, 'unknown-%d' % subsystem),
        'is_dll': is_dll,
        'image_base': '0x%X' % image_base,
        'entry_rva': '0x%X' % entry_rva,
        'entry_va': '0x%X' % (image_base + entry_rva) if entry_rva else None,
        'has_relocations': len(directories) > 5 and bool(directories[5][0] and directories[5][1]),
    }

    warnings = []
    if image_format == 'PE32' and len(directories) > 1 and directories[1][0]:
        try:
            imports, _ = pe_imports.imports(str(path))
            metadata['imports'] = sorted({dll for dll, _, _ in imports}, key=str.lower)
            metadata['import_count'] = len(imports)
        except (IndexError, OSError, struct.error, TypeError, ValueError) as error:
            warnings.append('could not read PE imports: %s' % error)
    else:
        metadata['imports'] = []
        metadata['import_count'] = 0

    if len(directories) and directories[0][0]:
        try:
            _, _, exports = pe_exports.exports(data)
            metadata['exports'] = sorted(name for name, _ in exports)
            metadata['export_count'] = len(exports)
        except (IndexError, struct.error, TypeError, ValueError) as error:
            warnings.append('could not read PE exports: %s' % error)
    else:
        metadata['exports'] = []
        metadata['export_count'] = 0

    if image_format == 'PE32' and machine != 0x014C:
        warnings.append('PE32 machine is not x86; verify SR support before selecting it')
    if image_format == 'PE32+':
        warnings.append('PE32+ is not the Win32 PE32 input expected by this porting workflow')
    if is_dll and entry_rva:
        metadata['dll_entry_va'] = '0x%X' % (image_base + entry_rva)
    return image_format, metadata, warnings


def _le_entry(path):
    data = leparse.le_data(str(path))
    if len(data) < 0x40:
        raise ValueError('truncated LE header')
    header_offset = _u32(data, 0x3C)
    header = leparse.read_header(data, header_offset)
    objects = leparse.read_objects(data, header_offset, header)
    object_index = header['EIPObjectNum'] - 1
    if object_index < 0 or object_index >= len(objects):
        raise ValueError('LE entry object is outside the object table')
    return objects[object_index]['relbase'] + header['EIP']


def _classify(path, root):
    try:
        data = path.read_bytes()
    except OSError as error:
        return None, ['cannot read file: %s' % error]
    if len(data) < 2 or data[:2] != b'MZ':
        return None, []

    warnings = []
    metadata = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
    pe_offset = None
    if len(data) >= 0x40:
        pe_offset = _u32(data, 0x3C)
    signature = data[pe_offset:pe_offset + 4] if pe_offset is not None else b''

    if signature == b'PE\0\0':
        try:
            file_format, pe_data, warnings = _pe_metadata(data, path)
            metadata.update(pe_data)
        except (IndexError, OSError, struct.error, TypeError, ValueError) as error:
            file_format = 'PE (malformed)'
            warnings.append('could not read PE header: %s' % error)
    elif signature[:2] == b'NE':
        file_format = 'NE'
        try:
            image = neparse.NeImage(str(path))
            metadata.update({
                'module_name': image.name,
                'entry': '%d:%04X' % (image.cs, image.ip),
                'imported_modules': sorted(image.modules, key=str.lower),
                'entry_count': len(image.entries),
            })
        except (IndexError, OSError, struct.error, TypeError, ValueError) as error:
            warnings.append('could not read NE details: %s' % error)
    else:
        if signature[:2] == b'LE':
            le_position = 0
        elif len(data) >= 0x40:
            try:
                le_position = exe_image.le_offset(data)
            except (IndexError, struct.error) as error:
                le_position = None
                warnings.append('could not inspect DOS extender headers: %s' % error)
        else:
            le_position = None
        if le_position is not None:
            file_format = 'LE'
            try:
                metadata['entry_va'] = '0x%X' % _le_entry(path)
                metadata['bound_dos4gw'] = le_position != 0
            except (IndexError, OSError, struct.error, TypeError, ValueError) as error:
                warnings.append('could not read LE details: %s' % error)
        else:
            file_format = 'MZ'
        if file_format == 'MZ' and len(data) >= 0x1A:
            metadata['entry'] = '%04X:%04X' % (_u16(data, 0x16), _u16(data, 0x14))
            metadata['header_paragraphs'] = _u16(data, 0x08)
            metadata['relocation_count'] = _u16(data, 0x06)
        elif file_format == 'MZ':
            warnings.append('MZ header is truncated')

    relative_path = path.relative_to(root).as_posix().lower()
    if file_format == 'PE32' and metadata.get('machine') == 'x86':
        is_dll = metadata.get('is_dll', False)
        role = 'dll-candidate' if is_dll else 'executable-candidate'
        score = 82 if is_dll else 100
        reasons = ['PE32 x86 %s' % ('DLL' if is_dll else 'executable')]
        if metadata.get('exports'):
            reasons.append('has exported symbols')
            score += 5 if is_dll else 0
        if metadata.get('imports'):
            reasons.append('has an import table')
    elif file_format == 'LE':
        role, score = 'executable-candidate', 92
        reasons = ['LE protected-mode executable']
        if metadata.get('bound_dos4gw'):
            reasons.append('bound DOS/4GW container')
    elif file_format == 'NE':
        role, score = 'executable-candidate', 72
        reasons = ['NE executable; confirm the target is supported by this port']
    elif file_format == 'MZ':
        role, score = 'executable-candidate', 68
        reasons = ['MZ real-mode executable or DOS extender stub']
    elif file_format == 'PE32+':
        role, score = 'unsupported-executable', 10
        reasons = ['PE32+ image; this workflow expects PE32 x86 for Win32']
    elif file_format == 'PE32':
        role, score = 'unsupported-executable', 10
        reasons = ['PE32 image is not x86']
    else:
        role, score = 'unknown-executable', 10
        reasons = ['PE signature found, but the optional header is malformed or unsupported']

    suffix = path.suffix.lower()
    if suffix == '.exe':
        score += 4
        reasons.append('filename has .EXE extension')
    elif suffix == '.dll':
        score += 4 if role == 'dll-candidate' else -12
        reasons.append('filename has .DLL extension')
    elif suffix in ('.sys', '.vxd', '.mpd', '.drv', '.ocx'):
        role = 'driver-or-support-candidate'
        score -= 50
        reasons.append('filename extension is commonly used for a driver or support module')
    elif suffix != '.exe':
        score -= 25
        reasons.append('filename does not have a standard executable extension')
    if any(token in relative_path for token in INSTALLER_NAMES):
        score -= 35
        reasons.append('filename resembles an installer, launcher or patch')
    metadata.update({
        'path': path.relative_to(root).as_posix(),
        'format': file_format,
        'role_hint': role,
        'score': score,
        'reasons': reasons,
        'warnings': warnings,
    })
    return metadata, []


def _compressed(path, root):
    """What a report says of an SZDD file (`*.EX_`), None for any other file.
    An executable's "MZ" is two literals: the window has nothing to copy yet."""
    try:
        with open(path, 'rb') as stream:
            data = stream.read(32)
        parsed = szdd.header(data)
    except (OSError, SystemExit):
        return None
    if parsed is None:
        return None
    length, offset, _, missing_char = parsed
    original = szdd.original_name(path.name, missing_char)
    relative = path.relative_to(root).as_posix()
    known = original != path.name
    return {
        'path': relative,
        'original_name': original if known else None,
        'size': length,
        'is_executable': data[offset + 1:offset + 3] == b'MZ' and data[offset] & 3 == 3,
        'expand': relative if known else relative + '=<original name>',
    }


def scan_directory(root):
    root = Path(root).resolve()
    if not root.is_dir():
        raise PortInitError('not a directory: %s' % root)
    candidates = []
    compressed = []
    warnings = []
    files_scanned = 0
    support_files_ignored = 0
    for directory, subdirs, filenames in os.walk(root, followlinks=False):
        subdirs[:] = sorted(name for name in subdirs
                            if not (Path(directory) / name).is_symlink())
        for filename in sorted(filenames):
            path = Path(directory) / filename
            if path.is_symlink() or not path.is_file():
                continue
            files_scanned += 1
            record, file_warnings = _classify(path, root)
            warnings.extend('%s: %s' % (path.relative_to(root).as_posix(), item)
                            for item in file_warnings)
            if record:
                if path.suffix.lower() in SUPPORT_EXTENSIONS:
                    support_files_ignored += 1
                else:
                    candidates.append(record)
            else:
                packed = _compressed(path, root)
                if packed:
                    compressed.append(packed)
    candidates.sort(key=lambda item: (-item['score'], item['path'].lower(), item['path']))
    for index, candidate in enumerate(candidates, 1):
        candidate['id'] = index
    return {
        'schema': 1,
        'root': '.',
        'files_scanned': files_scanned,
        'support_files_ignored': support_files_ignored,
        'candidates': candidates,
        'compressed_files': compressed,
        'warnings': sorted(warnings),
        'notice': 'Role hints and scores are heuristic; confirm the actual game binary manually.',
    }


def _write_json(path, report, force=False):
    path = Path(path)
    if path.exists() and not force:
        raise PortInitError('refusing to overwrite report: %s (use --force)' % path)
    path.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(report, indent=2, sort_keys=True) + '\n'
    temporary = path.with_name(path.name + '.tmp')
    temporary.write_text(text, encoding='utf-8')
    temporary.replace(path)


def _display_report(report, root):
    print('Scanned %d files under %s' % (report['files_scanned'], root))
    if report['support_files_ignored']:
        print('Ignored %d files with common driver/support extensions.' %
              report['support_files_ignored'])
    if not report['candidates']:
        print('No MZ-based executable candidates were found.')
    for item in report['candidates']:
        print('%2d  score=%3d  %-21s %-24s %s' %
              (item['id'], item['score'], item['format'], item['role_hint'], item['path']))
        for reason in item['reasons']:
            print('    - %s' % reason)
        if item.get('entry_va') or item.get('entry'):
            print('    entry: %s' % (item.get('entry_va') or item.get('entry')))
        if item.get('imports'):
            print('    imports: %s' % ', '.join(item['imports'][:8]))
        for warning in item['warnings']:
            print('    warning: %s' % warning)
    _display_compressed(report['compressed_files'])
    for warning in report['warnings']:
        print('warning: %s' % warning)
    print(report['notice'])


def _display_compressed(compressed):
    if not compressed:
        return
    executables = sorted((item for item in compressed if item['is_executable']),
                         key=lambda item: (not (item['original_name'] or '').lower().endswith('.exe'),
                                           -item['size'], item['path']))
    print('%d SZDD-compressed files, not among the candidates; %d of them are executables or DLLs%s' %
          (len(compressed), len(executables), ':' if executables else '.'))
    for item in executables:
        print('    %s -> %s, %d bytes' %
              (item['path'], item['original_name'] or 'unknown name', item['size']))
    if executables:
        print('If the game is one of them, unpack it in game/distrib.cfg, for example expand=%s' %
              executables[0]['expand'])
        print('(tools/image/image.py expand FILE unpacks one by hand); `disc:` then finds it by its original name.')


def _prepare_scan(source, out_dir, requested=(), choose=None):
    """Make out_dir and the tree to scan. Returns (out_dir, tree, the installers
    unpacked into it, the installers to choose from when none was)."""
    source = Path(source).expanduser().resolve()
    out_dir = Path(out_dir).expanduser().resolve()
    if out_dir.exists():
        raise PortInitError('output directory already exists: %s' % out_dir)
    installers, alternatives = [], []
    if source.is_dir():
        if requested:
            raise PortInitError('--installer needs a disc image; a directory is scanned as it is')
        out_dir.mkdir(parents=True)
        scan_root = source
    elif source.is_file() and source.suffix.lower() in IMAGE_EXTENSIONS:
        out_dir.mkdir(parents=True)
        scan_root = out_dir / 'prepared'
        cue_dir = out_dir / 'cd'
        try:
            command = [sys.executable, '-I', str(IMAGE_TOOL), 'disc', str(source),
                       '-o', str(cue_dir), '--extract', str(scan_root)]
            result = subprocess.run(command, check=False)
            if result.returncode:
                raise PortInitError('image unpack failed with exit status %d' % result.returncode)
            if requested:
                installers = _requested_installers(scan_root, requested)
            else:
                installers, alternatives = _find_installers(scan_root)
                if alternatives and choose:
                    installers, alternatives = choose(alternatives), []
            _unpack_installers(scan_root, installers)
        except (OSError, EOFError, PortInitError):
            shutil.rmtree(out_dir)
            raise
    else:
        raise PortInitError('input must be a directory or a supported disc image: %s' % source)
    return out_dir, scan_root, installers, alternatives


def _requested_installers(root, requested):
    """The --installer paths as the disc has them, without regard to case."""
    if NO_INSTALLER in requested:
        if len(requested) != 1:
            raise PortInitError('--installer %s excludes the other installers' % NO_INSTALLER)
        return []
    root = Path(root)
    files = {}
    for path in root.rglob('*'):
        if path.is_file() and not path.is_symlink():
            relative = path.relative_to(root).as_posix()
            files[relative.lower()] = relative
    installers = []
    for name in requested:
        found = files.get(name.replace('\\', '/').lower())
        if found is None:
            raise PortInitError('no such installer on the disc: %s' % name)
        installers.append(found)
    return installers


def _find_installers(root):
    """The game's installer payload, preferring the primary InstallShield CAB:
    (paths to unpack, []), or ([], paths) when it takes a person to choose."""
    root = Path(root)
    files = sorted((path for path in root.rglob('*')
                    if path.is_file() and not path.is_symlink()),
                   key=lambda path: path.relative_to(root).as_posix().lower())

    cabinets = [path for path in files if installshield_cab.is_installshield_cab(path)]
    if cabinets:
        data1 = [path for path in cabinets if path.name.lower() == 'data1.cab']
        selected = data1 or cabinets
        return _one_installer(root, selected)

    wise_setups = []
    for path in files:
        if path.suffix.lower() != '.exe' or path.stem.lower() not in ('setup', 'install'):
            continue
        try:
            wise.read(str(path))
        except (IndexError, OSError, struct.error, ValueError):
            continue
        wise_setups.append(path)
    if wise_setups:
        return _one_installer(root, wise_setups)

    archives = []
    for path in files:
        if path.suffix.lower() != '.z':
            continue
        try:
            data = path.read_bytes()
        except OSError:
            continue
        if installshield.MAGIC in data:
            archives.append(path.relative_to(root).as_posix())
    return archives, []


def _one_installer(root, paths):
    names = [path.relative_to(root).as_posix() for path in paths]
    return (names, []) if len(names) == 1 else ([], names)


def _display_installers(alternatives):
    print('Several installers on the disc, none was unpacked:')
    for index, name in enumerate(alternatives, 1):
        print('%2d  %s' % (index, name))


def _choose_installer(alternatives, input_fn=input):
    _display_installers(alternatives)
    answer = input_fn("Select the game's installer (blank for none): ").strip()
    if not answer:
        return []
    if not answer.isdecimal() or not 1 <= int(answer) <= len(alternatives):
        raise PortInitError('invalid installer number: %s' % answer)
    return [alternatives[int(answer) - 1]]


def _refuse_installers(alternatives):
    _display_installers(alternatives)
    raise PortInitError('use --installer PATH (or --installer %s) to choose one' % NO_INSTALLER)


def _unpack_installers(root, installers):
    for installer in installers:
        if any(character.isspace() or character == '#' for character in installer):
            raise PortInitError('installer path cannot be represented in game/distrib.cfg: %s' % installer)
        command = [sys.executable, '-I', str(IMAGE_TOOL), 'installer',
                   str(Path(root) / installer), str(root)]
        result = subprocess.run(command, text=True, capture_output=True, check=False)
        if result.returncode:
            if result.stdout:
                print(result.stdout, file=sys.stderr, end='')
            if result.stderr:
                print(result.stderr, file=sys.stderr, end='')
            raise PortInitError('installer extraction failed for %s (exit status %d)' %
                                (installer, result.returncode))
        print('Prepared installer payload: %s' % installer)


def command_scan(args):
    out_dir, scan_root, installers, alternatives = _prepare_scan(args.input, args.out, args.installer)
    report = scan_directory(scan_root)
    report['source_name'] = Path(args.input).name
    report['scan_root'] = scan_root.relative_to(out_dir).as_posix() if scan_root.is_relative_to(out_dir) else '.'
    if Path(args.input).is_file():
        report['unpacked_installers'] = installers
        report['installer_alternatives'] = alternatives
        if alternatives:
            _display_installers(alternatives)
            print('Scanned the extracted disc files; repeat with a new --out and --installer PATH to unpack one.')
        elif not installers:
            print('No installer payload unpacked; scanned the extracted disc files.')
    report_path = Path(args.json).expanduser().resolve() if args.json else out_dir / 'report.json'
    _write_json(report_path, report, args.force)
    _display_report(report, scan_root)
    print('JSON report: %s' % report_path)
    return 0


def _candidate_map(report):
    return {item['id']: item for item in report['candidates']}


def _main_candidates(report, platform):
    if platform == 'win32':
        return [item for item in report['candidates']
                if item['format'] == 'PE32' and item.get('machine') == 'x86' and not item.get('is_dll')]
    return [item for item in report['candidates'] if item['format'] in ('LE', 'MZ', 'NE')]


def _module_candidates(report, platform):
    if platform == 'win32':
        return [item for item in report['candidates']
                if item['format'] == 'PE32' and item.get('machine') == 'x86' and item.get('is_dll')]
    return [item for item in report['candidates'] if item['format'] in ('LE', 'MZ', 'NE')]


def _choose_one(candidates, label, input_fn=input):
    allowed = {item['id']: item for item in candidates}
    if not allowed:
        raise PortInitError('no supported %s candidates were found' % label)
    answer = input_fn('Select %s candidate ID: ' % label).strip()
    try:
        return allowed[int(answer)]
    except (ValueError, KeyError) as error:
        raise PortInitError('invalid %s candidate ID: %s' % (label, answer)) from error


def _select_candidate(candidate_id, candidates, label):
    available = {item['id']: item for item in candidates}
    try:
        return available[candidate_id]
    except KeyError as error:
        raise PortInitError('candidate %s is not a valid %s for this platform' %
                            (candidate_id, label)) from error


def _default_module_name(candidate):
    stem = Path(candidate['path']).stem.upper()
    name = re.sub(r'[^A-Z0-9_]', '_', stem)
    if not name or not re.match(r'^[A-Z_]', name):
        name = 'MODULE_' + name
    return name


def _parse_module_specs(specs, candidates, label):
    selected = []
    for spec in specs:
        if '=' not in spec:
            raise PortInitError('%s must be NAME=ID: %s' % (label, spec))
        name, candidate_text = spec.split('=', 1)
        name = name.upper()
        if not IDENTIFIER.fullmatch(name) or name == 'GAME_MAIN':
            raise PortInitError('invalid module identifier: %s' % name)
        try:
            candidate_id = int(candidate_text)
        except ValueError as error:
            raise PortInitError('%s candidate ID must be an integer: %s' %
                                (label, candidate_text)) from error
        candidate = _select_candidate(candidate_id, candidates, label)
        selected.append((name, candidate))
    return selected


def _prompt_modules(candidates, label, input_fn=input):
    if not candidates:
        return []
    answer = input_fn('Additional %s candidate IDs (comma-separated, blank for none): ' % label).strip()
    if not answer:
        return []
    selected = []
    seen = set()
    available = {item['id']: item for item in candidates}
    for raw_id in answer.split(','):
        try:
            candidate_id = int(raw_id.strip())
            candidate = available[candidate_id]
        except (ValueError, KeyError) as error:
            raise PortInitError('invalid %s candidate ID: %s' % (label, raw_id.strip())) from error
        if candidate_id in seen:
            raise PortInitError('candidate %d was selected more than once' % candidate_id)
        seen.add(candidate_id)
        suggested = _default_module_name(candidate)
        name = input_fn('Module name for %s [%s]: ' % (candidate['path'], suggested)).strip().upper()
        name = name or suggested
        if not IDENTIFIER.fullmatch(name) or name == 'GAME_MAIN':
            raise PortInitError('invalid module identifier: %s' % name)
        selected.append((name, candidate))
    return selected


def _validate_selections(main, modules):
    names = set()
    paths = {main['path']}
    for name, candidate in modules:
        if name in names:
            raise PortInitError('duplicate module identifier: %s' % name)
        if candidate['path'] in paths:
            raise PortInitError('the same executable was selected more than once: %s' % candidate['path'])
        names.add(name)
        paths.add(candidate['path'])


def _write_module_config(project, platform, main, modules):
    config = project / 'game' / 'game.cfg'
    lines = config.read_text(encoding='utf-8').splitlines()
    lines = [line for line in lines if not line.startswith('input_exe=')]
    lines.append('input_exe=disc:' + main['path'])
    if modules:
        key = 'dll_modules' if platform == 'win32' else 'exe_modules'
        lines.append('%s=%s' % (key, ','.join(name for name, _ in modules)))
        for name, candidate in modules:
            lines.append('input_%s=disc:%s' % (name, candidate['path']))
    config.write_text('\n'.join(lines) + '\n', encoding='utf-8')

    hooks = project / 'game' / 'Game_hooks.h'
    text = hooks.read_text(encoding='utf-8')
    text, replacements = re.subn(
        r'(#define GAME_MAIN_FILENAME )"[^"]*"',
        r'\1"%s"' % Path(main['path']).name,
        text,
        count=1,
    )
    if replacements != 1:
        raise PortInitError('could not update GAME_MAIN_FILENAME in Game_hooks.h')
    hooks.write_text(text, encoding='utf-8')

    for name, candidate in modules:
        module_dir = project / 'game' / 'recomp' / name / 'default'
        module_dir.mkdir(parents=True)
        (module_dir / 'sha256').write_text(candidate['sha256'] + '\n', encoding='ascii')
        (module_dir / 'SR.cfg').write_text(
            '# SR configuration for this original module; add keys only when analysis requires them.\n',
            encoding='ascii',
        )


def _verify_disc_candidates(project, main, modules):
    disc_root = project / 'build' / 'disc'
    for candidate in [main] + [item for _, item in modules]:
        path = disc_root
        for component in candidate['path'].split('/'):
            if not path.is_dir():
                raise PortInitError('disc path is missing: %s' % candidate['path'])
            matches = [entry for entry in path.iterdir()
                       if entry.name.lower() == component.lower()]
            if len(matches) != 1:
                raise PortInitError('could not resolve selected disc file: %s' % candidate['path'])
            path = matches[0]
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        if digest != candidate['sha256']:
            raise PortInitError('disc extraction changed after scanning %s; refusing to write its hash' %
                                candidate['path'])


def _run_new_game(stage, name, platform, image, main, env, installers):
    command = [str(NEW_GAME), str(stage), name, platform,
               '--image', str(image), '--exe', 'disc:' + main['path'],
               '--sdk', str(SDK_ROOT)]
    for installer in installers:
        command.extend(['--unpack', installer])
    if env:
        command.extend(['--env', env])
    result = subprocess.run(command, text=True, capture_output=True, check=False)
    if result.returncode:
        if result.stdout:
            print(result.stdout, file=sys.stderr, end='')
        if result.stderr:
            print(result.stderr, file=sys.stderr, end='')
        raise PortInitError('new_game.sh failed with exit status %d' % result.returncode)


def command_init(args):
    target = Path(args.directory).expanduser().resolve()
    image = Path(args.image).expanduser().resolve()
    if not image.is_file():
        raise PortInitError('disc image not found: %s' % image)
    if target.exists():
        raise PortInitError('destination already exists; refusing to overwrite: %s' % target)
    if not target.parent.is_dir():
        raise PortInitError('destination parent directory does not exist: %s' % target.parent)
    if args.platform == 'win32' and args.exe_module:
        raise PortInitError('--exe-module is DOS-only')
    if args.platform == 'dos' and args.dll:
        raise PortInitError('--dll is Win32-only')

    stage = Path(tempfile.mkdtemp(prefix='.%s-port-init-' % target.name, dir=target.parent))
    umask = os.umask(0o022)
    os.umask(umask)
    stage.chmod(0o777 & ~umask)     # mkdtemp's 0700 would stay with the repository
    moved = False
    try:
        probe_dir = stage / '.probe'
        probe_dir.mkdir()
        interactive = sys.stdin.isatty() and not args.confirm
        _, scan_root, installers, _ = _prepare_scan(
            image, probe_dir / 'scan', args.installer,
            _choose_installer if interactive else _refuse_installers)
        report = scan_directory(scan_root)
        report['unpacked_installers'] = installers
        if not installers:
            print('No installer payload unpacked; scanned the extracted disc files.')
        _display_report(report, scan_root)
        if not report['candidates']:
            raise PortInitError('no executable candidates were found; no project was created')

        main_pool = _main_candidates(report, args.platform)
        if args.main is None:
            if not sys.stdin.isatty():
                raise PortInitError('use --main ID when stdin is not interactive')
            main = _choose_one(main_pool, 'main executable')
        else:
            main = _select_candidate(args.main, main_pool, 'main executable')

        module_pool = _module_candidates(report, args.platform)
        module_pool = [item for item in module_pool if item['id'] != main['id']]
        if args.platform == 'win32':
            modules = _parse_module_specs(args.dll, module_pool, 'DLL')
            if not args.dll and not args.confirm and sys.stdin.isatty():
                modules = _prompt_modules(module_pool, 'game-owned DLL')
        else:
            modules = _parse_module_specs(args.exe_module, module_pool, 'DOS auxiliary EXE')
            if not args.exe_module and not args.confirm and sys.stdin.isatty():
                modules = _prompt_modules(module_pool, 'DOS auxiliary EXE')
        _validate_selections(main, modules)

        print('Selected main: %s (%s, sha256 %s)' %
              (main['path'], main['format'], main['sha256']))
        for name, candidate in modules:
            print('Selected module %s: %s (%s, sha256 %s)' %
                  (name, candidate['path'], candidate['format'], candidate['sha256']))
        if not args.confirm:
            if not sys.stdin.isatty():
                raise PortInitError('use --confirm after specifying all selections in non-interactive mode')
            if input('Create this port skeleton? [y/N] ').strip().lower() not in ('y', 'yes'):
                raise PortInitError('cancelled; no project was created')

        shutil.rmtree(probe_dir)
        _run_new_game(stage, args.name, args.platform, image, main, args.env, installers)
        _verify_disc_candidates(stage, main, modules)
        _write_module_config(stage, args.platform, main, modules)
        report_dir = stage / 'build' / 'port-probe'
        report_dir.mkdir(parents=True, exist_ok=True)
        report['source_name'] = image.name
        report['scan_root'] = 'build/disc'
        _write_json(report_dir / 'report.json', report)

        if target.exists():
            raise PortInitError('destination appeared during initialization; refusing to replace it')
        stage.rename(target)
        moved = True
        print('Created %s' % target)
        print('Next: cd %s && scons stage=input' % target)
        print('Review game/distrib.cfg and the optional configuration checklist in PORTING.md.')
        return 0
    finally:
        if not moved and stage.exists():
            shutil.rmtree(stage)


def build_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)

    scan = commands.add_parser('scan', help='inventory executable candidates in a directory or disc image')
    scan.add_argument('input', help='directory, or a supported disc image')
    scan.add_argument('--out', default='build/port-probe',
                      help='new report/extraction directory (default: build/port-probe)')
    scan.add_argument('--installer', action='append', default=[], metavar='PATH',
                      help='installer payload on the disc to unpack, "none" for no unpacking; repeatable '
                           '(default: the one that is found)')
    scan.add_argument('--json', help='JSON report path (default: <out>/report.json)')
    scan.add_argument('--force', action='store_true', help='allow overwriting only the JSON report file')
    scan.set_defaults(func=command_scan)

    init = commands.add_parser('init', help='create a skeleton after confirming binary selections')
    init.add_argument('directory', help='new, non-existing port repository directory')
    init.add_argument('name', help='lowercase program name')
    init.add_argument('platform', choices=('dos', 'win32'))
    init.add_argument('--image', required=True, help='supported CD disc image')
    init.add_argument('--installer', action='append', default=[], metavar='PATH',
                      help='installer payload on the disc to unpack, "none" for no unpacking; repeatable '
                           '(default: the one that is found)')
    init.add_argument('--main', type=int, help='candidate ID for the main executable')
    init.add_argument('--dll', action='append', default=[], metavar='NAME=ID',
                      help='confirmed Win32 game-owned DLL module; repeatable')
    init.add_argument('--exe-module', action='append', default=[], metavar='NAME=ID',
                      help='confirmed DOS auxiliary executable module; repeatable')
    init.add_argument('--env', help='environment-variable prefix passed to new_game.sh')
    init.add_argument('--confirm', action='store_true',
                      help='explicitly confirm the supplied selections without an interactive prompt')
    init.set_defaults(func=command_init)
    return parser


def main(argv=None):
    args = build_parser().parse_args(argv)
    try:
        return args.func(args)
    except PortInitError as error:
        print('port_init: %s' % error, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
