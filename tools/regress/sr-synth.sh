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

# SR on small synthetic executables built here from source (sr-synth/), from
# given SR commits: one hash of the output per commit and input, and whether the
# output goes through the SDK's own llasm pipeline (llasm.py, opt, llc), as a
# game's build does it. Unlike sr-regression.sh it needs no game images, so it
# can run anywhere; the inputs hold the instruction forms SR has got wrong
# before (fixups, movzx/movsx with a 16-bit destination, writes to an absolute
# address from each kind of register, jump tables, cmovcc, div by a memory byte,
# setcc of OF and PF, cmpxchg and xadd, fcomi and fcmovcc).
#
#   sr-synth.sh WORKDIR [COMMIT...]     (default: HEAD of the SR checkout)
#
# COMMIT is anything `git rev-parse` takes in the SR checkout, or `@worktree`:
# the checkout as it is on disk, with uncommitted changes (it is copied, the
# checkout is not touched). Only commits of the one tree (SR.exe reading DOS
# and Windows executables, llasm output) are supported.
#
# Environment:
#   SR_REPO    the SR checkout (default: SR/ of the SR-SDK this script is in)
#   SR_JOBS    jobs of the SR builds (default 8)
#   SR_ONLY    only the inputs whose name matches this grep pattern
#   LLVM_SUFFIX  suffix of opt/llc (e.g. -18), as SR-SDK's build takes it
#
# Inputs (an input whose tools are missing is skipped, with a message):
#   pe_asm   nasm + i686-w64-mingw32-gcc: sr-synth/pe_asm.asm
#   pe_watcom  the same tools: sr-synth/pe_watcom.asm (Watcom's PC-get call, cmp
#            of an import's slot); sr-synth/check_watcom.py checks the output
#   pe_c     i686-w64-mingw32-gcc: sr-synth/pe_c.c
#   pe_forms python3 + nasm + i686-w64-mingw32-gcc: the source written by
#            sr-synth/pe_forms.py, every operand form of the integer and x87
#            instructions, one per function (SR fails on any it cannot translate)
#   mz16     nasm: sr-synth/mz16.asm
#   mz16u    nasm: sr-synth/mz16u.asm, a real-mode program that goes to the
#            unreal mode, with sr-synth/mz16u.cfg (real_mode_unreal)
#   le32     nasm: sr-synth/le32.asm, an LE of DOS/4G (the header by hand)
#   ne16     nasm: sr-synth/ne16.asm, an NE of Borland's RTM (the header by hand)
# An input's sr-synth/NAME.cfg, when there is one, is SR's SR.cfg for it, and a PE's
# sr-synth/NAME.replacements its instruction_replacements.sci (ENTRY stands for the
# entry point). SR runs with malloc'ed memory full of garbage (glibc's perturb), so
# that a field it forgets to set does not pass by luck.
#
# Output: one line per commit and input:
#   COMMIT <TAB> INPUT <TAB> HASH <TAB> LLVM
# HASH is over the generated .llasm/.llinc files ("SR failed (rc N)" if SR
# fails); LLVM is "ok", or the first step that failed (llasm.py, opt, llc, or the
# input's own check).
# The outputs, SR's messages and the pipeline's logs are in
# WORKDIR/out-COMMIT/INPUT/. With two or more commits, each input's output is
# compared with the first commit's: "same" or "CHANGED", with the diff in
# WORKDIR/diff-FIRST-COMMIT-INPUT.txt.
# Exit status: 1 if any SR run or LLVM pipeline failed or any output changed.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$(cd "$HERE/../.." && pwd)"
SRC="$HERE/sr-synth"
SR_REPO="${SR_REPO:-$SDK/SR}"
SR_JOBS="${SR_JOBS:-8}"
OPT="opt$LLVM_SUFFIX"
LLC="llc$LLVM_SUFFIX"
WORK="$1"; shift || true
[ -n "$WORK" ] || { echo "usage: $0 WORKDIR [COMMIT...]" >&2; exit 2; }
[ $# -gt 0 ] || set -- HEAD
mkdir -p "$WORK"
WORK="$(cd "$WORK" && pwd)"

have() { command -v "$1" >/dev/null 2>&1; }

# --- the inputs -------------------------------------------------------------
# each: $WORK/in/NAME.exe, NAME.kind (win32, le32 or real16) and, for a PE,
# NAME.sci (the entry point: SR starts a PE only from code_entry_points.sci)

pe_entry() {    # PE -> loc_<ImageBase + AddressOfEntryPoint>
    python3 - "$1" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
entry, = struct.unpack_from('<I', d, pe + 24 + 16)
base, = struct.unpack_from('<I', d, pe + 24 + 28)
print('loc_%X' % (base + entry))
PY
}

IN="$WORK/in"
rm -rf "$IN"; mkdir -p "$IN"
INPUTS=""
add_input() {   # NAME KIND
    [ -z "$SR_ONLY" ] || echo "$1" | grep -Eq -- "$SR_ONLY" || return 0
    echo "$2" > "$IN/$1.kind"
    [ ! -f "$SRC/$1.cfg" ] || cp "$SRC/$1.cfg" "$IN/$1.cfg"
    [ "$2" != win32 ] || pe_entry "$IN/$1.exe" > "$IN/$1.sci"
    [ ! -f "$SRC/$1.replacements" ] ||
        sed "s/ENTRY/$(cat "$IN/$1.sci")/" "$SRC/$1.replacements" > "$IN/$1.replacements"
    INPUTS="$INPUTS $1"
}
MINGW=i686-w64-mingw32-gcc
if have nasm && have $MINGW; then
    nasm -f win32 -o "$IN/pe_asm.obj" "$SRC/pe_asm.asm"
    $MINGW -nostdlib -e _start -Wl,--dynamicbase -o "$IN/pe_asm.exe" "$IN/pe_asm.obj" -lkernel32
    add_input pe_asm win32
    nasm -f win32 -o "$IN/pe_watcom.obj" "$SRC/pe_watcom.asm"
    $MINGW -nostdlib -e _start -Wl,--dynamicbase -o "$IN/pe_watcom.exe" "$IN/pe_watcom.obj" -lkernel32
    add_input pe_watcom win32
else
    echo "pe_asm, pe_watcom: skipped (needs nasm and $MINGW)" >&2
fi
if have python3 && have nasm && have $MINGW; then
    python3 "$SRC/pe_forms.py" > "$IN/pe_forms.asm"
    nasm -f win32 -o "$IN/pe_forms.obj" "$IN/pe_forms.asm"
    $MINGW -nostdlib -e _start -Wl,--dynamicbase -o "$IN/pe_forms.exe" "$IN/pe_forms.obj" -lkernel32
    add_input pe_forms win32
else
    echo "pe_forms: skipped (needs python3, nasm and $MINGW)" >&2
fi
if have $MINGW; then
    # -O2 -march=i686: cmovcc, as a Win32 game's compiler makes code
    $MINGW -O2 -march=i686 -fno-pic -fno-builtin -nostdlib -e _start -Wl,--dynamicbase \
        -o "$IN/pe_c.exe" "$SRC/pe_c.c" -lkernel32
    add_input pe_c win32
else
    echo "pe_c: skipped (needs $MINGW)" >&2
fi
if have nasm; then
    nasm -f bin -o "$IN/mz16.exe" "$SRC/mz16.asm"
    add_input mz16 real16
    nasm -f bin -o "$IN/mz16u.exe" "$SRC/mz16u.asm"
    add_input mz16u real16
    nasm -f bin -o "$IN/le32.exe" "$SRC/le32.asm"
    add_input le32 le32
    # an NE goes through the real-mode translator, with the selectors of its LDT
    nasm -f bin -o "$IN/ne16.exe" "$SRC/ne16.asm"
    add_input ne16 real16
else
    echo "mz16, mz16u, le32, ne16: skipped (needs nasm)" >&2
fi
[ -n "$INPUTS" ] || { echo "$0: no input could be built" >&2; exit 2; }

# --- SR ---------------------------------------------------------------------

checkout_tree() {   # COMMIT -> prints the tree path
    case "$1" in
        @worktree)
            tree="$WORK/sr-worktree"
            rm -rf "$tree"; mkdir -p "$tree"
            cp -a "$SR_REPO/SR" "$tree/"
            ;;
        *)
            rev=$(git -C "$SR_REPO" rev-parse --short "$1")
            tree="$WORK/sr-$rev"
            if [ ! -x "$tree/SR/SR.exe" ]; then
                rm -rf "$tree"; mkdir -p "$tree"
                git -C "$SR_REPO" archive "$rev" SR | tar -x -C "$tree"
            fi
            ;;
    esac
    echo "$tree"
}

