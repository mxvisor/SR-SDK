#!/bin/sh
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
# sr-exec: runs the code SR translates. Every integer and x87 form of
# sr-synth/pe_forms.py that runs the same in 64-bit mode (sr-exec/pe_exec.py) is run
# by this CPU and as SR translated it, from the same random registers, flags, memory
# and x87 stack; the registers, the flags the form defines, the memory and the x87
# state (TOP, the registers in use, the control word, the defined condition bits)
# must come out the same.
#
#   sr-exec.sh WORK [SR.exe [ITERATIONS [SEED]]]
#
# SR.exe: the SDK's SR/SR/SR.exe by default. The translation is built as a game's
# (llasm.py -O -m64 -inline-idiv -pic -ptrofs, opt -O3, llc) and linked without PIE
# with sr-exec/harness.c and SR's llasm-support. Needs python3, nasm, MinGW
# (i686-w64-mingw32-gcc), opt, llc and gcc of an x86-64 host. Exit status 1 when a
# form differs (its inputs and the differences are printed).
#
# Environment: LLASM_FLAGS - more options of llasm.py (e.g. -inline-float: x87 as
# LLVM IR in place of the calls of llasm_float.c); LLVM_SUFFIX - of opt and llc.

set -e

SDK=$(cd "$(dirname "$0")/../.." && pwd)
SRC="$SDK/tools/regress/sr-exec"
WORK=${1:?usage: sr-exec.sh WORK [SR.exe [ITERATIONS [SEED]]]}
SR_EXE=${2:-$SDK/SR/SR/SR.exe}
ITERATIONS=${3:-2000}
SEED=${4:-1}
OPT="opt$LLVM_SUFFIX"
LLC="llc$LLVM_SUFFIX"
SUPPORT="$SDK/SR/SR/llasm-support"

mkdir -p "$WORK"
WORK=$(cd "$WORK" && pwd)
SR_EXE=$(cd "$(dirname "$SR_EXE")" && pwd)/$(basename "$SR_EXE")
cd "$WORK"

n=$(python3 "$SRC/pe_exec.py" .)
nasm -f win32 -o exec_pe.obj exec_pe.asm
i686-w64-mingw32-gcc -nostdlib -e _start -Wl,--dynamicbase -o exec_pe.exe exec_pe.obj -lkernel32
# loc_ of the entry point of a PE
pe_entry() {
    python3 - "$1" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
entry, = struct.unpack_from('<I', d, pe + 24 + 16)
base, = struct.unpack_from('<I', d, pe + 24 + 28)
print('loc_%X' % (base + entry))
PY
}
entry=$(pe_entry exec_pe.exe)
echo "$entry" > code_entry_points.sci
rm -f exec_pe.llasm seg*.llinc
"$SR_EXE" exec_pe.exe exec_pe.llasm > sr.out 2> sr.err || { echo "SR failed, see $WORK/sr.err" >&2; exit 2; }

inc=""
for dir in "$SDK/runtime/core/llasm" "$SDK/runtime/win32/llasm" "$SDK/runtime/win32/winapi/llasm"; do
    [ ! -d "$dir" ] || inc="$inc -I $dir"
done
# shellcheck disable=SC2086
python3 "$SDK/llasm/llasm.py" exec_pe.llasm -O -m64 -inline-idiv -pic -ptrofs $LLASM_FLAGS \
    -I . -I "$SDK/tools/regress/sr-synth/llinc/win32" $inc -I "$SUPPORT" \
    > exec_pe.ll 2> llasm.log || { echo "llasm.py failed, see $WORK/llasm.log" >&2; exit 2; }
calls=$(python3 "$SRC/pe_exec.py" --glue seg01_code.llinc exec_pe.ll "$entry")
[ "$calls" = "$n" ] || { echo "the procedures of $calls forms found, $n written" >&2; exit 2; }

# ExitProcess of _start (not run)
cat > exec_stubs.ll <<'LL'
%_cpu = type { i32, i32, i32, i32, i32, i32, i32, i32, i32, i32, i32, i32, [8 x double], i64 }
define hidden fastcc void @ExitProcess(%_cpu* %cpu) nounwind {
  ret void
}
LL
"$OPT" -O3 -o exec_pe.bc exec_pe.ll
"$LLC" -O=3 -filetype=obj -mtriple=x86_64-unknown-linux-gnu --relocation-model=static -o exec_pe.o exec_pe.bc
"$LLC" -O=2 -filetype=obj -mtriple=x86_64-unknown-linux-gnu --relocation-model=static -o exec_stubs.o exec_stubs.ll
nasm -f elf64 -o exec_ref.o exec_ref.asm
# llasm-support is C++ with PTROFS_64BIT (as a game builds it)
for c in llasm_float llasm_divide llasm_int llasm_pushx llasm_movs llasm_stos llasm_scas llasm_cmps llasm_mmx; do
    g++ -x c++ -O1 -DPTROFS_64BIT -I "$SUPPORT" -c -o "support_$c.o" "$SUPPORT/$c.c"
done
gcc -O1 -no-pie -I . -o sr-exec "$SRC/harness.c" exec_pe.o exec_stubs.o exec_ref.o support_*.o -lstdc++ -lm
status=0
./sr-exec "$ITERATIONS" "$SEED" || status=1

# the flow test (sr-exec/flow.asm, flow.c): flags across calls, jump tables in code
nasm -f win32 -o flow.obj "$SRC/flow.asm"
i686-w64-mingw32-gcc -nostdlib -e _start -Wl,--dynamicbase -o flow.exe flow.obj -lkernel32
entry=$(pe_entry flow.exe)
echo "$entry" > code_entry_points.sci
rm -f flow.llasm seg*.llinc
"$SR_EXE" flow.exe flow.llasm > sr-flow.out 2> sr-flow.err || { echo "SR failed on flow.exe, see $WORK/sr-flow.err" >&2; exit 2; }
# shellcheck disable=SC2086
python3 "$SDK/llasm/llasm.py" flow.llasm -O -m64 -inline-idiv -pic -ptrofs $LLASM_FLAGS \
    -I . -I "$SDK/tools/regress/sr-synth/llinc/win32" $inc -I "$SUPPORT" \
    > flow.ll 2> llasm-flow.log || { echo "llasm.py failed, see $WORK/llasm-flow.log" >&2; exit 2; }
python3 "$SRC/pe_exec.py" --glue seg01_code.llinc flow.ll "$entry" > /dev/null
"$OPT" -O3 -o flow.bc flow.ll
"$LLC" -O=3 -filetype=obj -mtriple=x86_64-unknown-linux-gnu --relocation-model=static -o flow.o flow.bc
gcc -O1 -no-pie -o sr-flow "$SRC/flow.c" flow.o exec_stubs.o
./sr-flow || status=1
exit $status
