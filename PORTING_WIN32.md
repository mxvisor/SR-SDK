# Porting a Win32 game

This guide covers the PE32-specific work in a Windows-game port: identifying
the executable and its dependencies, preparing SR's input, integrating Win32
imports and runtime services, and debugging the first run. Start with the
[shared porting workflow](PORTING.md) for the common skeleton, disc/data,
build and release steps. The authoritative configuration and runtime details
remain in [scons/README.md](scons/README.md),
[runtime/win32/README.md](runtime/win32/README.md) and
[tools/analysis/README.md](tools/analysis/README.md).

The Win32 path is for 32-bit PE programs. SR identifies PE input by its
signature; the same SDK build then lowers llasm and links the Win32 runtime.
The host build is still a native SDL program, not a Windows process running
under Wine.

## 1. Inventory the PE program

Choose one exact executable and hash it. Determine:

- whether the file is a PE32 EXE or DLL and which program is the actual game;
- the PE imports, dynamically loaded DLLs and any exports the game expects;
- which graphics, input, audio, movie and installer APIs it uses;
- whether the executable's base relocations are present;
- whether the data is addressed normally through guest memory or expects
  Windows 9x data at its original addresses.

Useful inspection tools:

```sh
python3 SR-SDK/tools/analysis/pe_imports.py GAME.EXE
python3 SR-SDK/tools/analysis/pe_exports.py DRIVER.DLL
python3 SR-SDK/tools/analysis/pe_symbols.py GAME.EXE
python3 SR-SDK/tools/analysis/exe_dis.py GAME.EXE 0xADDRESS
```

`pe_imports.py`, `pe_exports.py`, `pe_callargs.py`, `pe_symbols.py` and
`exe_match.py` are documented in the [analysis README](tools/analysis/README.md).
Inspect the original under Wine with `run-orig-wine.sh`; its installer and
runtime behavior help distinguish a missing game file from a missing API.

For a PE, `AddressOfEntryPoint` is an RVA; add `ImageBase` to compare it with
SR's guest addresses and labels. It identifies the EXE's startup entry, not
necessarily the application's C `main`: the CRT may initialize first. A DLL's
entry is `DllMain`, which is also distinct from its exported API. Follow the
startup calls and confirm the routine expected by the runtime before adding a
`global_aliases.sci` mapping or changing generated symbols.

List the main EXE in `modules=`. A DLL that should be recompiled as a module
belongs in `dll_modules=` with its own matching SR inputs and `input_<NAME>`
path. The SDK can link statically imported functions from such a module and
load it by name at runtime. Do not add a Windows system DLL as a game module.

## 2. Check PE relocations and code coverage

First run `scons stage=input` and `scons stage=recomp`. A PE that has its
normal base-relocation section does not need an external relocation file.
If the original PE has had its relocation table stripped, SR needs a
reconstructed `relocations.csv`. Run the analysis tool only in that case:

```sh
python3 SR-SDK/tools/analysis/pe_relocations.py \
    --sci game/recomp/Game-main/default/llasm \
    build/input/Game-main/Game-main.EXE \
    game/recomp/Game-main/default/relocations.csv
```

Replace `Game-main/default` and the input path with the port's actual module
and variant. `--sci` also writes candidate classifications for code and data
stored in code sections. Review the generated files and the relocation CSV:
an in-image constant can look like an address, especially in fixed-point
data. `--strict-code` can reduce one class of false positives, but does not
replace review. The SCons build copies an existing `relocations.csv` into
SR's working directory; the source file belongs beside the variant's SR
inputs, not under `build/`.

SR can miss routines reached only by pointers in data. After an initial SR
run, use the PE coverage helper from the game repository:

```sh
python3 SR-SDK/tools/analysis/sr_cover.py \
    --module Game-main --variant default
```

It re-runs SR and grows `fixup_interpret_as_code.sci` from relocation targets
that look like code, while classifying targets that do not look like code as
data. Read its output and inspect questionable addresses before accepting the
input: code/data classification is a correctness decision, not just a way to
silence SR. For a missed pointer embedded in code or a table with an unusual
layout, use `pe_codeptrs.py` and `pe_relocations.py --sci`; the analysis
README explains their limits.

Other useful corrections are:

