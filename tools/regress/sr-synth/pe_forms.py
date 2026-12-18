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

"""Writes (to stdout) the nasm source of pe_forms: a Win32 PE with each operand
form of the integer and x87 instructions that SR translates, one instruction per
function, so that SR names every form it cannot translate (in one function, SR
stops at the first). Each function sets all the flags first (cmp), so that an
instruction which reads them (adc, rcl, setcc, cmovcc...) does not read them
from its caller.

Left out, as SR does not translate them: the SSE instructions.

Usage: pe_forms.py > pe_forms.asm   (nasm -f win32, linked as pe_asm)"""

import sys

R32 = ['eax', 'esi']
R16 = ['ax', 'si']
R8 = ['al', 'ah', 'bl', 'bh']
M32 = ['dword [var+ebx*4+4]', 'dword [var]']
M16 = ['word [var+ebx*2]']
M8 = ['byte [var+ebx]']
OPS = {
    'r32': R32, 'r16': R16, 'r8': R8, 'm32': M32, 'm16': M16, 'm8': M8,
    'i8': ['3'], 'i32': ['0x12345'],
}
CC = ['o', 'no', 'b', 'ae', 'z', 'nz', 'be', 'a', 's', 'ns', 'p', 'np', 'l', 'ge', 'le', 'g']


