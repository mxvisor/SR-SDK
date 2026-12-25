# Building a port on Windows

A port is built on Windows 11 (or 10) in WSL2, with the compilers and libraries in a
Docker image: nothing but `git` and `make` is installed by hand. The result is a zip with a
native Windows program and the game's files, which runs without WSL and Docker.

This guide is the same for every port. `<game>` stands for the port's repository, for example
`https://github.com/mxvisor/<game>-recomp`.

You need:

- an image of your own copy of the game's disc: the build takes the original program and the
  data from it, and no repository holds them;
- about 6 GB of disk space for the Docker image, and up to 5 GB for each game.

## 1. WSL2 and Docker Desktop

1. In PowerShell run as administrator:

   ```powershell
   wsl --install -d Ubuntu
   ```

   Restart Windows if it asks to, then open **Ubuntu** from the Start menu and choose a user
   name and a password.
2. Install [Docker Desktop](https://www.docker.com/products/docker-desktop/) and start it.
3. In Docker Desktop, open **Settings → Resources → WSL integration**, turn on **Ubuntu**, and
   apply.

All the commands below are typed in the Ubuntu window. Check that Docker answers there, and
install the two tools:

```sh
docker version
sudo apt update
sudo apt install -y git make
```

## 2. The port and the disc image

Keep everything in the home directory of Ubuntu, not on `C:` (`/mnt/c`): a build there is
many times slower, and the files lose their permissions.

```sh
mkdir -p ~/<game>/iso
cd ~/<game>
git clone --recursive https://github.com/mxvisor/<game>-recomp.git
```

Copy the disc image into `iso`. In Explorer that directory is
`\\wsl.localhost\Ubuntu\home\<user>\<game>\iso`; or, from Ubuntu:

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

Once for all the games, make the Docker image. It downloads the toolchain:

```sh
make docker-image
```

Then build the game:

```sh
SRDK_DOCKER=1 SRDK_MOUNT=../iso make distrib
```

`SRDK_MOUNT` shows the directory of the disc image to the container, read-only.

## 4. Running the game

The zip is in `build/distrib`. Open that directory in Explorer:

```sh
cd build/distrib && explorer.exe .
```

Copy `<name>-x64.zip` to a directory on `C:`, unpack it there, and run `<name>-x64.exe`. The
zip holds the Linux program too; Windows does not need it. The program keeps its settings
(`<name>.cfg`) and the saves beside itself; F12 opens the port's own settings.

The zip contains the game's files. It is your own copy: do not pass it on.

To update a port later:

```sh
cd ~/<game>/<game>-recomp
git pull
git submodule update --init --recursive
SRDK_DOCKER=1 SRDK_MOUNT=../iso make distrib
```

## When something fails

| Message | What to do |
|---|---|
| `docker: command not found`, `Cannot connect to the Docker daemon` | Start Docker Desktop, and turn on the integration with Ubuntu (step 1) |
| `Docker image 'srdk-build' is missing` | `make docker-image` |
| `SR-SDK/scons/game.mk: No such file or directory` | The clone has no submodules: `git submodule update --init --recursive` |
| `SRDK_MOUNT is not a directory` | The disc image's directory is not where the command says: `../iso` is beside the repository |
| `no such disc image`, `no such patch` | The path or the name differs from the one in `game/distrib.cfg`; capital letters matter |
| `sha256 of ... is ..., expected ...` | The disc has another release of the game (another language or version, or a changed program). The port is made for the one its README names |
| `Killed`, or the compiler stops without a message | Out of memory: add `JOBS=2` to the command |

If that does not help, open an issue in the port's repository with the last 30 lines of the
output.
