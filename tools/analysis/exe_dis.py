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

"""The instructions around an address of a PE, LE or real-mode MZ executable,
at the addresses SR uses (loc_<address> of an error, of a .sci file, of a crash).

usage: exe_dis.py [--seg SEG] GAME.EXE ADDR [BEFORE [AFTER]]     (hex; 0x20 and 0x40 bytes)

The bytes before ADDR are decoded from the first start that lands on ADDR
itself, so the line of ADDR (marked >) is an instruction boundary.

An MZ is 16-bit code, loaded at the segment SEG: real_mode_load_segment of the
game's SR.cfg, 1020 (SR's default) without --seg. ADDR is linear, or CS:IP as
the log has it; with CS:IP each line has its IP too, and a jump over 32K gets
its right target. The targets of jumps and calls are linear, as in loc_<address>.
"""

import argparse
import os
import sys

from capstone import Cs, CS_ARCH_X86, CS_GRP_BRANCH_RELATIVE, CS_MODE_16, CS_MODE_32
from capstone.x86 import X86_INS_LCALL, X86_INS_LJMP, X86_OP_IMM

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from exe_image import load


# Capstone names these two by their 32-bit forms in 16-bit code too
NAMES16 = {b'\x98': 'cbw', b'\x99': 'cwd'}


def operands16(i, cs, img):
    """the operands of a 16-bit instruction, the target of a near branch linear.
    Without CS it is the one within 32K, or 64K from it if that is not in the image."""
    if i.id == 0:       # data (skipdata)
        return i.op_str
    if i.group(CS_GRP_BRANCH_RELATIVE):
        distance = (i.operands[0].imm - i.address) & 0xFFFF
        if cs is not None:
            return '0x%x' % (cs * 16 + ((i.address - cs * 16 + distance) & 0xFFFF))
        near = i.address + (distance ^ 0x8000) - 0x8000
        far = near + (0x10000 if near < i.address else -0x10000)
        short = abs(near - i.address) < 0x100
        return '0x%x' % (near if short or img.bytes_at(near, 1) or not img.bytes_at(far, 1) else far)
    if i.id in (X86_INS_LCALL, X86_INS_LJMP) and i.operands[0].type == X86_OP_IMM:
        segment, offset = (o.imm & 0xFFFF for o in i.operands)
        return '%s  ; 0x%x' % (i.op_str, segment * 16 + offset)
    return i.op_str


def main(argv):
    number = lambda s: int(s, 16)
    ap = argparse.ArgumentParser(usage=__doc__.split('usage: ')[1].split('  ')[0], add_help=False)
    ap.add_argument('-h', '--help', action='store_true')
    ap.add_argument('--seg', type=number, default=0x1020)
    ap.add_argument('exe', nargs='?')
    ap.add_argument('addr', nargs='?')
    ap.add_argument('before', nargs='?', type=number, default=0x20)
    ap.add_argument('after', nargs='?', type=number, default=0x40)
    args = ap.parse_args(argv)
    if args.help or args.addr is None:
        sys.exit(__doc__)
    try:
        img = load(args.exe, args.seg)
    except ValueError as e:
        sys.exit(str(e))
    cs = None
    if ':' in args.addr:
        if img.bits != 16:
            sys.exit('%s: CS:IP is for a real-mode MZ' % args.addr)
        cs, ip = map(number, args.addr.split(':'))
        addr = cs * 16 + ip
    else:
        addr = number(args.addr)
    if not img.bytes_at(addr, 1):
        sys.exit('%X: not in the image' % addr)
    md = Cs(CS_ARCH_X86, CS_MODE_16 if img.bits == 16 else CS_MODE_32)
    md.detail = img.bits == 16
    start = addr
    for s in range(addr - args.before, addr):
        a = s
        for i in md.disasm(img.bytes_at(s, addr - s), s):
            a = i.address + i.size
        if a == addr:
            start = s
            break
    md.skipdata = True
    for i in md.disasm(img.bytes_at(start, addr - start + args.after + 15), start):
        if i.address >= addr + args.after:
            break
        ip = '' if cs is None else ' %04X:%04X' % (cs, (i.address - cs * 16) & 0xFFFF)
        name, operands = i.mnemonic, i.op_str
        if img.bits == 16:
            name, operands = NAMES16.get(bytes(i.bytes), name), operands16(i, cs, img)
        print('%s%08X%s  %-20s %s %s' % ('>' if i.address == addr else ' ', i.address, ip, i.bytes.hex(), name, operands))


if __name__ == '__main__':
    main(sys.argv[1:])
