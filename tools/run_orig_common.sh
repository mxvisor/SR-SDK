#!/usr/bin/env bash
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

# The common part of the scripts that run the ORIGINAL game, as a reference for the port:
# sourced by the game's own run-orig-dosbox.sh (DOS games, under DOSBox) and
# run-orig-wine.sh (Windows games, under Wine), which only say what is game-specific:
#
#   GAME_REPO      the game repository (the directory of the script)
#   ENVP           the env prefix: $<ENVP>_DATA_DIR, _CD_IMAGE (_CD_DIR for Wine), _WRITE_ROOT
#   DOS_CWD, DOS_CMD       DOSBox: the directory (in DOS form, default \) and the command to start
#   DOS_CONF               DOSBox: optional lines for [dosbox]/[cpu] sections (a full text)
#   WIN_EXE        Wine: the exe, relative to the data directory
#   WINE_NAME      Wine, optional: the prefix under ~/.cache (default dos-recomp-wine)
#   WINE_DESKTOP   Wine, optional: WxH, the game runs in a virtual desktop of that size.
#                  A run in a window uses one by default (100x100, not a display mode
#                  a game asks for): it is a window, and Wine resizes it to the display
#                  mode the game sets (an equal size would leave Wine's desktop window
#                  as it is).  Headless keeps the Xvfb screen (a game that changes the
#                  display mode: Xvfb has no other mode).  The prefix's setting: every
#                  run sets it or removes it (the per-exe AppDefaults one is not
#                  honoured by Wine 11)
#   WINE_CPUS      Wine, optional: the CPUs for taskset -c (a game that hangs on many cores)
#   WINE_REG       Wine, optional: an array of 'KEY|NAME|TYPE|DATA', registry values set
#                  before the start, in the 32-bit view (a 32-bit game's), e.g. the
#                  settings the port writes itself
#
# The game's files are build/distrib/data, the game directory as the distrib copy
# has it (make distrib-data, made here when it is not there yet): C: of DOSBox, the
# directory with the exe for Wine.  The disc is the image of game/distrib.cfg: its cue
# sheet in build/cd/, mounted on D: with IMGMOUNT, or for Wine, which mounts no image,
# build/disc (make disc), linked as the D: drive of the prefix.
# The game's files are never written: DOSBox mounts them with an overlay, Wine runs on
# a fuse-overlayfs mount (when it is missing, on a copy), so what the original writes
# lands in <repo>/build/run/orig-{dosbox,wine}/.
#
# Options:
#   --headless[=N]   no window: Xvfb of its own, N screenshots (default 4, every 5 s)
#                    in <repo>/build/shots/orig-{dosbox,wine}/
#   --keys=SPEC      headless: send keys, SPEC = delay_s:Key[,...] (xdotool names)
#   --cd=FILE|none   (DOSBox) the cue sheet to mount on D:, (Wine) the directory for D:
#   --keep-overlay   keep what the previous runs wrote (saves, settings): the default of a
#                    run in a window
#   --fresh          clear it first: the default of --headless, whose key sequences
#                    (research/auto-keys.md) expect the first start of the game
#   --help

