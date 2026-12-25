# Building a port on Windows

A port is built on Windows 11 (or 10) in WSL2, the Linux inside Windows: a script installs the
compilers and libraries there, and one command makes the port. The result is a zip with a native
Windows program and the game's files, which runs without WSL.

This guide is the same for every port. `<game>` stands for the port's repository, for example
`https://github.com/mxvisor/<game>-recomp`.

You need:

- an image of your own copy of the game's disc: the build takes the original program and the
  data from it, and no repository holds them;
- about 5 GB of disk space for Ubuntu with the tools, and up to 5 GB for each game.

## 1. Ubuntu 26.04 in WSL2

In PowerShell run as administrator:

```powershell
wsl --install -d Ubuntu-26.04
```

Restart Windows if it asks to, then open **Ubuntu 26.04** from the Start menu and choose a user
name and a password. It has to be Ubuntu 26.04 or 24.04: the script of step 3 needs one of them,
and 26.04 is what the releases are built with (24.04 works too, with LLVM 20 instead of 22; for it
use `-d Ubuntu-24.04` and open **Ubuntu 24.04**). `wsl --list --verbose` shows what you have;
another Ubuntu can stay beside it.

Ubuntu goes to `C:`. To put it on another drive, run instead:

```powershell
wsl --install -d Ubuntu-26.04 --no-launch --web-download --location D:\WSL\Ubuntu-26.04
```

and then open **Ubuntu 26.04** from the Start menu.

All the commands below are typed in the Ubuntu window. Keep it open until a command ends: soon
after the last window is closed WSL stops, and the build with it.

## 2. The port and the disc image

Keep everything in the home directory of Ubuntu, not on `C:` (`/mnt/c`): a build there is
many times slower, and the files lose their permissions.

```sh
sudo apt update && sudo apt install -y git
mkdir -p ~/<game>/iso
cd ~/<game>
git clone --recursive https://github.com/mxvisor/<game>-recomp.git
```

Copy the disc image into `iso`. In Explorer that directory is
`\\wsl.localhost\Ubuntu-26.04\home\<user>\<game>\iso`; or, from Ubuntu:

```sh
cp /mnt/c/Users/<user>/Downloads/GAME.* ~/<game>/iso/
```

```
~/<game>/
  iso/              the disc image, with its .cue, .mdf or other files
  <game>-recomp/    the repository
```

Which files the build looks for is in `game/distrib.cfg` of the repository; the port's README
says more about them:

```sh
cd ~/<game>/<game>-recomp
grep -E '^(image|patch|floppy)=' game*/distrib.cfg
```

The paths start from the repository, so `../iso/` is the directory made above. When there is one
more in the path, as in `../iso/cd/GAME.img`, make it too (`mkdir ~/<game>/iso/cd`) and move the
files there.

- `image=` is the disc image: `.bin`/`.cue`, `.iso`, `.nrg`, `.mds`/`.mdf` or `.ccd`/`.img`.
  An `.iso` has no audio tracks, so a game with CD music needs one of the others. Give your
  image the name in the file, or name yours once in the build command:
  `image=../iso/MY_DISC.bin`.
- `patch=` is an archive the build puts over the disc's files. It is needed as well.
- `floppy=` are the images of the floppy disks, of a game that came on them.

## 3. The build

Install the tools, once for all the games. The script asks for your password:

```sh
cd ~/<game>/<game>-recomp
SR-SDK/tools/setup_ubuntu.sh
```

Then build the game:

```sh
make distrib
```

If the build is interrupted, run the same command again: it goes on from what is done.

## 4. Running the game

The zip is in `build/distrib`. Open that directory in Explorer:

```sh
cd build/distrib && explorer.exe .
```

Copy `<name>-x64.zip` to a directory on `C:`, unpack it there, and run `<name>-x64.exe` in the
directory `<name>-x64`. The program keeps its settings (`<name>.cfg`) and the saves beside itself,
so do not put it into `Program Files`; F12 opens the port's own settings. The zip holds the Linux
program too; Windows does not need it.

The zip contains the game's files. It is your own copy: do not pass it on.

To update a port later:

```sh
cd ~/<game>/<game>-recomp
git pull
git submodule update --init --recursive
SR-SDK/tools/setup_ubuntu.sh
make distrib
```

The script changes nothing when the tools are up to date.

## When something fails

| Message | What to do |
|---|---|
| `this is for Ubuntu 24.04 or 26.04, not ...` | The window is of another Linux: install Ubuntu 26.04 beside it (step 1) |
| `make: command not found`, `toolchain of device ...: missing ...` | `SR-SDK/tools/setup_ubuntu.sh` |
| `SR-SDK/scons/game.mk: No such file or directory` | The clone has no submodules: `git submodule update --init --recursive` |
| `no such disc image`, `no such patch` | The path or the name differs from the one in `game/distrib.cfg`; capital letters matter |
| `sha256 of ... is ..., expected ...` | The disc has another release of the game (another language or version, or a changed program). The port is made for the one its README names |
| `Killed`, or the compiler stops without a message | Out of memory: `make distrib JOBS=2` |
| `Terminated` | WSL was stopped: keep the Ubuntu window open, and run the command again |

If that does not help, open an issue in the port's repository with the last 30 lines of the
output.
