# tools/regress

One command, `run_all.sh`, that answers "did I break anything?" after a change to
SR, to `llasm.py` or to the SDK. It compares these things with a saved reference run.
Which games are checked, and the reference itself, are the workspace's regression data,
not the SDK's (see [Regression data](#regression-data)):

| Check | What | Tool |
|---|---|---|
| `sr` | SR's output (hashes) for SR's reference games (`SR/SR-games/` of DOS, `SR/SRW-games/` of Windows; the inputs and their backends are the data's `sr-inputs.sh`) | `sr-regression.sh` |
| `synth` | SR on small executables built from `sr-synth/` (no game images needed): the hash of the output, and `ok` only if it goes through `llasm.py`, `opt` and `llc` as a game's build does it | `sr-synth.sh` |
| `build` | `make linux` and `make windows` of every game | `build_all.sh` |
| `d3d` | `smoke` again for a game's renderer variants (column 9 of `games.tsv`, e.g. a DirectDraw or a software Direct3D renderer beside the default one, which is `smoke`); the screenshots are in `smoke/` | `smoke.sh` (`SMOKE_EXTRA`, `SMOKE_LABEL`) |
| `smoke` | the port starts under Xvfb, runs, closes by `WM_DELETE_WINDOW`, exits by itself and leaves no process; Linux and Wine | `smoke.sh`, `xclose.py` |
| `image` | the disc images of `images.tsv` through `tools/image/image.py`: the hash of the cue sheet, the bin, the ISO and of every file of the data track must not change | `image_check.py` |
| `aslr` | three runs in a row at different load addresses: each has to stay alive; under Linux the image base must change between the runs | `aslr.sh` |
| `prefixes` | no tracked file of a game (name or text) carries another game's name or prefix (`markers.tsv`), and no tracked file of the SDK, `*.md` included, names any game, except the table of ports in its `README.md` (between `<!-- ports -->` and `<!-- /ports -->`) | `check_prefixes.py` |
| `layout` | a game's repository holds no `research/`, no `tools/` and no `*.md` at its root, tracked or only on the disk: the notes of a port live in `<GAME>/` | `check_layout.py` |
| `stubs` | the Win32 stubs (`WinApi-stubs.c`) of each win32 game's x64-linux build: how many the program links, and that the `func <name>_c` of the llasm sources predict them all; row `sdk`: no stub that every game defines itself (it would never be linked) | `check_stubs.py` |
| `llasm-gen`, `llasm-llvm` | hashes of `build/gen/**` and of the LLVM IR that `llasm.py` makes of it | `llasm_hashes.py` |

```sh
tools/regress/run_all.sh                    # everything, all games
tools/regress/run_all.sh --only sr          # SR's output for the reference games only
tools/regress/run_all.sh --only synth --sr @worktree   # a minute: SR on the synthetic inputs
tools/regress/run_all.sh --only build,smoke ID...   # ids of games.tsv
tools/regress/run_all.sh --jobs 2           # smoke and aslr run 4 at a time by default
tools/regress/run_all.sh --sr @worktree     # SR with its uncommitted changes
tools/regress/run_all.sh --save-ref         # the result becomes the reference
```

### Running it in the background, and waiting for it

A whole run takes about an hour. Start `run_all.sh` itself as the background job and wait
for that job to exit; its log ends with the line `N checks, M same as the reference, ...`:

```sh
REGRESS_OUT=~/.cache/regressNNN tools/regress/run_all.sh > ~/.cache/regress-NNN.log 2>&1; tail -15 ~/.cache/regress-NNN.log
```

What has broken the wait before:

- `setsid run_all.sh & echo $!`: `setsid` forks, so `$!` is a process that is already
  gone, and a loop on `kill -0` of it ends at once;
- `pgrep -f run_all.sh` inside the waiting loop: it finds the loop's own command line
  and never ends;
- a watcher with a time limit shorter than the run.

Without a job of its own, wait on the last line of the log, not on a process id:
`until grep -q '^[0-9][0-9]* checks' LOG; do sleep 30; done`.

Each row of the comparison is `same`, `REGRESSION` (ok → fail), `improved`
(fail → ok), `CHANGED` (an SR output hash, or a llasm hash, differs) or `new`.
A `llasm-gen`/`llasm-llvm` row that says `changed` is always a `CHANGED`, whatever the
reference row says: it is compared with the listing `ref/llasm-<game>.txt`, not with the row.
The exit status is 1 if there is a `REGRESSION` or a `CHANGED`.

A `CHANGED` is not always a defect: a fix in SR changes its output on purpose.
It means that the change must be looked at, and then the reference saved again.

## Regression data

The SDK names no game, except in the table of ports of its `README.md`. What a workspace checks is in a directory of its own, `$REGRESS_CONF`
(default: `regress/` in the workspace root, the parent of `SR-SDK/`; `$DOS_RECOMP_ROOT`
overrides the root), best a repository of its own, since the reference changes with it:

- `games.tsv`: the games (repository, program, env prefix, data, disc image, Wine prefix,
  and optional columns: seconds to run, renderer variants, target). The paths are relative
  to the workspace root. Its header describes the columns.
- `images.tsv`: the disc images `image_check.py` converts (game id, image).
- `markers.tsv`: the names and prefixes of each game (by env prefix) that `check_prefixes.py`
  looks for, and `*` lines for games no repository ports (SR's reference games).
- `sr-inputs.sh`: sourced by `sr-regression.sh`: gets the executables of SR's reference
  games from the user's images, checks their sha256 and lists the inputs (`INPUTS`).
- `ref/`: the reference run: `results.tsv` (build, smoke, sr, synth, ...), `llasm-<game>.txt`
  (hashes of the llasm output of each game), `sr-hashes.txt` and `synth-hashes.txt` (SR's
  output per input, with the commit it was taken at).

`lib.sh` (shell) and `regress_conf.py` (Python) find it for the scripts.

## sr-regression.sh

```sh
tools/regress/sr-regression.sh WORKDIR [COMMIT...]     # default HEAD; @worktree
```

The executables of the reference games come from the data's `sr-inputs.sh`, which says
what it needs (the user's images, and the tools to unpack them). Every SR build and output
stays in WORKDIR; SR's own messages are kept in `sr.out` and `sr.err` of each output.
`SR_ONLY='<grep -E pattern over kind:dir>'` limits the inputs.

## sr-synth.sh

```sh
tools/regress/sr-synth.sh WORKDIR [COMMIT...]          # default HEAD; @worktree
SR_REPO=../SR tools/regress/sr-synth.sh /tmp/w master HEAD   # before and after a change
```

SR on seven small executables built from `sr-synth/` (no game images needed): `pe_asm`
(nasm and MinGW: fixups with an address in two operands, movzx/movsx with a 16-bit
destination, writes to an absolute address from every kind of register, a jump table,
every cmovcc, div and idiv by a memory byte, seto/setno/setp/setnp, cmpxchg and xadd,
fcomi/fucomi and every fcmovcc, the frame of MSVC's SEH, bt/bts/btr/btc, bsf/bsr from
memory, bswap, shld/shrd to registers and memory with their flags, the byte-indexed switch
of MSVC, 16- and 8-bit bsf/bsr/bt*/cmpxchg/xadd/shld/shrd/lea, rol/ror of memory, every
rcl/rcr, ficom/ficomp, fist m16, fldl2t, fyl2xp1, fincstp/fdecstp, ffree, fnop),
`pe_forms` (the source written by `sr-synth/pe_forms.py`: every operand form of the
integer and x87 instructions that SR translates, one per function, so SR names each form
it cannot translate, with shifts and rotations by cl followed by reads of their flags;
SSE is left out),
`pe_c` (MinGW, compiled C for the i686: cmovcc, a division of bytes, the atomics: lock
xadd and lock cmpxchg, an overflow check, compares and selects of floats: fcomi, fucomip,
fcmovcc, shifts of 64-bit values: shld/shrd by cl, bsr/bsf, bswap), `mz16` (nasm: a real-mode MZ with segment relocations, the
operand-size and address-size prefixes, near jumps over 32K), `mz16u` (nasm: a
real-mode MZ that goes to the unreal mode), `le32` (nasm: an LE of DOS/4G, its header
by hand: fixups of 32-bit offsets, a jump table in the data object) and `ne16` (nasm: an
NE of Borland's RTM, its header by hand: relocations of selectors, a chain of places,
an absolute import and a far call to an import of KERNEL). An input's `sr-synth/NAME.cfg`, when there is
one, is its `SR.cfg` (`mz16u.cfg`: `real_mode_unreal = yes`; the base of its code selector SR reads from the GDT of `lgdt`), and a
PE's `sr-synth/NAME.replacements` its `instruction_replacements.sci` (`ENTRY`: the entry point). SR runs
with garbage in fresh `malloc` memory, so that a field it does not set cannot pass by luck.
An input whose tools are missing is skipped. Each output is hashed and then built as a
game's build does it (`llasm.py -O -m64 -inline-idiv -pic -ptrofs`, `opt -O3`, `llc`),
with `sr-synth/llinc/<kind>/extern.llinc` in place of a game's. One line per commit and
input, `COMMIT INPUT HASH LLVM` (LLVM: `ok` or the step that failed, its log beside the
output in `WORKDIR/out-COMMIT/INPUT/`); with several commits, each input is compared with
the first commit's (`same` or `CHANGED`, the diff in WORKDIR). The exit status is 1 on
any failure or change, so after an intended change read the diff rather than the status.
In `run_all.sh` it is the check `synth`, of the `--sr` commit: a row per input, `ok` with
the hash, or `fail` with the hash and the step that failed; its outputs are in
`$REGRESS_OUT/synth/`. A `CHANGED` there says only that the hash moved: to see how, run
`sr-synth.sh` with the reference's commit (in `ref/synth-hashes.txt`) and the new one.

## sr-exec.sh

```sh
tools/regress/sr-exec.sh WORKDIR [SR.exe [ITERATIONS [SEED]]]   # default SR/SR/SR.exe, 2000, 1
LLASM_FLAGS=-inline-float tools/regress/sr-exec.sh /tmp/x       # x87 as LLVM IR, not calls
```

Runs the code SR translated and compares it with the CPU: every form of `pe_forms`
that runs the same in 64-bit mode (`sr-exec/pe_exec.py` leaves out push/pop and the
other forms of the stack, aaa/daa and the other forms 64-bit mode has not, cpuid, rdtsc,
xgetbv and ud2), one function per form. `exec_pe.asm` (for SR: the form, then `pushfd`,
so SR has to calculate every flag; after an x87 form also `fnstsw`/`fnstcw` to memory)
goes through SR and is built as a game's build does it (`llasm.py -O -m64 -inline-idiv
-pic -ptrofs`, `opt -O3`, `llc`) and linked without PIE with `sr-exec/harness.c` and
SR's `llasm-support`; `exec_ref.asm` runs the same form natively (32-bit operands and
addresses in 64-bit mode). Both sides start from the same random registers, flags and
memory (edge values often; the inputs kept where a form would fault: no #DE of div, the
index registers inside `var`, the counts of string forms small) and work on the same
memory (`_data` of the translation). They must end with the same registers, memory and
the flags the form defines (none of the undefined ones: AF of the logic forms, OF of a
shift by more than 1, CF and OF of mul only, and so on; a setcc after a shift is not
compared when it reads an undefined flag). An x87 form runs on ST(0..2) loaded with
the precision control at double (as SR calculates), the rounding control random for
frndint, fist and fbstp; compared: TOP, every register the CPU's tag word has in use
(exactly; to 1e-12 the results of approximations: f2xm1, fyl2x, fsin, fpatan and the
constants), the control word and the condition bits the form defines (C0..C3 of the
compares, fxam and fprem, C2 of the trigonometric forms; not after fcomi). Up to three
failing inputs per form are printed; the last line is `forms N, iterations I, failed M`,
the exit status 1 on a difference. Then the flow test, `sr-exec/flow.asm` built the same
way and run by `sr-exec/flow.c`: flags a callee leaves for the code after the call (a
callee with two rets, one that tail-jumps into another, one that leaves the caller's flags
as they were), a switch whose cases read the flags of a compare before the jump through
its table (in the data; in the code, indexed from 1) and the jump tables of MSVC's
memcpy and memmove in the code (indexed from 1, by a negative index from the end of a
table that code or another table follows), each with known results; it prints
`flow: ok` or the calls that went wrong. Needs nasm, MinGW, `opt`/`llc` and an x86-64 host.
Not a check of `run_all.sh`: run it after a change to SR's translation of instructions
or to `llasm-support`.

## smoke.sh

```sh
tools/regress/smoke.sh GAME linux|wine [RUN_SECS] [CLOSE_WAIT]
```

The exit status of a closed game is only reported (`rc=`): whether non-zero is
acceptable is not decided here. A game that is not built, or that does not start
under Wine, is `fail`.

## aslr.sh

```sh
tools/regress/aslr.sh GAME linux|wine [RUNS=4] [RUN_SECS=6]
```

Starts the port RUNS times, reads from `/proc/<pid>/maps` where its image was
loaded and counts the distinct base addresses. `ok`: every run is alive after
RUN_SECS, and under Linux (PIE, kernel ASLR on) there are at least two bases.
Under Wine a fixed base is not an error, only a run that dies is.

## Clearing a reference after an intended change

1. Run `run_all.sh`; look at every `CHANGED` and `REGRESSION`.
2. When all of them are explained, `run_all.sh --save-ref` and commit `ref/` of the data. It writes
   `results.tsv`, `sr-hashes.txt` (with `sr`), `synth-hashes.txt` (with `synth`) and the `llasm-<game>.txt` of the games it ran
   (with `llasm`); what the old listing said is left in the log as `was:` lines.

`smoke` and `aslr` run `--jobs` games at a time; games that share a Wine prefix (column 7 of `games.tsv`) run under Wine one after another.
A run waits for the game only until it exits, and under Wine `aslr` starts the game once (the image base is fixed there).
A close by the user has to end with exit status 0 (`rc=0`).