_orig_init() {
  local v distrib="$GAME_REPO/build/distrib/data"
  v="${ENVP}_DATA_DIR"; DATA_DIR="${!v:-$distrib}"
  v="${ENVP}_WRITE_ROOT"; WRITE_ROOT="${!v:-$GAME_REPO/build/run}"
  if [ "$DATA_DIR" = "$distrib" ] && [ ! -f "$distrib.stamp" ]; then
    make -C "$GAME_REPO" distrib-data || exit 1
  fi
  v="${ENVP}_CD_${1}"; CD="${!v:-}"
  if [ -z "$CD" ] && [ "$1" = DIR ]; then
    [ -f "$GAME_REPO/build/disc/.disc_tree" ] || make -C "$GAME_REPO" disc || exit 1
    CD="$GAME_REPO/build/disc"
  elif [ -z "$CD" ]; then
    CD="$(compgen -G "$GAME_REPO/build/cd/*.cue" | head -n 1 || true)"
  fi
  HEADLESS=0; N_SHOTS=4; KEYS=(); KEEP=
}

_orig_parse() {
  while [ $# -gt 0 ]; do
    case "$1" in
      --help|-h) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 0 ;;
      --headless=*) HEADLESS=1; N_SHOTS="${1#*=}" ;;
      --headless)   HEADLESS=1 ;;
      --keys=*)     IFS=',' read -r -a KEYS <<< "${1#*=}" ;;
      --cd=*)       CD="${1#*=}"; [ "$CD" != none ] || CD="" ;;
      --keep-overlay) KEEP=1 ;;
      --fresh)        KEEP=0 ;;
      *) echo "Unknown argument: $1 (see --help)" >&2; exit 1 ;;
    esac
    shift
  done
  if [ -z "$KEEP" ]; then
    if [ "$HEADLESS" -eq 1 ]; then KEEP=0; else KEEP=1; fi
  fi
}

_orig_need() {
  local t
  for t in "$@"; do command -v "$t" >/dev/null || { echo "$t is not installed" >&2; exit 1; }; done
}

# Xvfb on a free display; sets XDISPLAY, XVFB_PID
_orig_xvfb() {
  _orig_need Xvfb import
  XFILE="$(mktemp)"
  Xvfb -displayfd 3 -screen 0 1024x768x24 3>"$XFILE" >/dev/null 2>&1 &
  XVFB_PID=$!
  local i
  for i in $(seq 1 50); do [ -s "$XFILE" ] && break; sleep 0.1; done
  [ -s "$XFILE" ] || { echo "Xvfb did not start" >&2; exit 1; }
  XDISPLAY=":$(head -n 1 "$XFILE")"
}

# Take N_SHOTS screenshots of $XDISPLAY into $1, sending KEYS on the way
_orig_shots() {
  local dir="$1" i now=0 sent=0 key wait press
  mkdir -p "$dir"; rm -f "$dir"/*.png
  for i in $(seq 1 "$N_SHOTS"); do
    sleep 5; now=$((now + 5))
    DISPLAY="$XDISPLAY" import -window root "$dir/shot_$(printf '%02d' "$i").png" \
      || echo "  import failed at ${now}s" >&2
    key="${KEYS[$sent]:-}"
    if [ -n "$key" ] && [ "$now" -ge "${key%%:*}" ]; then
      press="${key#*:}"
      DISPLAY="$XDISPLAY" xdotool key --clearmodifiers "$press" 2>/dev/null || true
      echo "  t=${now}s key $press"; sent=$((sent + 1))
    fi
    echo "  shot_$(printf '%02d' "$i").png at ${now}s"
  done
}

run_orig_dosbox() {
  _orig_init IMAGE; _orig_parse "$@"
  _orig_need dosbox
  [ -d "$DATA_DIR" ] || { echo "No game directory: $DATA_DIR" >&2; exit 1; }
  if [ -n "$CD" ] && [ ! -f "$CD" ]; then
    echo "No CD image: $CD (make distrib-data makes build/cd/, or pass --cd=none)" >&2
    exit 1
  fi
  local overlay="$WRITE_ROOT/orig-dosbox" conf cd_line="REM no D:"
  [ "$KEEP" -eq 1 ] || rm -rf "$overlay"
  mkdir -p "$overlay"
  conf="$overlay.conf"
  [ -z "$CD" ] || cd_line="IMGMOUNT D $(realpath "$CD") -t cdrom"
  cat > "$conf" <<EOF
; Generated by run-orig-dosbox.sh -- paths are absolute, rewritten on every run.
[dosbox]
${DOS_CONF:-}

[sdl]
fullscreen = false

[cpu]
core = normal
cpu_cycles = 30000

[mixer]
nosound = false
rate = 44100

[autoexec]
@ECHO OFF
MOUNT C $(realpath "$DATA_DIR")
MOUNT -t overlay C $overlay
$cd_line
C:
CD ${DOS_CWD:-\\}
${DOS_CMD}
EOF
  if [ "$HEADLESS" -eq 0 ]; then
    echo "dosbox -conf $conf"
    exec dosbox -conf "$conf"
  fi
  _orig_need xdotool
  _orig_xvfb
  trap 'kill ${DB_PID:-} ${XVFB_PID:-} 2>/dev/null; rm -f "$XFILE"' EXIT
  DISPLAY="$XDISPLAY" SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy dosbox -conf "$conf" >"$overlay.log" 2>&1 &
  DB_PID=$!
  echo "dosbox (pid $DB_PID) on Xvfb $XDISPLAY, log $overlay.log"
  _orig_shots "$GAME_REPO/build/shots/orig-dosbox"
  echo "== files the original wrote in $overlay:"
  find "$overlay" -type f -printf '  %s\t%P\n' | sort -k2 || true
}

# The CD player of the original under Wine. Wine's own mcicda reads the drive's TOC with an ioctl, which
# a directory in the role of D: cannot answer, so `open cdaudio` fails. tools/orig_mcicda is a driver that
# plays the audio tracks of the cue sheet instead; winmm picks it from [mci] of system.ini.
# $1 = the cue sheet, or empty to give the prefix Wine's own driver back.
_orig_cdaudio() {
  local cue="$1" sys dll="$HOME/.cache/orig-mcicda/mcicda.dll" src="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/orig_mcicda" ini="$WINEPREFIX/drive_c/windows/system.ini" name=mcicda.dll
  if [ -n "$cue" ]; then
    if [ ! -f "$dll" ] || [ "$src/mcicda.c" -nt "$dll" ] || [ "$src/mcicda.rc" -nt "$dll" ]; then
      command -v i686-w64-mingw32-gcc >/dev/null && command -v i686-w64-mingw32-windres >/dev/null || {
        echo "no MinGW (i686-w64-mingw32-gcc): CD audio stays with Wine's mcicda" >&2; return; }
      mkdir -p "${dll%/*}"
      i686-w64-mingw32-windres "$src/mcicda.rc" -O coff -o "${dll%.dll}.res.o" &&
      i686-w64-mingw32-gcc -O2 -static-libgcc -shared -o "$dll" "$src/mcicda.c" "$src/mcicda.def" "${dll%.dll}.res.o" -lwinmm || {
        echo "cannot build $src: CD audio stays with Wine's mcicda" >&2; return; }
    fi
    name=mcicda_img.dll
    sys="$WINEPREFIX/drive_c/windows/syswow64"; [ -d "$sys" ] || sys="$WINEPREFIX/drive_c/windows/system32"
    cp -f "$dll" "$sys/$name"
    export ORIG_CDAUDIO_CUE="$(realpath "$cue")"
  fi
  [ -f "$ini" ] && sed -i "s/^cdaudio=.*/cdaudio=$name/I" "$ini" || true
}

