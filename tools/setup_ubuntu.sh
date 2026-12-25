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

# Install what the build of a port needs on Ubuntu 24.04 or 26.04, in WSL or on a machine of its
# own: the compilers, LLVM, the Linux libraries, and SDL for MinGW-w64, which Ubuntu does not have.
# (26.04 has LLVM 22, 24.04 LLVM 20; a release is built with 26.04.)
#
#   setup_ubuntu.sh             for the Linux and the Windows programs (make linux|windows|distrib)
#   setup_ubuntu.sh --android   for the APK too (make apk): a JDK, the Android SDK and its NDK in
#                               $ANDROID_HOME (default ~/ANDROID_SDK, where `make` looks for them
#                               when the port is in ~/<game>/<game>-recomp)
#
# Run it as yourself: it asks for the password through sudo. What is already installed is kept,
# so it can be run again after a failure.

set -euo pipefail

SDL2_VERSION=2.32.10
SDL2_SHA256=83a5d74012311edc3c0d40ea6faecbe57ad692aa033fa5dc273cc937e3938ff2
SDL3_VERSION=3.4.22
SDL3_SHA256=ae41d22d9ce52214e9d691415caaa1205d9e3eedd0a903a87b0202dba73975c0
SDL2_MIXER_VERSION=2.8.2
SDL2_MIXER_SHA256=6872029bcca09b12985750d38de8865c66fbef5567715f0e4d89533ccaf3a0f2
CMDLINE_TOOLS_VERSION=11076708
CMDLINE_TOOLS_SHA256=2d2d50857e4eb553af5a6dc3ad507a17adf43d115264b1afc116f95c92e5e258
NDK_VERSION=28.2.13676358

MINGW=/usr/x86_64-w64-mingw32/sys-root/mingw
JDK=/usr/lib/jvm/java-21-openjdk-amd64

PACKAGES=(
    build-essential ca-certificates curl git make python3 python3-pil scons
    libsdl2-dev libsdl2-mixer-dev
    gcc-mingw-w64-x86-64-posix g++-mingw-w64-x86-64-posix
    ffmpeg fluid-soundfont-gm libarchive-tools 7zip
)
ANDROID_PACKAGES=(cmake ninja-build openjdk-21-jdk-headless unzip)

die() { echo "setup_ubuntu: $*" >&2; exit 1; }

android=
for arg in "$@"; do
    case $arg in
        --android) android=1 ;;
        -h|--help) sed -n '24,34p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) die "unknown option $arg (--android, --help)" ;;
    esac
done

system=$(. /etc/os-release 2>/dev/null && echo "${ID:-} ${VERSION_ID:-}") || true
case $system in
    "ubuntu 26.04") LLVM=22 ;;
    "ubuntu 24.04") LLVM=20 ;;
    *) die "this is for Ubuntu 24.04 or 26.04, not '$system'; the packages of other systems are in BUILDING_LINUX.md" ;;
esac
[ "$(uname -m)" = x86_64 ] || die "this is for x86-64, not $(uname -m)"
[ -z "${SUDO_USER:-}" ] || die "run it without sudo: it calls sudo itself"

as_root() {
    if [ "$(id -u)" = 0 ]; then "$@"; else sudo "$@"; fi
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

fetch() {   # <url> <file> <sha256>
    echo "==> $1"
    curl -fL --retry 3 --no-progress-meter -o "$work/$2" "$1"
    echo "$3  $work/$2" | sha256sum -c --quiet - || die "$1: the download is damaged, run the script again"
}

echo "==> packages"
as_root apt-get update
as_root env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    "${PACKAGES[@]}" "llvm-$LLVM" ${android:+"${ANDROID_PACKAGES[@]}"}

# the build calls LLVM's tools by their names without a version
as_root ln -sf "/usr/lib/llvm-$LLVM/bin/opt" "/usr/lib/llvm-$LLVM/bin/llc" /usr/local/bin/

stamp="SDL2 $SDL2_VERSION, SDL3 $SDL3_VERSION, SDL2_mixer $SDL2_MIXER_VERSION"
if [ "$(cat "$MINGW/.setup_ubuntu" 2>/dev/null)" = "$stamp" ]; then
    echo "==> SDL for MinGW-w64: already there"
else
    sdl=https://github.com/libsdl-org
    fetch "$sdl/SDL/releases/download/release-$SDL2_VERSION/SDL2-devel-$SDL2_VERSION-mingw.tar.gz" sdl2.tar.gz "$SDL2_SHA256"
    fetch "$sdl/SDL/releases/download/release-$SDL3_VERSION/SDL3-devel-$SDL3_VERSION-mingw.tar.gz" sdl3.tar.gz "$SDL3_SHA256"
    fetch "$sdl/SDL_mixer/releases/download/release-$SDL2_MIXER_VERSION/SDL2_mixer-devel-$SDL2_MIXER_VERSION-mingw.tar.gz" sdl2_mixer.tar.gz "$SDL2_MIXER_SHA256"
    as_root mkdir -p "$MINGW"
    for name in sdl2 sdl3 sdl2_mixer; do
        as_root tar -xzf "$work/$name.tar.gz" -C "$MINGW" --no-same-owner --strip-components=2 \
            --wildcards '*/x86_64-w64-mingw32/*'
    done
    echo "$stamp" | as_root tee "$MINGW/.setup_ubuntu" >/dev/null
fi

if [ -n "$android" ]; then
    sdk=${ANDROID_HOME:-$HOME/ANDROID_SDK}
    manager=$sdk/cmdline-tools/latest/bin/sdkmanager
    mkdir -p "$sdk"
    if [ ! -x "$manager" ]; then
        fetch "https://dl.google.com/android/repository/commandlinetools-linux-${CMDLINE_TOOLS_VERSION}_latest.zip" \
            tools.zip "$CMDLINE_TOOLS_SHA256"
        unzip -q "$work/tools.zip" -d "$work"
        mkdir -p "$sdk/cmdline-tools"
        rm -rf "$sdk/cmdline-tools/latest"
        mv "$work/cmdline-tools" "$sdk/cmdline-tools/latest"
    fi
    # tools/android_apk.py looks for the JDK there when there is no $JAVA_HOME
    [ -e "$sdk/jdk" ] || ln -s "$JDK" "$sdk/jdk"
    echo "==> the Android SDK in $sdk; Google asks you to accept its licence"
    JAVA_HOME=$JDK "$manager" --sdk_root="$sdk" "platforms;android-34" "build-tools;34.0.0" "ndk;$NDK_VERSION"
    [ -f "$sdk/ndk/$NDK_VERSION/build/cmake/android.toolchain.cmake" ] ||
        die "the NDK is not installed: the licence was not accepted, or the download failed; run the script again"
fi

echo
echo "Ready (LLVM $LLVM). In the port's directory: make distrib${android:+, make apk}"
if [ -n "$android" ] && [ "$sdk" != "$HOME/ANDROID_SDK" ]; then
    echo "The Android SDK is not in its default place: keep ANDROID_HOME=$sdk set for make apk."
fi
