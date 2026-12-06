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

"""Writes the sources of sr-exec (see sr-exec.sh): the forms of sr-synth/pe_forms.py
that run the same in 64-bit mode (integer and x87), each in a function

  exec_pe.asm   (nasm -f win32, for SR)  fN: the form; pushfd; add esp, 4; ret
                pushfd makes SR calculate every flag the form sets; after an x87
                form fnstsw and fnstcw store the status and control word to xs
  exec_ref.asm  (nasm -f elf64)          ref_N(state *): the registers and the flags
                from the state, the form, back into the state
  exec_forms.h  the table: the text, the flags to compare, the limits of the input

Both sides use the same memory: var and fvar of exec_ref.asm are _data, the data
of the translated program (linked without PIE: every address below 4 GiB).

Usage: pe_exec.py OUTDIR
       pe_exec.py --glue seg01_code.llinc exec_pe.ll ENTRY   (the code of SR, after llasm.py)"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'sr-synth'))
from pe_forms import forms  # noqa: E402

CF, PF, AF, ZF, SF, DF, OF = 0x1, 0x4, 0x10, 0x40, 0x80, 0x400, 0x800
ALL = CF | PF | AF | ZF | SF | DF | OF

# not the same in 64-bit mode (the stack, an instruction 64-bit mode has not,
# a result of the machine)
EXCLUDE = {'push', 'pop', 'pushad', 'popad', 'pushfd', 'popfd', 'enter', 'leave',
           'aaa', 'aas', 'daa', 'das', 'aam', 'aad', 'into', 'bound', 'cpuid', 'rdtsc',
           'xgetbv', 'ud2', 'wait'}
STRING = {'movsb', 'movsw', 'movsd', 'stosb', 'stosw', 'stosd', 'lodsb', 'lodsw', 'lodsd',
          'scasb', 'scasw', 'scasd', 'cmpsb', 'cmpsw', 'cmpsd'}
SHIFT = {'rol': 0, 'ror': 1, 'rcl': 2, 'rcr': 3, 'shl': 4, 'shr': 5, 'sar': 7, 'shld': 8, 'shrd': 9}

# the limits of the input (harness.c: LIM_*)
LIM_DIV, LIM_IDIV, LIM_BTMEM, LIM_STRING, LIM_XLAT, LIM_EAXPTR, LIM_CX8, LIM_SHXD16 = 1, 2, 4, 8, 16, 32, 64, 128
# x87: the class of ST(0) (and ST(1)) and of the rounding control
LIM_FUNIT, LIM_FSMALL, LIM_FPOS, LIM_FTRIG, LIM_FSCALE, LIM_FPREM, LIM_FI16, LIM_FI32, LIM_FRC = \
    0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x8000, 0x10000

# x87 (harness.c: FPU_*, FMEM_*): a form runs on ST(0..2) loaded from the state,
# with the precision control at double, as SR calculates
FPU_ON, FPU_TRANS = 1, 2
FMEM_NONE, FMEM_F32, FMEM_F64, FMEM_I16, FMEM_I32, FMEM_I64, FMEM_BCD, FMEM_EXT, FMEM_CW = range(9)
C0, C1, C2, C3 = 0x100, 0x200, 0x400, 0x4000
# not compared: the result of an approximation (the CPU's and the C library's)
TRANS = {'f2xm1', 'fyl2x', 'fyl2xp1', 'fsin', 'fcos', 'fptan', 'fsincos', 'fpatan',
         'fldpi', 'fldl2e', 'fldl2t', 'fldlg2', 'fldln2'}
COMPARE = {'fcom', 'fcomp', 'fcompp', 'fucom', 'fucomp', 'fucompp', 'ficom', 'ficomp', 'ftst'}
FLIMITS = {'f2xm1': LIM_FUNIT, 'fyl2xp1': LIM_FSMALL, 'fyl2x': LIM_FPOS, 'fsin': LIM_FTRIG,
           'fcos': LIM_FTRIG, 'fptan': LIM_FTRIG, 'fsincos': LIM_FTRIG, 'fscale': LIM_FSCALE,
           'fprem': LIM_FPREM, 'fprem1': LIM_FPREM, 'frndint': LIM_FRC, 'fbstp': LIM_FRC}


def describe_fpu(m, ops):
    """-> (limits, fmem, the condition bits of the status word to compare)"""
    o = ops[0] if ops else ''
    fmem = FMEM_NONE
    limits = FLIMITS.get(m, 0)
    if '[' in o:
        if m in ('fldcw', 'fnstcw'):
            fmem = FMEM_CW
        elif m in ('fbld', 'fbstp'):
            fmem = FMEM_BCD
        elif o.startswith('tword'):
            fmem = FMEM_EXT
        elif m.startswith('fi'):
            fmem = {'word': FMEM_I16, 'dword': FMEM_I32, 'qword': FMEM_I64}[o.split()[0]]
        else:
            fmem = {'dword': FMEM_F32, 'qword': FMEM_F64}.get(o.split()[0], FMEM_NONE)
    if m in ('fist', 'fistp', 'fisttp'):
        limits |= {FMEM_I16: LIM_FI16, FMEM_I32: LIM_FI32}.get(fmem, 0)
        if m != 'fisttp':
            limits |= LIM_FRC
    if m in COMPARE or m in ('fxam', 'fprem', 'fprem1', 'fninit'):
        cond = C0 | C1 | C2 | C3
    elif m in ('fsin', 'fcos', 'fptan', 'fsincos'):
        cond = C2
    else:
        cond = 0
    return limits, fmem, cond


def operand_size(ops):
    o = ops[0] if ops else ''
    if o.startswith('dword') or o in ('eax', 'esi', 'ebx', 'ecx', 'edx', 'edi'):
        return 32
    if o.startswith('word') or o in ('ax', 'si', 'bx', 'cx', 'dx', 'di'):
        return 16
    if o.startswith('byte') or o in ('al', 'ah', 'bl', 'bh', 'cl', 'ch', 'dl', 'dh'):
        return 8
    if o.startswith('qword'):
        return 64
    return 32


# setcc after a form: the flag it reads, and the register byte it writes (reg << 4 | byte),
# so that a byte of an undefined flag is not compared
SETCC = {'setc': 0x1, 'setp': 0x4, 'setz': 0x40, 'sets': 0x80, 'seto': 0x800}
BYTEREG = {'al': 0x00, 'ah': 0x01, 'cl': 0x10, 'ch': 0x11, 'dl': 0x20, 'dh': 0x21, 'bl': 0x30, 'bh': 0x31}


def describe(text):
    """-> None (left out) or (native text, flags, shift kind, count, size, limits,
    setcc readers, fpu, fmem, the condition bits to compare)"""
    first = text.split('\n')[0].strip()
    words = first.split(None, 1)
    prefix = ''
    if words[0] in ('rep', 'repne'):
        prefix = words[0] + ' '
        words = words[1].split(None, 1)
    m = words[0]
    ops = [o.strip() for o in words[1].split(',')] if len(words) > 1 else []
    if m in EXCLUDE:
        return None
    if m.startswith('f'):
        limits, fmem, cond = describe_fpu(m, ops)
        fpu = FPU_ON | (FPU_TRANS if m in TRANS else 0)
        return text, ALL, -1, -1, 0, limits, [], fpu, fmem, cond
    size = operand_size(ops)
    flags, shift, count, limits = ALL, -1, -1, 0

    if m in ('and', 'or', 'xor', 'test'):
        flags = ALL & ~AF
    elif m in ('mul', 'imul'):
        flags = CF | OF | DF
    elif m in ('div', 'idiv'):
        flags = DF
        limits = LIM_DIV if m == 'div' else LIM_IDIV
    elif m in ('bt', 'bts', 'btr', 'btc'):
        flags = CF | ZF | DF
        if ops[0].startswith(('dword', 'word')) and not ops[1].isdigit():
            limits = LIM_BTMEM
    elif m in ('bsf', 'bsr'):
        flags = ZF | DF
    elif m in SHIFT:
        shift = SHIFT[m]
        c = ops[-1]
        count = -1 if c == 'cl' else int(c, 0)
        if m in ('shld', 'shrd') and size == 16:
            limits = LIM_SHXD16
    elif m == 'cmpxchg8b':
        limits = LIM_CX8 | (LIM_EAXPTR if '[eax]' in first else 0)
    elif m == 'xlatb':
        limits = LIM_XLAT

    native = text
    if m in STRING or m == 'xlatb':
        native = prefix + 'a32 ' + m
        limits |= LIM_STRING if m in STRING else 0
    readers = []
    for line in text.split('\n')[1:]:
        w = line.split()
        if len(w) == 2 and w[0] in SETCC and w[1] in BYTEREG:
            readers.append((SETCC[w[0]] << 8) | BYTEREG[w[1]])
    return native, flags, shift, count, size, limits, readers, 0, FMEM_NONE, 0


def glue(llasm, ll, entry):
    """Appends to the module ll (of llasm) exec_call(cpu, N): the procedure of fN,
    found from entry (_start: PUSH loc_return / tcall loc_fN, then the return);
    exec_exit, a procedure that returns, and its address; @_data made visible."""
    procs, name = {}, None
    for line in open(llasm):
        line = line.strip()
        if line.startswith('proc '):
            name = line.split()[1]
            procs[name] = []
        elif name is not None and (line.startswith('PUSH ') or line.startswith('tcall ')):
            procs[name].append(line.split()[1])
    calls, at = [], entry
    while at in procs and len(procs[at]) == 2:
        ret, target = procs[at]
        calls.append(target)
        at = ret
    text = open(ll).read()
    text = text.replace('@_data = private global', '@_data = global', 1)
    g = ['', '; sr-exec']
    g.append('define fastcc void @exec_exit(%_cpu* %cpu) nounwind {\n  ret void\n}')
    g.append('define i32 @exec_exit_address() nounwind {\n'
             '  %a = ptrtoint void(%_cpu*)* @exec_exit to i64\n  %b = trunc i64 %a to i32\n  ret i32 %b\n}')
    g.append('define void @exec_call(%_cpu* %cpu, i32 %n) nounwind {\n'
             '  switch i32 %n, label %done [')
    for i in range(len(calls)):
        g.append('    i32 %d, label %%c%d' % (i, i))
    g.append('  ]')
    for i, c in enumerate(calls):
        g.append('c%d:\n  call fastcc void @%s(%%_cpu* %%cpu) nounwind\n  br label %%done' % (i, c))
    g.append('done:\n  ret void\n}')
    with open(ll, 'w') as f:
        f.write(text + '\n'.join(g) + '\n')
    return len(calls)


def main():
    if sys.argv[1] == '--glue':
        print(glue(sys.argv[2], sys.argv[3], sys.argv[4]))
        return
    out = sys.argv[1]
    table = []
    for text in forms():
        d = describe(text)
        if d is not None:
            table.append((text,) + d)

    with open(os.path.join(out, 'exec_pe.asm'), 'w') as f:
        w = f.write
        w('; generated by pe_exec.py\n')
        w('bits 32\nextern __imp__ExitProcess@4\nglobal _start\nsection .text\n_start:\n')
        for i in range(len(table)):
            w('    call f%d\n' % i)
        w('    push 0\n    call [__imp__ExitProcess@4]\n')
        for i, t in enumerate(table):
            # x87: the status and the control word to xs, through SR's fnstsw and fnstcw
            fx = '    fnstsw word [xs]\n    fnstcw word [xs+2]\n' if t[8] else ''
            w('f%d:\n    %s\n%s    pushfd\n    add esp, 4\n    ret\n' % (i, t[0], fx))
        w('section .data\nvar: times 64 db 0\nfvar: times 16 db 0\nxs: times 16 db 0\n')

    with open(os.path.join(out, 'exec_ref.asm'), 'w') as f:
        w = f.write
        w('; generated by pe_exec.py: ref_N(state *) - eax, ecx, edx, ebx, esp (not used),\n'
          '; ebp, esi, edi, eflags, as _cpu\n')
        w('bits 64\ndefault abs\nextern _data\n%define var _data\n%define fvar _data+64\n'
          '%define xs _data+80\nsection .text\n')
        regs = ['eax', 'ecx', 'edx', 'ebx', None, 'ebp', 'esi', 'edi']
        for i, t in enumerate(table):
            w('global ref_%d\nref_%d:\n' % (i, i))
            w('    push rbx\n    push rbp\n    push r12\n    push r13\n    push r14\n    push r15\n')
            w('    mov r15, rdi\n')
            if t[8]:
                # the state: fcw at 36, ST(0..2) at 40, fnsave at 64
                w('    fninit\n    fldcw [r15+36]\n    fld qword [r15+56]\n    fld qword [r15+48]\n'
                  '    fld qword [r15+40]\n')
            w('    mov r14d, [r15+32]\n    push r14\n    popfq\n')
            for k, r in enumerate(regs):
                if r:
                    w('    mov %s, [r15+%d]\n' % (r, 4 * k))
            w('    %s\n' % t[1])
            if t[8]:
                w('    fnstsw word [xs]\n    fnstcw word [xs+2]\n')
            w('    pushfq\n    pop r14\n    mov [r15+32], r14d\n')
            for k, r in enumerate(regs):
                if r:
                    w('    mov [r15+%d], %s\n' % (4 * k, r))
            if t[8]:
                w('    fnsave [r15+64]\n')
            w('    cld\n    pop r15\n    pop r14\n    pop r13\n    pop r12\n    pop rbp\n    pop rbx\n    ret\n')
        w('section .note.GNU-stack noalloc noexec nowrite progbits\n')

    with open(os.path.join(out, 'exec_forms.h'), 'w') as f:
        w = f.write
        w('/* generated by pe_exec.py */\n')
        for i in range(len(table)):
            w('extern void ref_%d(struct exec_state *);\n' % i)
        w('static const struct exec_form exec_forms[] = {\n')
        for i, t in enumerate(table):
            text = t[0].replace('\n    ', '; ').replace('"', '\\"')
            rd = ', '.join('0x%x' % x for x in t[7] + [0])
            w('    { "%s", ref_%d, 0x%x, %d, %d, %d, 0x%x, { %s }, %d, %d, 0x%x },\n'
              % (text, i, t[2], t[3], t[4], t[5], t[6], rd, t[8], t[9], t[10]))
        w('};\n')
    print(len(table))


if __name__ == '__main__':
    main()