- `instruction_flags.sci` for flags returned through indirect calls or code
  SR cannot follow. `retflags.py` can suggest lines from generated llasm:

  ```sh
  python3 SR-SDK/tools/analysis/retflags.py \
      build/gen/Game-main/llasm/seg01_code.llinc \
      build/input/Game-main/Game-main.EXE \
      game/recomp/Game-main/default/llasm/instruction_flags.sci
  ```

- `instruction_replacements.sci` for an instruction or pattern SR cannot
  represent or for a deliberate, narrow correction.
- `global_aliases.sci` and `external_procedures.sci` for symbols that need
  explicit names or external routing. If linking reports an undefined
  `c_main_`, check the PE `AddressOfEntryPoint` and SR's label for the startup
  routine. The Win32 runtime enters at `c_main_`; when the verified entry
  routine is not already named `main_`, add its alias to
  `global_aliases.sci` (for example, `loc_<AEP>,main_`). Confirm that this is
  the routine the port should start at; the PE entry point can perform CRT
  initialization before calling the application's C `main`.
- `noret_procedures.sci` for procedures verified not to return. For example,
  when a caller uses `call` to reach a thunk that tail-jumps to a
  non-returning import, mark the thunk's verified address so SR does not
  decode padding or the next routine as fall-through code. Add only targets
  whose no-return behavior is established from the PE code and import.
- `fixup_do_not_interpret_as_code.sci` when SR is accepting a relocation target
  as code even though the target is data. It lists individual `loc_X` addresses;
  SR reads only the address and ignores any trailing text (a `,length` after it
  is not a range), and the list is not a general instruction-decoding stop.

