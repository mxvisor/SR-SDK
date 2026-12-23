# tools/analysis

Tools for the work on a game's SR input (not part of the build). They take the
paths of the game's files as arguments.

| File | What it does |
|---|---|
| `leparse.py` | LE (DOS4GW) header, object table, address map; an executable bound to DOS/4G (the extender before the program) is read from the program's own MZ |
| `neparse.py` | NE (Borland RTM / DPMI16, Win16) header, segments, imports with KERNEL names, entry table, relocations (`--relocs`, chains followed), `--json`; `NeImage` for scripts |
| `lefixups.py` | the LE fixup records, by target range |
| `sr_cov.py`, `sr_iterate.py` | code that SR still emits as data: candidates for `fixup_interpret_as_code.sci`, iterated until stable (`--exe NAME` names the game's executable) |
| `sr_llcode.py` | a DOS game's SR input grown from SR's llasm output (run in a `-recomp` directory; it runs scons itself): `candidates` (code SR wrote as `dlabel` whose address the program takes), `add FILE` (one label at a time: SR's "unknown flags on start of region" answered in `instruction_flags.sci`, a label that SR or `llasm.py` rejects dropped), `bisect` (the lines of `fixup_interpret_as_code.sci` SR or `llasm.py` fails on), `grow` (the three until nothing new), `flags` (the flags after a call that a callee returns: `loc_<return>,0x00,<mask>` lines until SR passes); `--target NAME` takes the SR input of `game-NAME/` |
| `sr_codecheck.py` | checks `fixup_interpret_as_code.sci` against SR's output: a label that the x86 reads or writes as memory (`[reg+loc_X]`, not `lea`) is a table, not code (error, exit 1); one with no jump, call or address of it is a warning. Run in a `-recomp` directory after `scons stage=gen` |
| `pe_relocations.py` | PE base relocations rebuilt with Capstone for an executable that has none (`relocations.csv` of SR, for a PE); `--sci DIR` also writes the code, no-code and displaced-label lists SR needs for tables in code (SR finds the displaced labels of a fixup inside an instruction before a table, or at an instruction after a table that an indexed operand reads, by itself: a line is needed only for a table it does not see) |
| `sr_cover.py` | the same for a PE: grows `fixup_interpret_as_code.sci` from the code addresses the executable's relocations point at (`--repo`, `--module`, `--variant`; run in a `-recomp` directory) |
| `retflags.py` | rets whose flags a caller reads after the call, from SR's `seg01_code.llinc` (of a PE or an LE executable): `instruction_flags.sci` lines (direct calls only; the scan after a call stops at the next call). A ret right after `stc`/`clc` needs no line for an LE. On stderr: the indirect calls (`call [esi+0x36]`) whose return point reads the flags; their targets need lines it cannot give (find them from `mov [reg+N], loc_X`, the fixups or a trace) |
| `pe_codeptrs.py` | for a PE with base relocations: which addresses in code stored by `mov dword [mem], imm32` are code and which data (for a PE, SR takes two adjacent relocations for a table of code addresses, and misses a routine stored into a structure or onto the stack); `--sci DIR` adds them to the two fixup lists, `--data-var` names a variable that holds data addresses too, `--near ADDR` lists the relocation targets below the address of an SR error |
| `pe_callflags.py` | `instruction_flags.sci` from the executable alone: every call site whose flags are read after the call and every ret of its callees (also the calls in tail position), for code that returns its results in the flags throughout; `retflags.py` sees only what SR has decoded |
| `pe_imports.py`, `pe_exports.py`, `pe_callargs.py` | PE32 imports (dll, name, IAT slot, argc), DLL exports with the `ret N` of each, and the arg count of the import calls from the call sites |
| `pe_symbols.py` | the COFF symbol table a PE kept (names of functions and variables) |
| `exe_dis.py` | the instructions around an address of a PE, an LE or a real-mode MZ (the `loc_` of an error, a `.sci` line, a crash); an MZ is loaded at `--seg SEG` (`real_mode_load_segment` of `SR.cfg`, 1020 without it), its address is linear or `CS:IP`, as the log gives it |
| `exe_match.py` | the functions of one executable found in another by their shape (masked addresses): the C library, the Miles AIL or the extender's code of a game already ported, in a new one |
| `exe_image.py` | the PE/LE/MZ loader of the tools above (module; an MZ only for a tool that names a segment: the others read 32-bit code); finds the LE of an executable bound to DOS/4G (its BW blocks) |
| `sr_gdb.sh` | SR that crashes on a game's input: an `-O0 -g` build of the game's copy under gdb on the game's inputs, with the backtrace |
| `udump.c` | decodes a raw section with the udis86 build SR uses (build line in the header) |

`tools/gen_import_shim.py` (the import shim) is in `tools/`. SR passes the flags between regions itself; a game's `instruction_flags.sci` keeps only what it cannot derive (the targets of a jump through a register, `mov eax, [table+ecx*4]` / `jmp eax`; flags a callee leaves through an indirect call). The cases of a switch, `jmp [table+ecx*4]` with the table in the data or in the code (also indexed from 1 or from its end), get the flags from the instructions before the jump.
Game-specific scripts (object tables of one executable and so on) stay in the game's `research/`.

Traps met so far:
- SR and `llasm.py` accept data that decodes (a jump table inside a routine, a table of offsets, a
  table of note periods read with `mov ax, [ebx+loc_X]`) when `fixup_interpret_as_code.sci` names it:
  the program's copy of those bytes is then wrong, with no error. SR warns about a label of the list
  that an instruction reads as memory, and `sr_codecheck.py` checks the list; a list grown by
  `sr_llcode.py` is only candidates until the program runs right.
- `pe_relocations.py` without `--strict-code` takes every in-image constant for an address: fixed-point
  numbers (16.16: `0x5a0000` is 90.0) then get relocated and the data goes wrong. Look through a
  new `relocations.csv` for such constants.
- The CRT's helpers can hand their caller a result in the flags: the argument loaders of the math functions
  (ZF for an infinity or a NaN) and the double compare of Watcom's CRT. In 32-bit code SR takes the flags
  read at the return point of a direct call (`call loc_X`) from the rets of its callee, which it finds by
  following the callee's jumps, and the flags a callee reads before it writes any (it leaves the caller's
  flags to the return point) from the instructions before the call; an indirect call (`call [esi+0x36]`, `call eax`), the rets behind a jump
  table and 16-bit code still need `instruction_flags.sci` lines, which `retflags.py` finds for a new game.
  It knows only entries on the `ret` itself: one put on the instruction that makes the flag is listed again.
- Machine-translated code of another CPU (its registers are variables in memory, its data lies in the
  code section between the routines, its routines return the condition codes): an emulated address
  register holds code and data addresses alike (`pe_codeptrs.py --data-var`), and a table of 16-bit
  pairs can pass the weak probe, which is why fields and the stack get the strict one.
- Runs under Xvfb need `SDL_VIDEODRIVER=x11` (the launchers and `tools/regress` set it): without it SDL may
  open the window on the desktop's Wayland display.
