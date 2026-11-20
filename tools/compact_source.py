#! /usr/bin/env python3
#
# Based on the per-game compact_source*.py scripts of SR.
#
#  Copyright (C) 2016-2026 Roman Pauer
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

# compact_source: compress the data segments of SR's llasm output (SR has one
# output, llasm; --dialect llasm is the only dialect).
#
# Usage:
#   compact_source.py --dialect llasm --module <module> --compact compact_file
#
# Or with environment variables: DIALECT, MODULE, COMPACT
#
# If --compact is given, it is a file with one segment name per line
# (comments '#' allowed). If absent, all files matching seg*.llinc in cwd
# are considered.
#

import os
import sys

DIALECT_LLASM = 'llasm'

def is_comment(line):
    s = line.strip()
    return s == '' or s.startswith('#')

def load_list(path):
    lst = []
    try:
        with open(path, 'rt', encoding='utf-8', errors='replace') as f:
            for line in f:
                s = line.rstrip('\n\r')
                t = s.split('#', 1)[0].strip()
                if t:
                    lst.append(t)
    except Exception:
        pass
    return lst

def find_all_segments(dialect):
    # sorted by name, for a stable order
    return sorted(name for name in os.listdir('.')
                  if name.startswith('seg') and name.endswith('.llinc'))

def compact_segment_llasm(cfile):
    ctmp = cfile + 'tmp'
    try:
        with open(cfile, 'rt', encoding='utf-8', errors='replace') as fin, \
             open(ctmp, 'wt', encoding='utf-8', errors='replace') as fout:
            inum = 0
            crep = ''
            for cline in fin:
                if inum != 0:
                    if cline == crep:
                        inum += 1
                    else:
                        if inum == 1:
                            fout.write(crep)
                        elif crep.strip().startswith('dskip'):
                            if inum == 1:
                                fout.write(crep)
                            else:
                                r = crep.rstrip('\n\r')
                                stripped = r.rstrip('\n\r')
                                pad = r[len(stripped):] if len(r) > len(stripped) else '\n'
                                fout.write('dskip ' + str(inum) + pad)
                        elif inum == 2:
                            fout.write(crep)
                            fout.write(crep)
                        else:
                            r = crep.rstrip('\n\r')
                            stripped = r.rstrip('\n\r')
                            pad = r[len(stripped):] if len(r) > len(stripped) else '\n'
                            fout.write(stripped + ' dup ' + str(inum) + pad)
                        inum = 0
                if inum == 0:
                    s = cline.strip()
                    if s.startswith('db '):
                        inum = 1
                        crep = cline
                        continue
                    if s.strip() == 'dskip 1':
                        inum = 1
                        crep = cline
                        continue
                    fout.write(cline)
            if inum != 0:
                if inum == 1:
                    fout.write(crep)
                elif crep.strip().startswith('dskip'):
                    r = crep.rstrip('\n\r')
                    stripped = r.rstrip('\n\r')
                    pad = r[len(stripped):] if len(r) > len(stripped) else '\n'
                    fout.write('dskip ' + str(inum) + pad)
                else:
                    r = crep.rstrip('\n\r')
                    stripped = r.rstrip('\n\r')
                    pad = r[len(stripped):] if len(r) > len(stripped) else '\n'
                    fout.write(stripped + ' dup ' + str(inum) + pad)
    except Exception:
        try:
            os.remove(ctmp)
        except:
            pass
        return False
    try:
        os.remove(cfile)
        os.rename(ctmp, cfile)
    except Exception:
        return False
    return True

def compact_segment(cfile, dialect):
    return compact_segment_llasm(cfile)

def parse_args(argv):
    import getopt
    try:
        opts, args = getopt.getopt(argv[1:], 'h', ['help', 'dialect=', 'module=', 'compact=', 'list='])
    except getopt.GetoptError:
        usage()
        sys.exit(2)
    dialect = os.environ.get('DIALECT', DIALECT_LLASM)
    module = os.environ.get('MODULE', '')
    compact_list = os.environ.get('COMPACT', '')
    for o, a in opts:
        if o in ('-h', '--help'):
            usage()
            sys.exit(0)
        if o == '--dialect':
            dialect = a
        if o == '--module':
            module = a
        if o == '--compact' or o == '--list':
            compact_list = a
    # normalize
    dialect = dialect.lower()
    if dialect != DIALECT_LLASM:
        sys.exit('compact_source.py: --dialect %s: the one dialect is llasm' % dialect)
    return dialect, module, compact_list

def usage():
    print('Usage: compact_source.py [--dialect llasm] [--module NAME] [--compact FILE]')

def main(argv):
    dialect, module, compact_list = parse_args(argv)
    if module:
        try:
            os.rename(os.path.join('.', module + '.asm'), os.path.join('.', module + '.llasm'))
        except Exception:
            pass
    segments = []
    if compact_list and os.path.exists(compact_list):
        segments = load_list(compact_list)
    if not segments:
        segments = find_all_segments(dialect)
    for s in segments:
        if os.path.exists(s):
            compact_segment(s, dialect)
    return 0

if __name__ == '__main__':
    sys.exit(main(sys.argv))
