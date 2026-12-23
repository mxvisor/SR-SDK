# Porting a game with SR-SDK

This is the end-to-end route from an original game executable to a tested,
distributable SR-SDK port. The build is shared; the executable analysis and
runtime integration differ by platform:

- [DOS ports](PORTING_DOS.md): LE/DOS/4GW, real-mode MZ and NE programs, DOS
  interrupts and hardware.
- [Win32 ports](PORTING_WIN32.md): PE32 executables and DLLs, imports, Win32
  APIs and graphics/audio integration.

Use the detailed references for the authoritative key lists and implementation
details: [build and `game.cfg`](scons/README.md), [runtime and hooks](runtime/README.md),
[tools and game data](tools/README.md), [analysis tools](tools/analysis/README.md),
and [regression checks](tools/regress/README.md).

Keep a working journal, disassemblies and temporary scripts in the game's
research area, outside its `-recomp` repository. A port repository should contain
the game-specific runtime, hooks and SR inputs, not the original game data or
one-off research.

## 1. Choose the exact game and executable

Identify the edition, language, patch level and executable that the port will
run. A disc can contain separate DOS and Windows programs, and releases that
look identical can have different executable bytes. Record the chosen file's
SHA-256 and keep its corresponding SR inputs together as one `module` and
`variant`.