build_sr() {    # TREE -> $TREE/SR/SR.exe
    [ -x "$1/SR/SR.exe" ] && [ "${1##*/}" != sr-worktree ] && return 0
    ( cd "$1/SR" && scons -Q -j"$SR_JOBS" > ../build.log 2>&1 )
}

llvm_check() {  # DIR NAME KIND -> prints ok or the step that failed
    case "$3" in
        win32)  rt="$SDK/runtime/core/llasm $SDK/runtime/win32/llasm $SDK/runtime/win32/winapi/llasm" ;;
        le32|real16) rt="$SDK/runtime/core/llasm $SDK/runtime/dos/llasm" ;;
    esac
    inc=""
    for dir in $rt; do [ ! -d "$dir" ] || inc="$inc -I $dir"; done
    # as SR-SDK's scons/game.py and llasm.SConscript: the game's llasm dir first (here
    # the output and sr-synth/llinc/KIND, the extern.llinc a game would have), then the
    # runtime's, then SR's llasm-support
    # shellcheck disable=SC2086
    python3 "$SDK/llasm/llasm.py" "$1/$2.llasm" -O -m64 -inline-idiv -pic -ptrofs \
        -I "$1" -I "$SRC/llinc/$3" $inc -I "$4/SR/llasm-support" \
        > "$1/$2.ll" 2> "$1/llasm.log" || { echo llasm.py; return; }
    "$OPT" -O3 -o "$1/$2.bc" "$1/$2.ll" > "$1/opt.log" 2>&1 || { echo opt; return; }
    "$LLC" -O=3 -filetype=obj -mtriple=x86_64-unknown-linux-gnu --relocation-model=pic \
        -o "$1/$2.o" "$1/$2.bc" > "$1/llc.log" 2>&1 || { echo llc; return; }
    echo ok
}