Re-run `scons stage=recomp` or `scons stage=gen` after each input change.
Use `scons stage=gen` to inspect compacted output and
`tools/analysis/sr_codecheck.py` to check a hand-maintained
`fixup_interpret_as_code.sci`. See [SR's inputs](scons/README.md#srs-inputs)
for file formats and general rules.

## 3. Resolve imported and dynamically loaded APIs

The default `winapi=yes` enables the shared Win32 API layer. The layer
implements common kernel32, user32 and gdi32 services along with selected
DirectDraw, Direct3D, DirectInput, DirectSound, winmm, MCI, MIDI, AVI and
registry services. Determine the actual imported APIs instead of assuming
that every Windows function is available.

For imports the shared layer does not implement, use
`game/import_args.tsv` and generate the per-import llasm bridges:

```sh
python3 SR-SDK/tools/gen_import_shim.py
```

The TSV records the imported function, DLL, stdcall argument count and,
where needed, `cdecl`. The generator creates wrappers and initial prototypes;
the game implements the functions in `WinApi-game*.c`, using
`WinApi-guest.h` for calls back into guest code. Replace temporary stubs with
correct behavior before considering the port functional. Set
`handwritten: skip` in the TSV for imports already bridged by the SDK layer
or another game llasm file. Re-run the generator after editing the list, and
review the generated changes.

Imports are not the only entry path. If the game calls `LoadLibrary` /
`GetProcAddress`, make the needed functions available in the runtime's lookup
table with `GAME_EXTRA_PROCS(X)` or route a game-owned function with
`GAME_PROC_LOOKUP(name)`. An import shim alone does not provide these dynamic
lookups.

For a game-owned DLL that the executable loads:

1. Add its module name to `dll_modules=` and describe its input executable
   and hash like the main PE.
2. Let SCons run `dll_exports.py alias` before SR and `dll_exports.py table`
   after compaction; these steps expose `DllMain` and the exported procedures
   to the module runtime.
3. Keep the DLL's own SR inputs in its module/variant directory and test both
   imports linked from the EXE and lookups made at runtime.

Set `winapi=no` only when the port intentionally supplies the required API
surface itself. The import shim can still generate its bridges, but the
port then owns the APIs normally supplied by the shared layer. See
[Win32 runtime details](runtime/win32/README.md#what-a-win32-game-provides).

## 4. Select and implement the platform services

Configure only the services the original uses:

- DirectDraw uses the shared Win32 display layer. GDI/DIB-section rendering
  may require `GAME_WINAPI_GDI`.
- Direct3D-on-OpenGL is selected with `d3d_gl=yes`; inspect the renderer and
  try the software path if the game's own code supports it.
- Glide and SciTech WinDirect are separate optional paths (`glide=yes` and
  `windirect=yes`); do not enable them merely because the game has a 3D
  renderer.
- DirectSound, winmm/MIDI, MCI and WAIL32 each have runtime-specific behavior;
  select game hooks only when required by the original.
- A `guest_data_in_memory=yes` port is for code/data that relies on the
  original memory addresses. It is not a workaround for an incorrect pointer
  conversion. All ports remain position-independent.

Start with the hooks in `game/Game_hooks.h` and the concrete API behavior in
the runtime reference. For each unsupported API, identify its expected
semantics from the caller and the Windows headers, implement the smallest
correct service, and verify its errors and return values. Avoid blanket
“return success” behavior: it can move the crash away from the missing
service while leaving the game state invalid.

## 5. Debug build and runtime failures

Build in stages so a failure is attributed to the right layer:

```sh
scons stage=recomp
scons stage=gen
scons stage=obj
scons stage=bin
make linux
```

SR diagnostics belong to executable inputs or SR. An llasm/LLVM error belongs
to SR's generated code or the relevant replacement. An unresolved C symbol
usually points to an import bridge, game implementation or runtime object.
A crash or incorrect behavior after linking may instead be an API contract,
guest-pointer, thread/message-loop, data-layout or graphics/audio issue.

For a runtime crash, preserve the log and crash report, find the guest
procedure with `LLASM_SYMBOLS=1` and `nm`/`gdb`, then inspect the original
bytes with `exe_dis.py`. Turning `LLASM_SYMBOLS` on or off rebuilds the bitcode
and the objects by itself. For a jump into data or to a wrong address, build with
`LLASM_TRACE_INDIRECT=1`: stderr names the target and the calling procedure
(`LLASM-INDIRECT`). `strace` can identify the last file opened;
`$<PREFIX>_TRACE_*` variables trace runtime services. Keep the diagnostic
evidence in the game's research area.

Common Win32-specific checks:

- If an import resolves but the game fails immediately, verify its argument
  count, calling convention, guest pointers, output structures and last-error
  behavior.
- If an API is obtained dynamically, check the `GetProcAddress` table as
  well as the import list.
- If the game starts but draws a black or stale frame, identify whether it
  draws through GDI, DirectDraw, Direct3D or its own window/message path
  before changing display hooks.
- If sound is silent or drifts, distinguish DirectSound streaming, MIDI,
  MCI/CD audio and a game-owned driver; test the original and port with the
  same settings and data.
- If a crash appears only on Windows or Android, verify thread/event
  assumptions and guest-memory bounds, not only the Linux result.

The shared runtime's threading model and Win32-specific hooks are documented
in [runtime/win32/README.md](runtime/win32/README.md).

## 6. Win32-specific implementation checkpoints

Use these checks when a PE port fails during startup or its first gameplay
route. Treat symptoms as evidence to investigate, not as proof of a particular
cause.

### Select the executable and verify data paths

Discs can contain a DOS launcher, a Win32 executable, setup programs and bundled
system components. Select and hash the exact PE the port runs; set `input_exe`
to that file (for example, `disc:PATH/TO/GAME.EXE`) and keep unrelated setup or
redistributable files out of the installed game directory when appropriate.
Do not infer the target executable from a disc label or from the first `.EXE`
found.

Trace how the original builds its install and data paths. In particular, check
whether it derives a directory from `GetCommandLineA`'s `argv[0]`. The current
Win32 runtime starts that argument with the quoted `GAME_MAIN_FILENAME`, not
the full path to `build/distrib/data`; a game that expects a directory there
needs an explicitly compatible path behavior. Verify the resulting path and
actual file opens before changing the working directory or adding files.

An image is not always needed to emulate CD access. When the game directory
contains the disc files, `GAME_CD_MARKER` lets the CD layer use that directory
as the disc root; `GAME_CD_OPTIONAL` is for games that work without a disc, and
`GAME_CD_INSTALLED_DIR` maps a disc subdirectory moved by installation to the
game directory root. A directory copy can also need matching
`GAME_CD_VOLUME_LABEL` or `GAME_CD_VOLUME_SERIAL`. A marker only establishes
disc detection: check the exact paths, files and volume metadata the game tests
against both the original and the port. See the
[CD runtime reference](runtime/README.md#files-and-the-disc).

### Classify PE code and data separately

Do not treat every relocation or address-looking value as a procedure:

- `fixup_interpret_as_code.sci` tells SR to decode an address as code.
- `code_entry_points.sci` identifies procedure entry points reached through
  pointers, such as callbacks or verified function-table targets.
- `fixup_do_not_interpret_as_code.sci` excludes individual addresses from
  being accepted as code targets through fixup analysis. SR reads only the
  `loc_X` address of each line and ignores any trailing text (a `,length` is
  not a range); the list does not prevent SR from reaching bytes through
  control flow.

GUIDs/IIDs, strings, constants and tables can live in executable PE sections.
Putting such an address in a code-entry list can make SR replace data bytes
with translated instructions. Conversely, a table can contain pointers to
real code; classify its verified targets, not the table bytes themselves.
Inspect the original bytes and the generated output, then validate any
classification change by exercising the API that reads the data. Use the
[SR code-coverage guidance](#2-check-pe-relocations-and-code-coverage) and
`tools/analysis/sr_codecheck.py` when reviewing hand-maintained
`fixup_interpret_as_code.sci`.

Watcom's C library takes the address of a table with a call over it: `call X`,
where X is `call T`, the table, and T is `pop reg; ret`. SR finds this itself:
the call becomes `mov reg, loc_<table>` and the table stays data; it needs no
line in the `.sci` files.

### Trace indirect calls through data-held function pointers

A real function can be missed when the executable writes its address to a
global variable and later calls through that variable, for example:

```asm
mov  edx, function_address
mov  dword ptr [function_pointer], edx
; ...
call dword ptr [function_pointer]
```

Follow both sides of the pointer: find the stores to the global, the thunk or
call site that reads it, and the original guest address ultimately called.
Confirm the target is a function from its bytes, callers and return behavior;
do not infer that from the crash address alone. In generated llasm, check
whether SR emitted the target as a data label (for example, through
`get_addr_to_int32(dlabel)`) rather than as translated code. If it is a
verified function that SR missed because it is reached only indirectly, add
the target address—not the pointer variable or the data table—to
`code_entry_points.sci`.

Adding a missing entry point can expose another code/data classification
problem in the same executable section. A numeric lookup table may be adjacent
to runtime code and its bytes can decode as unsupported instructions if SR
mistakes them for code. Inspect the original bytes and SR's reported path before
classifying anything:

- If a relocation target into the table is being mistaken for code, add only
  the verified table address or addresses to
  `fixup_do_not_interpret_as_code.sci`.
- If SR reaches the bytes by following a branch or fall-through, that
  fixup list will not stop the decode. Find and correct the control-flow or
  code-boundary assumption instead; do not mark a guessed span as data.

After each change, rerun `scons stage=recomp`, then `scons stage=gen` if SR
completes. Inspect the generated procedure and the code that stores the
function pointer: it must reference translated code, while the table must
remain data. Then rebuild and exercise the route that makes the indirect call.

### Preserve the callback address representation

Win32 services call translated guest procedures for window procedures,
enumeration callbacks and timers. Use the existing guest-call bridge and trace
how the callback value is produced and consumed. In the SDK's pointer-offset
path, `PTR2REG` applied to a host code pointer produces its runtime offset
relative to the pointer base; `Winapi_CallGuest` expects that representation,
not the original PE virtual address. Such a value can change between runs
because the native code is position-independent. That alone does not mean it
is a heap pointer or corrupted.

The inverse guest-memory conversion (`pointer_offset + guest VA`) addresses
guest memory, not translated `.text`. If a value really is an original-image
code VA, resolve it through the SR/llasm guest-code mapping where applicable;
do not force it into a callback bridge that expects a runtime code pointer.
Check the exact caller, bridge and target before converting either kind of
pointer.

### Check API contracts, threading and dynamic exports

For imported Win32 functions, `game/import_args.tsv` records the number of
32-bit arguments. A stdcall decoration such as `_Name@N` gives the argument
size in bytes, so its count is `N / 4`; `cdecl` also changes who cleans the
stack. A wrong count or calling convention can corrupt later calls rather than
fail at the import itself. Verify pointer arguments, output structures,
return values and error behavior against the actual call sites.

Also inspect APIs obtained through `LoadLibraryA` and `GetProcAddress`.
For a DLL not represented by a loaded module, `LoadLibraryA` can return a
non-null pseudo-handle; that does not prove that the DLL or its exports are
implemented. List every requested export and verify it resolves to an
implementation with the needed semantics. Apply the same check to Glide and
other dynamically loaded drivers. A no-op is appropriate only after proving
the function is not called or its behavior is irrelevant to the tested route.

For DirectDraw and other COM-style APIs, log the queried IID and returned
interface, and compare the IID bytes with the original executable before
changing the implementation. Calls, reference counts and shared surface state
may cross threads: identify which threads call `QueryInterface`, `Blt`, `Flip`
and presentation, then check object lifetime and synchronization. Add narrowly
scoped synchronization only for a demonstrated race; speculative thread-start
gates can deadlock when one thread yields while waiting for another.

Trace `SendMessageA` and `PostMessageA` across threads as well. Check whether
the game dispatches by the message's window handle and whether the port needs
`GAME_WINAPI_WINDOW_MESSAGES`; the runtime's SDL event-pump and window-thread
model is described in [Threads and events](runtime/win32/README.md#threads-and-events).

For WAIL32 or another game-owned audio API, audit the exact functions the game
imports or looks up, including timer functions. Treat a returned handle as
opaque only if the game does; if it dereferences the handle or an output
pointer, the port must provide valid guest memory with the expected layout and
lifetime. Verify callback address representation as above. Do not infer full
driver or timer support from a successful `LoadLibraryA` or one working sample.

### Diagnose message loops and first-run failures with evidence

`PeekMessageA` is a non-blocking poll in the current Win32 layer. A black frame
or repeated message polling does not by itself prove that the main routine
returned, that the game is hung, or that a particular renderer failed. Find
the guest call site in generated llasm, follow its callers and return
conditions, and observe whether other threads, drawing, file access or timers
are still progressing. Compare the original and port at the same point.

`MessageBoxA` currently writes its text to the runtime log and displays a
dialog (or a configured answer may suppress it). Check both log output and
the visible/headless result when investigating early exits; do not assume the
dialog text is absent from logs or that a screenshot alone identifies the
failing API.

Useful focused diagnostics include:

- `build/gen/<module>/llasm/seg01_code.llinc` to inspect translated
  instructions and locate API call sites.
- `strace -f -e trace=openat` to find missing or misdirected file opens.
- `Game_ThreadDump` on Linux/Android to inspect guest registers and thread
  stacks (from gdb, for example: `call (void)Game_ThreadDump("port-debug")`;
  its output goes to the game's stderr). With pointer-offset builds, stack
  return values are not necessarily original-image VAs; use symbols and the
  callback/code-pointer distinction above before interpreting them.
- `LLASM_SYMBOLS=1` (part of the llasm action: turning it on or off rebuilds
  the bitcode and object files). When searching `nm` output, match `loc_<hex>`
  as a whole token to avoid false matches inside names such as `lloc_*`.
- Textures: `$<PREFIX>_D3D_LOG=1` logs the Direct3D calls. `texture handle ... is
  not bound` is a draw with a texture the game has already released; `texture
  load: N -> M is not done` is a load between textures of different sizes or
  formats. A game that loads its textures again in every frame may be deciding by
  `IDirectDraw2::GetAvailableVidMem`, which counts the textures out of 16 MB.
- For allocator or `VirtualAlloc` failures, record requested base, size,
  allocation flags, returned base, alignment and subsequent commit addresses.
  Compare those values with the guest's checks and memory accesses; regard a
  suspected reservation mismatch as a hypothesis until the trace demonstrates
  it.

## 7. Run the original and port through the same route

Create `build/distrib/data`, run the original with `run-orig-wine.sh`, then
run the port with `run-sdl.sh` and `run-sdl-wine.sh`. Compare matching points
in the game: startup, menus, a representative level, settings persistence,
input, audio, movies, display-mode changes and shutdown. A headless smoke test
is useful for repeatable startup/close and screenshots, but it does not
replace interactive checks of rendering, sound and input.

Test each renderer separately when the game has variants. Keep the expected
default renderer and any alternatives explicit in the game config and
workspace regression data. When the game has multiple executable programs or
editions that need separate data/configuration, use SCons `targets=` and test
each target with its own data and launcher arguments.

Finish with `make linux`, `make windows` and `make distrib` (plus `make apk`
if Android is a supported target). `make test` is a clean native build and
binary-existence check, not a gameplay test. For a workspace-registered game,
run its build and smoke checks; the complete regression command and reference-update rules are in
[tools/regress/README.md](tools/regress/README.md).