Inventory the files the game loads at runtime: DLLs, data files, videos, audio
tracks, setup output and any secondary executable. Find out whether the game
expects to run from its install directory or the disc, and what its installer
copies, renames or leaves behind. For platform-specific executable analysis,
continue with the [DOS](PORTING_DOS.md#3-the-executable) or
[Win32](PORTING_WIN32.md#1-inventory-the-pe-program) guide.

When starting from a disc or installed directory, let the candidate scanner
make the first inventory instead of guessing from filenames:

```sh
cd path/to/existing-game-recomp
python3 SR-SDK/tools/port_init.py scan ../game-data/game.iso \
    --out build/game-scan
python3 SR-SDK/tools/port_init.py scan ../game-data/installed \
    --out build/installed-scan
```

For an image, the tool extracts the data track and prepares the game files
with a recognized InstallShield 3, Wise, or InstallShield 5+ CAB payload before
scanning. The InstallShield 5+ path uses the optional `unshield` command on
`PATH`; it never runs the original setup program. When no supported installer
is present, the report states that it scanned the files extracted from the disc.
An already installed directory can be scanned directly.

A disc can carry several installers (the game's and DirectX's, or one per
language). `scan` then lists them and inventories the disc without unpacking
any; repeat it with a new `--out` and `--installer PATH`, the path as listed.
`init` asks which one to unpack, or takes the same option; `--installer none`
unpacks nothing. A game's executable may also lie on the disc compressed
(`GAME.EX_`, the SZDD format of `COMPRESS.EXE`). Such files are not candidates:
the report lists them separately with the `expand=` line that unpacks them
through `game/distrib.cfg`. When the game itself is one, create the skeleton
with `new_game.sh` without `--exe`, add that line, and set `input_exe=disc:GAME.EXE`,
the `sha256` and the launchers' file name by hand.

The report includes format, architecture, entry address, imports/exports where
available, hashes and heuristic ranking. A high score is not proof that a file
is the game: installers, setup tools, drivers and alternate launchers still
need manual verification. Common driver/support suffixes (`.SYS`, `.VXD`,
`.DRV`, `.MPD`, `.OCX`, `.CPL`) are counted but left out of the selectable
candidate list. The `init` command prepares the game files, shows the report,
asks you to select the main executable and confirmed modules, then creates a
new skeleton only after confirmation:

```sh
# From the workspace root; destination and image paths are relative to it.
cd path/to/workspace
python3 SR-SDK/tools/port_init.py init path/to/game-recomp my-game win32 \
    --image ../game-data/game.iso
```

For a first port, prefer `init`: temporary image and installer extraction stays
inside the staged `-recomp` project and is removed after selection; the
persistent candidate report is kept in that project's `build/port-probe/`.
Detected installer payloads are added as `unpack=` entries in
`game/distrib.cfg`, so `build/disc` and `build/distrib/data` can reproduce the
same prepared files. Use standalone
`scan` for an existing `-recomp` repository and put `--out` under its `build/`.

For a non-interactive run, pass `--main ID`, each confirmed `--dll NAME=ID`
(or DOS `--exe-module NAME=ID`), and `--confirm`. The IDs refer to the sorted
candidate list shown by the command. The initializer does not choose `targets=`,
graphics backends, compatibility flags or unverified DLLs for you. Use
`new_game.sh` directly when the binary has already been identified or the
source is not a supported disc image.

## 2. Describe the disc and installed game data

Keep the original image outside the port repository. Put its path in
`game/distrib.cfg` as `image=`; `make disc` unpacks it to `build/disc`, and
`make distrib-data` builds `build/distrib/data`, the game directory the port
will run from. Describe installer output and the files the game still reads
from the disc using the `distrib.cfg` options documented in
[tools/README.md](tools/README.md#the-game-directory). For a floppy installer,
use its `floppy=` input rather than treating the floppies as a CD image.

Do not copy the full original installation into source control. The SDK's
image, installer and data tools should make the reproducible build directory;
add a new shared unpacker under `tools/image/` only when an installer format
is genuinely unsupported.

## 3. Create and configure the port skeleton

From the workspace, create the repository with the SDK tool. Paths passed to
`--image` and `--exe` are relative to the new directory unless absolute:

```sh
SR-SDK/tools/new_game.sh path/to/game-recomp my-game dos \
    --image ../game-data/game.iso --exe disc:GAME.EXE --env MYGAME
```

Use `win32` instead of `dos` for a PE32 game. `new_game.sh` creates the build
entry points, `game/game.cfg`, `game/Game_hooks.h`, an SR-input directory, and
the launchers for the original and the port. It also initializes SR-SDK and SR
as submodules. If the executable was unpacked separately, pass its path to
`--exe` instead of `disc:...`.

Then complete the generated configuration:

- `game/game.cfg`: platform, modules, variants, executable path, program name,
  devices, and any needed platform features. `targets=` is for multiple
  programs belonging to one game; a DLL loaded by a Win32 program belongs in
  `dll_modules=`, not `modules=`.
- `game/distrib.cfg`: image, installer/disc files, audio tracks and any
  required extra files.
- `game/Game_hooks.h`: game identity and only the runtime hooks the port needs.
- `game/recomp/<module>/<variant>/sha256`: the hash of the exact executable.

The full configuration and hook contracts are in the [SCons reference](scons/README.md)
and [runtime reference](runtime/README.md).

### Choose configuration options from evidence

The generated `game.cfg` is deliberately conservative. Enable an option only
after the original executable, its imports, runtime behavior or a repeatable
port failure demonstrates that it is needed.

| Option | Use it when... | Do not use it to... |
|---|---|---|
| `modules=` | naming the executable(s) whose code SR recompiles | list a DLL that is loaded by a Win32 process |
| `dll_modules=` | a game-owned Win32 DLL contains code/exports that should be recompiled and loaded as a module | add Windows system DLLs or an unmodified graphics API library |
| `exe_modules=` | a DOS game starts another original executable through `INT 21h AH=4Bh` | list files that are only data or setup tools |
| `targets=` | one repository intentionally builds separate programs with their own `game-<target>/game.cfg` | separate an EXE from a DLL that belongs in `dll_modules=` |
| `guest_data_in_memory=yes` | Win32 code relies on guest data living at its original virtual addresses, as established from absolute accesses and runtime behavior | repair an incorrectly converted pointer or make code non-PIC |
| `llasm_flags=-volatile-guest-memory` | threads share guest memory and poll it in spin loops; the flag emits volatile guest loads/stores so LLVM does not cache or move those accesses | turn on globally without evidence of shared-memory polling |
| `d3d_gl=yes` | the game uses Direct3D and the port is intentionally using the SDK's Direct3D-on-OpenGL path | enable merely because the game has 3D graphics |
| `glide=yes` | the original uses the Glide 2.x API (`glide2x.dll` or DOS `glide2x.ovl`) and the port is using the SDK Glide layer | select Direct3D or stand in for an unimplemented renderer |

For example, `dll_modules=GAME_RENDERER,GAME_AUDIO` is appropriate only if
those are actual game-owned DLLs selected for recompilation; each needs its own
`input_<NAME>`, hash and SR inputs. A Glide DLL supplied as an API provider is
not automatically a game module. `d3d_gl=yes` and `glide=yes` select different
rendering paths and should reflect the API the original actually calls.
`llasm_flags` is passed to llasm verbatim; consult [llasm's option notes](llasm/README.md)
before adding other flags.

## 4. Establish a reference run of the original

Build the distributable game directory and run the original with its generated
platform launcher:

```sh
cd path/to/game-recomp
scons stage=input
make distrib-data
./run-orig-dosbox.sh       # DOS
./run-orig-wine.sh         # Win32
```

Record a reproducible path through startup, menus and gameplay. The original
run is the baseline for display, input, sound, file access, settings and
install behavior; it also reveals missing data before those issues are
mistaken for recompiler or runtime bugs. Use `--headless=N` and `--keys=...`
for repeatable screenshots and key sequences. See
[running the original](tools/README.md#running-the-original).

## 5. Prepare SR's inputs and run the recompiler

SR inputs live in `game/recomp/<module>/<variant>/`: `SR.cfg` and the
platform-appropriate `.sci` files. Start with the smallest set; add an input
only when an SR diagnostic or a demonstrated runtime error calls for it.

```sh
scons stage=host
scons stage=input
scons stage=recomp
scons stage=gen
scons stage=obj
scons stage=bin
```

Stages are cumulative: `scons stage=bin` builds any missing or out-of-date
prerequisites from `host` through `obj`, then links the binary. SCons skips
outputs it considers up to date. Request an intermediate stage to stop at that
boundary and find which part first fails; these commands are also useful after
changing the corresponding inputs.

### `host` — build SR for the build machine

SCons copies SR's source into `build/host/<host>/sr-llasm/` and builds the
host executable there. It uses a copy so the SR submodule remains untouched.
This executable runs during `recomp`; it is not the game's target binary.
Inspect this stage if the failure is in compiling SR or a host tool.

### `input` — select and verify each original executable

For each configured module, SCons resolves `input_exe` (or its DLL/module
equivalent), including `disc:<path>` from the unpacked disc, and checks the
file's SHA-256 against
`game/recomp/<module>/<variant>/sha256`. The accepted executable is copied to
`build/input/<module>/`. This prevents later stages from silently using a
different edition or modified file. If this stage fails, verify the selected
path and edition first; only add a new hash when the executable is an
intentional new input with matching SR inputs.

### `recomp` — analyze the original with SR

SR reads the selected executable together with that variant's `SR.cfg`,
`.sci` inputs and any optional relocation data, then writes its assembly and
segment output under `build/recomp/<module>/<arch>/`. The `sr.out` and
`sr.err` files there contain SR's diagnostics. A failure at this stage is
usually an input-analysis problem: inspect the reported instruction and
address in the original before changing code/data classifications or adding
replacements. DOS llasm builds use `sr_run.py` to handle DOS interrupt
handlers; for a Win32 DLL module, the build first uses `dll_exports.py` to
prepare the aliases SR needs. The platform guides describe common DOS and PE
cases.

### `gen` — compact SR output for llasm

`compact_source.py` takes the raw SR output and writes the compacted llasm
master and generated segment files to `build/gen/<module>/<arch>/`. The raw
files under `build/recomp/` are retained for comparison and diagnosis. If SR
completed but `gen` fails, inspect the compacted-output diagnostics and the
module's configured output/segment list; do not edit the generated files as
the durable fix. This stage only shortens the data: it neither drops nor
replaces instructions, and it does not repeat SR's warnings. For a Win32 DLL module, this stage also generates the module
table from the DLL's exports.

### `obj` — translate and compile the native objects

For each module, the build translates the generated and hand-written `.llasm`
with `llasm.py`, optimizes the resulting LLVM bitcode with `opt`, and uses
`llc` to make target objects. Bitcode is under `build/obj/ir/`; generated
objects, game C files, runtime C files and llasm support objects are under
`build/obj/<device>/`. The llasm bitcode is shared across devices, while
`llc` produces device-specific objects. This stage does not link the final
program. An llasm error points to generated or hand-written llasm; a C
compile error points to a source/header or generated import shim. Use the
reported file and line to identify which input to correct.

### `bin` — link the selected device

The linker combines the device's game, runtime, support and generated objects
into `build/bin/<device>/<program>-<arch>`. Select a device explicitly when
needed (for example, `device=x64-linux` or `device=x64-windows`; the Windows
binary has an `.exe` suffix). A missing symbol at this stage is a link-time
issue—check the import implementation, runtime selection, aliases and
libraries rather than changing SR's analysis inputs. A successful link only
proves that a binary was produced; it does not prove that game data is complete
or that the port starts and plays correctly.

`dist` is listed in the stage names but is not implemented; `scons stage=dist`
currently stops with `NotImplementedError`. Packaging is a separate release
target: `make distrib` builds the Linux and Windows binaries, prepares the
game data and writes the release archive, as described in
[the release targets](scons/README.md#the-make-targets).

When adjusting SR inputs, repeat this loop:

1. Group SR errors by address and instruction form before changing inputs.
2. Use `exe_dis.py` and the executable-format tools to inspect the bytes,
   relocation and surrounding code.
3. Make the narrowest applicable change: an SR configuration key, a
   replacement, an alias, a code/data classification or a missing runtime
   service.
4. Re-run the affected stage and inspect the new diagnostics.

Do not assume every relocation target is code. A table decoded as instructions
can produce a successful build and silently corrupt the game's data. Review
candidate lists and use the checks described in the platform guide and
[analysis README](tools/analysis/README.md).
For Win32 function pointers stored in globals, including tracing an indirect
call and separating its target from nearby data in an executable section, see
[the PE indirect-call guide](PORTING_WIN32.md#trace-indirect-calls-through-data-held-function-pointers).

### Decide which layer needs a code change

An unsupported instruction can fail at several distinct boundaries. Use the
first failing stage to choose the smallest durable fix:

1. If the bytes cannot be decoded into the expected x86 instruction, inspect
   the decoder input and format first. SR uses its bundled udis86 decoder;
   an encoding the decoder does not recognize belongs there.
2. If SR decodes the instruction but does not emit the required llasm form,
   add the missing translation in SR's instruction handling. A one-game
   exception is usually better expressed as a narrow `.sci` replacement.
   In 32-bit code (LE, PE) SR stops at such an instruction (`llasm instruction
   error`). In 16-bit code (MZ, NE), where it is most often data taken for code,
   SR leaves a comment in its place and goes on: read the warnings in `sr.err`
   ([the DOS guide](PORTING_DOS.md#12-real-mode-and-16-bit-programs-mz-ne)).
3. If SR emitted llasm but `llasm.py` rejects or lowers a supported form
   incorrectly, change the relevant `SR-SDK/llasm/llasmlib/` handler and add a
   focused unit/edge case. Do not port development changes back to
   `SR/llasm/llasm.d`; the SDK's reference checks require its output to remain
   compatible.
4. If the generated native code is valid but a runtime service or API contract
   is missing, implement that service in the shared runtime when reusable, or
   in `game/` when specific to this title. Do not encode runtime behavior as an
   opcode workaround.

For llasm changes, run `python3 tests/run.py` from `SR-SDK/llasm`; use
`--full` before integrating broader translator changes. For SR or shared
runtime changes, run the regression checks in
[`tools/regress/README.md`](tools/regress/README.md), including the reference
games and other ports.

## 6. Complete the runtime integration and get to the first run

Build the native binary after SR and llasm both accept the input:

```sh
scons stage=bin
make linux
```

The shared runtime supplies SDL, the guest memory and common services. Put
game-specific code in `game/`: hooks, display/audio/input overrides, llasm
support and import implementations as needed. A DOS port may also need
game-specific startup code; Win32 ports normally use the runtime's WinMain.
Prefer an existing runtime service or hook over duplicating a service in game
code.

For DOS, the first run often exposes missing code coverage, an interrupt,
VGA/input behavior or timer/audio integration. For Win32, it often exposes
unimplemented imports, incorrect guest pointers, window/message assumptions,
or a graphics/audio API the port has not enabled. Use traces, logs and symbols
to identify which layer is responsible; do not hide an error with a
success-shaped stub. The platform guides describe the common failure paths.

When a required function is missing, first inspect the caller, arguments,
calling convention, guest pointers, expected side effects and error returns.
Reuse an SDK implementation if its contract matches. Otherwise add a correctly
implemented shared service or game-specific function; a placeholder is only a
temporary debugging aid and must be clearly tracked and replaced before
considering the port playable.

Build data before running the port:

```sh
make distrib-data
./run-sdl.sh
./run-sdl.sh --headless=600
```

Compare screenshots and behavior to the original at the same point in the
game. Test sound and input interactively as well; headless success alone does
not verify them. The native launcher uses `build/distrib/data` and writes
port output to `build/run`.

For PE-specific code/data classification, Win32 API contracts, callback
pointers, data/CD paths, threading and runtime diagnostics, follow the
[Win32 porting guide](PORTING_WIN32.md#6-win32-specific-implementation-checkpoints).

## 7. Verify targets and package the port

Build every supported desktop target, then run both binaries through startup,
gameplay and clean shutdown:

```sh
make linux
make windows
make test
./run-sdl.sh
./run-sdl-wine.sh
```

`make windows` is a cross-build using MinGW-w64. Do not run `make linux` and
`make windows` concurrently in the same game repository. `make test` performs
a clean native build and checks that the binary exists; it does not launch the
game or test gameplay. If Android is a target, configure its application
ID/name, build with `make apk`, and test on a device; a successful desktop
build does not verify Android lifecycle, touch controls or data extraction.

Before release, verify that `make distrib-data` represents the install the
game needs, and that program/config/log names do not collide with original
files. `make distrib` produces the Linux and Windows release archive;
`make release` builds a port-only archive for an already-installed game; APK
creation is `make apk`. The build targets and their exact contents are in
[scons/README.md](scons/README.md#the-make-targets).

For a game registered in the workspace regression data, run its `build` and
`smoke` checks, then the full [regression suite](tools/regress/README.md)
when the shared SDK or SR behavior has changed. A complete new port needs
both a working in-game route and a clean start/close; merely compiling the
binary is not a finished port.

## Where to look next

| If the issue is... | Start here |
|---|---|
| An LE, MZ or NE executable, DOS interrupt, VGA, input or DOS audio | [DOS porting](PORTING_DOS.md) |
| PE relocation coverage, imports/DLLs, Win32 API, DirectDraw/Direct3D/Glide or Windows audio | [Win32 porting](PORTING_WIN32.md) |
| A `game.cfg` key, build stage, module or target | [SCons reference](scons/README.md) |
| A hook, memory rule or runtime subsystem | [runtime reference](runtime/README.md) |
| Disc images, installers, data layout or original-game launchers | [tools reference](tools/README.md) |
| A regression, layout or smoke-test result | [regression reference](tools/regress/README.md) |