# The volume label of the disc image (the first cue sheet of build/cd): the volume
# identifier of its ISO9660 primary volume descriptor.  Fails without an image.
_orig_volume_label() {
  local cue
  cue="$(compgen -G "$GAME_REPO/build/cd/*.cue" | head -n 1)" || return 1
  [ -n "$cue" ] || return 1
  python3 - "$cue" <<'PY'
import os, re, sys
cue = sys.argv[1]
text = open(cue, errors='replace').read()
name = re.search(r'FILE\s+"([^"]+)"', text) or re.search(r'FILE\s+(\S+)', text)
mode = re.search(r'TRACK\s+\d+\s+(\S+)', text)
if not name or not mode: sys.exit(1)
size, skip = {'MODE1/2048': (2048, 0), 'MODE1/2352': (2352, 16), 'MODE2/2352': (2352, 24)}.get(mode.group(1).upper(), (0, 0))
if not size: sys.exit(1)
with open(os.path.join(os.path.dirname(cue), name.group(1)), 'rb') as f:
    f.seek(16 * size + skip)
    pvd = f.read(2048)
if pvd[1:6] != b'CD001': sys.exit(1)
sys.stdout.write(pvd[40:72].decode('ascii', 'replace').rstrip(' '))
PY
}

# Unmounts a fuse mount, lazily when it stays busy; 0 when nothing is mounted there.
_orig_unmount() {
  for _ in 1 2 3 4 5 6 7 8 9 10; do
    findmnt -M "$1" >/dev/null || return 0
    fusermount3 -u "$1" 2>/dev/null || sleep 0.5
  done
  ! findmnt -M "$1" >/dev/null || fusermount3 -uz "$1"
}

run_orig_wine() {
  _orig_init DIR; _orig_parse "$@"
  _orig_need wine
  local pv="${ENVP}_WINEPREFIX" prefix
  prefix="${!pv:-$HOME/.cache/${WINE_NAME:-dos-recomp-wine}}"
  [ "$prefix" != "$HOME/.wine" ] || { echo "$pv must not be ~/.wine" >&2; exit 1; }
  [ -d "$DATA_DIR" ] || { echo "No game directory: $DATA_DIR" >&2; exit 1; }
  [ -f "$DATA_DIR/$WIN_EXE" ] || { echo "No $WIN_EXE in $DATA_DIR" >&2; exit 1; }
  if [ -n "$CD" ] && [ ! -d "$CD" ]; then
    echo "No disc directory: $CD (make disc makes build/disc, or pass --cd=none)" >&2
    exit 1
  fi
  export WINEPREFIX="$prefix" WINEDEBUG="${WINEDEBUG:--all}"
  # The setup's reg calls must not start explorer in the (fullscreen, Wine 11)
  # virtual desktop the previous run left in the registry.
  local ovr="mscoree=d;mshtml=d" reg_ovr="mscoree=d;mshtml=d;explorer.exe=d"
  if [ ! -d "$WINEPREFIX/dosdevices" ]; then
    echo "Creating the Wine prefix: $WINEPREFIX"
    WINEDLLOVERRIDES="$ovr" wineboot -u >/dev/null 2>&1 || true
  fi
  # D: is a directory: dosdevices/d: is the drive's root, dosdevices/d:: its Unix
  # device (a directory there gives no drive).  The type is mountmgr's, from
  # HKLM\Software\Wine\Drives, read when it starts; "d:"="cdrom" makes the directory
  # a CD-ROM for GetDriveTypeA (a new prefix has no entry, i.e. a hard disk).
  if [ -n "$CD" ]; then
    rm -f "$WINEPREFIX/dosdevices/d::"
    # the disc is read-only: a fuse-overlayfs mount with no upper layer (below)
    ln -sfn "$(realpath -m "$WRITE_ROOT/orig-wine/disc")" "$WINEPREFIX/dosdevices/d:"
    if ! WINEDLLOVERRIDES="$reg_ovr" wine reg query 'HKLM\Software\Wine\Drives' /v 'd:' 2>/dev/null | grep -qi cdrom; then
      WINEDLLOVERRIDES="$reg_ovr" wine reg add 'HKLM\Software\Wine\Drives' /v 'd:' /t REG_SZ /d cdrom /f >/dev/null 2>&1 || true
    fi
    echo "D: = $CD (cdrom)"
    _orig_cdaudio "$(ls "$GAME_REPO"/build/cd/*.cue 2>/dev/null | head -1)"
  else
    rm -f "$WINEPREFIX/dosdevices/d:" "$WINEPREFIX/dosdevices/d::"
    _orig_cdaudio ""
  fi
  local entry rkey rname rtype rdata
  for entry in ${WINE_REG[@]+"${WINE_REG[@]}"}; do
    IFS='|' read -r rkey rname rtype rdata <<< "$entry"
    WINEDLLOVERRIDES="$reg_ovr" wine reg add "$rkey" /v "$rname" /t "$rtype" /d "$rdata" /f /reg:32 >/dev/null 2>&1 ||
      echo "wine reg add $rkey $rname failed" >&2
  done
  # In a window the game would take the whole screen (or change its mode); a
  # virtual desktop is a window, and Wine follows the mode the game sets there.
  if [ "$HEADLESS" -eq 0 ] && [ -z "${WINE_DESKTOP:-}" ]; then
    WINE_DESKTOP=100x100
  fi
  if [ -n "${WINE_DESKTOP:-}" ]; then
    WINEDLLOVERRIDES="$reg_ovr" wine reg add 'HKCU\Software\Wine\Explorer' /v Desktop /d "$ENVP" /f >/dev/null 2>&1
    WINEDLLOVERRIDES="$reg_ovr" wine reg add 'HKCU\Software\Wine\Explorer\Desktops' /v "$ENVP" /d "$WINE_DESKTOP" /f >/dev/null 2>&1
  elif WINEDLLOVERRIDES="$reg_ovr" wine reg query 'HKCU\Software\Wine\Explorer' /v Desktop >/dev/null 2>&1; then
    WINEDLLOVERRIDES="$reg_ovr" wine reg delete 'HKCU\Software\Wine\Explorer' /v Desktop /f >/dev/null 2>&1 || true
  fi
  # mountmgr reads the drives (and winmm the MCI driver) when it starts: a server
  # left from wineboot or a previous run may not have seen d: or the new type.
  wineserver -k 2>/dev/null || true

  # the game's files under an overlay: the original never writes into them
  base="$WRITE_ROOT/orig-wine"
  # the mounts of an earlier run that was killed: rm would go through them
  if ! _orig_unmount "$base/merged" || ! _orig_unmount "$base/disc"; then
    echo "$base/merged or $base/disc is still mounted: unmount it by hand" >&2
    exit 1
  fi
  # the disc of an earlier run may be a read-only copy
  [ ! -d "$base/disc" ] || chmod -R u+w "$base/disc"
  rm -rf "$base/disc"
  [ "$KEEP" -eq 1 ] || rm -rf "$base"
  mkdir -p "$base/upper" "$base/work" "$base/merged"
  merged="$base/merged"
  if ! command -v fuse-overlayfs >/dev/null ||
     ! fuse-overlayfs -o "lowerdir=$(realpath "$DATA_DIR"),upperdir=$base/upper,workdir=$base/work" "$merged" 2>/dev/null; then
    echo "fuse-overlayfs is not available: running on a copy in $merged"
    cp -a --reflink=auto "$DATA_DIR/." "$merged/"
  fi
  # D:, the disc: a game that checks that it cannot write there (a CD) must fail,
  # and nothing it writes may reach build/disc
  # Its volume label (a game may check it) is the image's: Wine takes a directory's
  # from the file .windows-label in it, here in a layer of its own.
  if [ -n "$CD" ]; then
    mkdir -p "$base/disc" "$base/disc-label"
    _orig_volume_label > "$base/disc-label/.windows-label" || rm -f "$base/disc-label/.windows-label"
    if ! command -v fuse-overlayfs >/dev/null ||
       ! fuse-overlayfs -o "lowerdir=$base/disc-label:$(realpath "$CD")" "$base/disc" 2>/dev/null; then
      echo "fuse-overlayfs is not available: D: is a read-only copy in $base/disc"
      cp -a --reflink=auto "$(realpath "$CD")/." "$base/disc-label/." "$base/disc/"
      chmod -R a-w "$base/disc"
    fi
  fi
  trap 'set +e; cd /; kill ${GAME_PID:-} ${WATCH_PID:-} ${XVFB_PID:-} 2>/dev/null; wineserver -k 2>/dev/null; wineserver -w 2>/dev/null
        _orig_unmount "$merged"; _orig_unmount "$base/disc"
        [ -z "${XFILE:-}" ] || rm -f "$XFILE"' EXIT

  # Wine 11 marks the virtual desktop window fullscreen before the game sets its
  # mode (the desktop fills the screen and flashes).  A window manager's watcher
  # takes the fullscreen state off and sizes it as soon as it appears.  The
  # default desktop is a size no game asks for: Wine then sees the game's mode
  # change.  The placeholder is transparent at first, hiding the desktop's
  # startup, and is shown again after a second.
  WATCH_PID=""
  if [ "$HEADLESS" -eq 0 ] && [ -n "${WINE_DESKTOP:-}" ] && command -v wmctrl >/dev/null; then
    local existing w="${WINE_DESKTOP%x*}" h="${WINE_DESKTOP#*x}"
    existing="$(wmctrl -lx 2>/dev/null | awk 'tolower($3) ~ /^explorer\.exe\./ {printf "%s ", $1}' || true)"   # no window manager wmctrl can ask
    (
      set +e
      for _ in $(seq 1 600); do
        wid="$(wmctrl -lx 2>/dev/null | awk -v old="$existing" '
          tolower($3) ~ /^explorer\.exe\./ && index(" " old " ", " " $1 " ") == 0 {print $1; exit}')"
        if [ -n "$wid" ]; then
          command -v xprop >/dev/null &&
            xprop -id "$wid" -f _NET_WM_WINDOW_OPACITY 32c -set _NET_WM_WINDOW_OPACITY 0 2>/dev/null
          for _ in 1 2 3; do
            wmctrl -i -r "$wid" -b remove,fullscreen,maximized_vert,maximized_horz 2>/dev/null
            wmctrl -i -r "$wid" -e "0,0,0,$w,$h" 2>/dev/null
            sleep 0.05
          done
          if command -v xprop >/dev/null; then
            sleep 1
            xprop -id "$wid" -remove _NET_WM_WINDOW_OPACITY 2>/dev/null
          fi
          exit 0
        fi
        sleep 0.05
      done
    ) &
    WATCH_PID=$!
  fi

  local exe_dir="$merged/$(dirname "$WIN_EXE")" exe="$(basename "$WIN_EXE")"
  local -a run=(wine)
  [ -z "${WINE_CPUS:-}" ] || run=(taskset -c "$WINE_CPUS" wine)
  cd "$exe_dir"
  if [ "$HEADLESS" -eq 0 ]; then
    echo "${run[*]} $WIN_EXE (WINEPREFIX=$WINEPREFIX)"
    env -u WAYLAND_DISPLAY WINEDLLOVERRIDES="$ovr" "${run[@]}" "$exe"
    return
  fi
  _orig_need xdotool
  _orig_xvfb
  env -u WAYLAND_DISPLAY DISPLAY="$XDISPLAY" SDL_AUDIODRIVER=dummy \
    WINEDLLOVERRIDES="$ovr;winepulse.drv=d;winealsa.drv=d;wineoss.drv=d" \
    "${run[@]}" "$exe" >"$base/wine.log" 2>&1 &
  GAME_PID=$!
  echo "$exe (pid $GAME_PID) under Wine on Xvfb $XDISPLAY, log $base/wine.log"
  _orig_shots "$GAME_REPO/build/shots/orig-wine"
  kill "$GAME_PID" 2>/dev/null || true
  sleep 1; kill -9 "$GAME_PID" 2>/dev/null || true
  echo "== files the original wrote:"
  find "$base/upper" -type f -printf '  %s\t%P\n' | sort -k2 || true
}