def forms():
    out = []

    def emit(m, *o):
        out.append(m + ' ' + ', '.join(o) if o else m)

    def first(kind):
        return OPS[kind][0]

    # two operands: every pair of register, memory and immediate
    for m in ['add', 'or', 'adc', 'sbb', 'and', 'sub', 'xor', 'cmp', 'test', 'mov', 'xchg']:
        for a, b in [('r32', 'r32'), ('r32', 'm32'), ('m32', 'r32'), ('r32', 'i32'), ('r32', 'i8'),
                     ('m32', 'i32'), ('m32', 'i8'), ('r16', 'r16'), ('r16', 'm16'), ('m16', 'r16'),
                     ('r16', 'i8'), ('m16', 'i8'), ('r8', 'r8'), ('r8', 'm8'), ('m8', 'r8'),
                     ('r8', 'i8'), ('m8', 'i8')]:
            if m == 'xchg' and b.startswith('i'):
                continue
            for x in OPS[a]:
                for y in OPS[b]:
                    if x != y:
                        emit(m, x, y)

    # a register with itself: no operation, of the flags read later only DF is not written in between
    for m in ['or', 'and', 'test']:
        for x in ['eax', 'ax', 'al', 'ah']:
            out.append('%s %s, %s\n    cmp eax, ebx\n    pushfd\n    pop eax' % (m, x, x))

    # shifts and rotations by 1, an immediate and cl
    for m in ['rol', 'ror', 'rcl', 'rcr', 'shl', 'shr', 'sar']:
        for a in ['r32', 'm32', 'r16', 'm16', 'r8', 'm8']:
            for c in ['1', '3', 'cl']:
                emit(m, first(a), c)

    # by cl with the flags read after (a count of 0 keeps them)
    for m in ['rol', 'ror', 'shl', 'shr', 'sar']:
        for a in ['r32', 'm32', 'r16', 'm16', 'r8', 'm8']:
            rd = ['setc dl', 'seto dh'] + ([] if m in ('rol', 'ror') else ['setz cl', 'sets ch', 'setp bl'])
            out.append('\n    '.join(['%s %s, cl' % (m, first(a))] + rd))

    # one operand
    for m in ['inc', 'dec', 'neg', 'not', 'mul', 'imul', 'div', 'idiv', 'push', 'pop']:
        for a in ['r32', 'm32', 'r16', 'm16', 'r8', 'm8']:
            if m in ('push', 'pop') and a in ('r8', 'm8'):
                continue
            emit(m, first(a))

    for m in ['bt', 'bts', 'btr', 'btc']:
        for a, b in [('r32', 'r32'), ('r32', 'i8'), ('m32', 'r32'), ('m32', 'i8'),
                     ('r16', 'r16'), ('r16', 'i8'), ('m16', 'r16'), ('m16', 'i8')]:
            emit(m, first(a), first(b))
    for m in ['bsf', 'bsr']:
        for a, b in [('r32', 'r32'), ('r32', 'm32'), ('r16', 'r16'), ('r16', 'm16')]:
            emit(m, first(a), first(b))
    for m in ['shld', 'shrd']:
        for a, b in [('r32', 'r32'), ('m32', 'r32'), ('r16', 'r16'), ('m16', 'r16')]:
            for c in ['5', 'cl']:
                emit(m, first(a), first(b), c)
    for a, b in [('r32', 'r32'), ('r32', 'm32'), ('r16', 'r16'), ('r16', 'm16')]:
        emit('imul', first(a), first(b))
        for c in ['3', '0x1234']:
            emit('imul', first(a), first(b), c)
    for m in ['movzx', 'movsx']:
        for a, b in [('r32', 'r8'), ('r32', 'm8'), ('r32', 'r16'), ('r32', 'm16'), ('r16', 'r8'), ('r16', 'm8')]:
            emit(m, first(a), first(b))
    for m in ['cmpxchg', 'xadd']:
        for a, b in [('r32', 'r32'), ('m32', 'r32'), ('r16', 'r16'), ('m16', 'r16'), ('r8', 'r8'), ('m8', 'r8')]:
            emit(m, first(a), first(b))
    emit('cmpxchg8b', 'qword [var]')
    emit('cmpxchg8b', 'qword [eax]')
    out.append('cmpxchg8b qword [var]\n    setz dl')
    # ud2 ends the flow: the function's last instruction
    out.append('ud2')
    for cc in CC:
        emit('set' + cc, 'al')
        emit('set' + cc, M8[0])
        emit('cmov' + cc, 'eax', 'esi')
        emit('cmov' + cc, 'eax', M32[0])
        emit('cmov' + cc, 'ax', 'si')
        emit('cmov' + cc, 'ax', M16[0])
    emit('lea', 'eax', M32[0])
    emit('lea', 'ax', M32[0])

    # string instructions, with and without a prefix
    for x in ['movsb', 'movsw', 'movsd', 'stosb', 'stosw', 'stosd', 'lodsb', 'lodsw', 'lodsd',
              'scasb', 'scasw', 'scasd', 'cmpsb', 'cmpsw', 'cmpsd']:
        out.append(x)
        out.append('rep ' + x)
        out.append('repne ' + x)

    for x in ['cbw', 'cwde', 'cwd', 'cdq', 'clc', 'stc', 'cmc', 'cld', 'std', 'lahf', 'sahf',
              'pushfd', 'popfd', 'pushad', 'popad', 'bswap eax', 'xlatb', 'nop', 'cpuid', 'rdtsc',
              'leave', 'enter 8, 0', 'aam', 'aad', 'daa', 'das', 'aaa', 'aas', 'xgetbv']:
        out.append(x)

    # x87
    fm = ['dword [fvar]', 'qword [fvar]']
    for m in ['fadd', 'fsub', 'fsubr', 'fmul', 'fdiv', 'fdivr', 'fcom', 'fcomp']:
        for x in fm:
            emit(m, x)
        emit(m, 'st0', 'st2')
        if m not in ('fcom', 'fcomp'):
            emit(m, 'st2', 'st0')
        emit(m, 'st2')
    for m in ['faddp', 'fsubp', 'fsubrp', 'fmulp', 'fdivp', 'fdivrp']:
        emit(m, 'st2', 'st0')
        out.append(m)
    for m in ['fiadd', 'fisub', 'fisubr', 'fimul', 'fidiv', 'fidivr', 'ficom', 'ficomp', 'fild', 'fist', 'fistp']:
        emit(m, 'dword [fvar]')
        emit(m, 'word [fvar]')
    emit('fild', 'qword [fvar]')
    emit('fistp', 'qword [fvar]')
    for x in ['word [fvar]', 'dword [fvar]', 'qword [fvar]']:
        emit('fisttp', x)
    emit('fbld', 'tword [fvar]')
    emit('fbstp', 'tword [fvar]')
    for m in ['fld', 'fst', 'fstp']:
        for x in fm + ['st2']:
            emit(m, x)
    emit('fld', 'tword [fvar]')
    emit('fstp', 'tword [fvar]')
    for x in ['fxch', 'fxch st2', 'fucom st2', 'fucomp st2', 'fucompp', 'fcompp', 'ftst', 'fxam',
              'fchs', 'fabs', 'fsqrt', 'fsin', 'fcos', 'fsincos', 'fptan', 'fpatan', 'fprem', 'fprem1',
              'frndint', 'fscale', 'f2xm1', 'fyl2x', 'fyl2xp1', 'fld1', 'fldz', 'fldpi', 'fldl2e',
              'fldl2t', 'fldlg2', 'fldln2', 'fninit', 'fnclex', 'wait', 'fnstsw ax', 'fnstsw word [fvar]',
              'fnstcw word [fvar]', 'fldcw word [fvar]', 'ffree st2', 'fdecstp', 'fincstp', 'fnop',
              'fcomi st0, st2', 'fcomip st0, st2', 'fucomi st0, st2', 'fucomip st0, st2']:
        out.append(x)
    for cc in ['b', 'e', 'be', 'u', 'nb', 'ne', 'nbe', 'nu']:
        emit('fcmov' + cc, 'st0', 'st2')
    return out


def main():
    lines = forms()
    w = sys.stdout.write
    w('; generated by pe_forms.py: one instruction form per function\n')
    w('bits 32\nextern __imp__ExitProcess@4\nglobal _start\nsection .text\n_start:\n')
    for i in range(len(lines)):
        w('    call f%d\n' % i)
    w('    push 0\n    call [__imp__ExitProcess@4]\n')
    for i, line in enumerate(lines):
        w('f%d:\n    cmp eax, ebx\n    %s\n    ret\n' % (i, line))
    w('section .data\nvar: times 64 db 0\nfvar: times 16 db 0\n')


if __name__ == '__main__':
    main()
