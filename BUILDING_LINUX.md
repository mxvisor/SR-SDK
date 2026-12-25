# Building a port on Linux

This guide is the same for every port. `<game>` stands for the port's repository, for example
`https://github.com/mxvisor/<game>-recomp`. One Linux machine builds the Linux, the Windows
and the Android programs, either with the distribution's own packages or in a Docker image
that has them all. On Windows, see [`BUILDING_WINDOWS.md`](BUILDING_WINDOWS.md).

## 1. The port and the disc image

The build takes the original program and the data from an image of your own copy of the
game's disc: no repository holds them.

```sh
mkdir -p <game>/iso
cd <game>
git clone --recursive https://github.com/mxvisor/<game>-recomp.git
cd <game>-recomp
grep -E '^(image|patch|floppy)=' game*/distrib.cfg
```

The last command prints the files the build looks for, by their paths from the repository's
root; the port's README says more about them. Put them there:

- `image=` is the disc image: `.bin`/`.cue`, `.iso`, `.nrg`, `.mds`/`.mdf` or `.ccd`/`.img`.
  An `.iso` has no audio tracks, so a game with CD music needs one of the others. An image
  with another name is named once in the build command: `make linux image=../iso/MY_DISC.bin`
  (`image=default` goes back).
- `patch=` is an archive the build puts over the disc's files. It is needed as well.
- `floppy=` are the images of the floppy disks, of a game that came on them.

The build checks the original program against the SHA-256 in `game/recomp/`: another release
of the game is refused.

## 2a. With the distribution's packages

Fedora, for Linux and Windows:

```sh
sudo dnf install git make python3 python3-scons python3-pillow \
    gcc gcc-c++ libstdc++-static llvm \
    SDL2-devel SDL2_mixer-devel \
    mingw64-gcc mingw64-gcc-c++ mingw64-winpthreads-static \
    mingw64-SDL2 mingw64-SDL3 mingw64-SDL2_mixer \
    ffmpeg-free fluid-soundfont-gm bsdtar 7zip
```

Debian and Ubuntu, for Linux only: they have no SDL for MinGW-w64, so the Windows program is
built in Docker.

```sh
sudo apt install git make python3 python3-pil scons build-essential llvm \
    libsdl2-dev libsdl2-mixer-dev ffmpeg fluid-soundfont-gm libarchive-tools p7zip-full
```

What they are for:

| | |
|---|---|
| Python 3 and SCons, GCC or Clang, LLVM's `opt` and `llc` | every build |
| SDL2 and SDL2_mixer | the Linux program |
| MinGW-w64, with its SDL2, SDL2_mixer and static winpthreads | the Windows program |
| Pillow | the program's icon |
| ffmpeg | `make distrib-data`: the music |
| FluidR3_GM (`soundfont-fluid` on Arch, or the file in `$SR_SOUNDFONT`) | a game with MIDI music (`soundfont=` in its `game/distrib.cfg`) |
| bsdtar, 7z or unrar | a patch that is not a zip, some installers |
| the Android SDK with an NDK (`ANDROID_HOME`), a JDK, CMake, Ninja and curl | `make apk`; SDL itself is downloaded and built |

No D compiler is needed: llasm is translated by `llasm/llasm.py`.

```sh
make linux        # build/bin/x64-linux/<name>-x64
make windows      # build/bin/x64-windows/<name>-x64.exe, with the SDL DLLs
make distrib      # both, with the game's files: build/distrib/<name>-x64.zip
make apk          # Android, arm64
```

Do not run two of them at the same time: they share `build/`. The other targets are in
[`scons/README.md`](scons/README.md#the-make-targets).

## 2b. In Docker

With Docker the machine needs only `git` and `make`. The user must be allowed to use Docker
(the group `docker`). The image takes about 6 GB and is made once for all the games:

```sh
make docker-image
SRDK_DOCKER=1 SRDK_MOUNT=../iso make distrib
SRDK_DOCKER=1 SRDK_MOUNT=../iso make apk
```

`SRDK_MOUNT` shows the directory of the disc image to the container, read-only. More about
the image and its variables: [`tools/docker/README.md`](tools/docker/README.md).

## 3. Running the game

```sh
./run-sdl.sh      # the Linux program, on build/distrib/data; it writes into build/run
```

Or unpack `build/distrib/<name>-x64.zip` anywhere and run `<name>-x64` (`<name>-x64.exe` on
Windows): the program finds the game in its own directory. The zip and the APK contain the
game's files. They are your own copies: do not pass them on.

`make clean` removes what was built and keeps the unpacked disc. `make distclean` removes the
whole of `build/`, with the settings and the saves in `build/run`.