fail=0
first=""
for commit in "$@"; do
    label=$(echo "$commit" | tr '/@' '__')
    tree=$(checkout_tree "$commit")
    build_sr "$tree" || { echo "$commit: SR build failed, see $tree/build.log" >&2; exit 1; }
    out="$WORK/out-$label"
    rm -rf "$out"
    for name in $INPUTS; do
        d="$out/$name"; mkdir -p "$d"
        kind=$(cat "$IN/$name.kind")
        [ ! -f "$IN/$name.sci" ] || cp "$IN/$name.sci" "$d/code_entry_points.sci"
        [ ! -f "$IN/$name.cfg" ] || cp "$IN/$name.cfg" "$d/SR.cfg"
        [ ! -f "$IN/$name.replacements" ] || cp "$IN/$name.replacements" "$d/instruction_replacements.sci"
        rc=0
        ( cd "$d" && GLIBC_TUNABLES=glibc.malloc.perturb=165 "$tree/SR/SR.exe" "$IN/$name.exe" "$name.llasm" > sr.out 2> sr.err ) || rc=$?
        rm -f "$d/code_entry_points.sci" "$d/SR.cfg" "$d/instruction_replacements.sci"
        # SR's messages carry the time: drop it, so that they can be compared
        sed -i 's/^20[0-9-]* [0-9:.]*: //' "$d/sr.err"
        if [ $rc -ne 0 ] || [ ! -f "$d/$name.llasm" ]; then
            hash="SR failed (rc $rc)"; llvm="-"; fail=1
        else
            hash=$(cd "$d" && cat $(ls *.llasm *.llinc 2>/dev/null | sort) | sha256sum | cut -c1-16)
            llvm=$(llvm_check "$d" "$name" "$kind" "$tree")
            if [ "$llvm" = ok ] && [ -f "$SRC/check_${name#pe_}.py" ]; then
                python3 "$SRC/check_${name#pe_}.py" "$d" || llvm="check failed"
            fi
            [ "$llvm" = ok ] || fail=1
        fi
        printf '%s\t%s\t%s\t%s\n' "$commit" "$name" "$hash" "$llvm"
    done
    if [ -z "$first" ]; then
        first="$label"
    else
        for name in $INPUTS; do
            df="$WORK/diff-$first-$label-$name.txt"
            if diff -r -x '*.ll' -x '*.bc' -x '*.o' -x '*.log' \
                    "$WORK/out-$first/$name" "$out/$name" > "$df"; then
                rm -f "$df"
                printf '%s\t%s\tsame as %s\n' "$commit" "$name" "$first"
            else
                printf '%s\t%s\tCHANGED vs %s: %s\n' "$commit" "$name" "$first" "$df"
                fail=1
            fi
        done
    fi
done
exit $fail
