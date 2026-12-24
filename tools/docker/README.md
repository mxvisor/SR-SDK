# Docker build image

The image is a build environment for a game repository with this SDK. It contains
the Linux and MinGW toolchains, SDL for MinGW, the Android SDK/NDK/JDK and the
utilities used to make releases and unpack disc images. Wine and Xvfb are not
included.

Build the local `srdk-build` image from the game's repository:

```sh
make docker-image
```

Build with the image explicitly:

```sh
SRDK_DOCKER=1 make linux windows
SRDK_DOCKER=1 SRDK_MOUNT=../iso make distrib
SRDK_DOCKER=1 SRDK_MOUNT=../iso make apk
```

`SRDK_DOCKER=auto` is the default. It stays on the host when the tool required by
the requested target is present, and uses Docker when SCons, MinGW or the Android
SDK is missing. `SRDK_DOCKER=0` always keeps the build on the host.
`SRDK_DOCKER_IMAGE` changes the local image name from `srdk-build`.

Only the game repository and `SRDK_MOUNT` are bind-mounted. `SRDK_MOUNT` is a
directory outside the repository whose position relative to the repository must
match paths such as `image=../iso/...` and `patch=../iso/...`; it is mounted
read-only. Builds write only below the repository's `build/` and run as the
host UID/GID.

`make test`, `run-sdl.sh`, `run-sdl-wine.sh` and the regression scripts remain
host tools. Wine, Xvfb and display automation belong to the later test image.

On Windows, run this in WSL2 and keep the repository on WSL's ext4 filesystem.
Do not bind-mount the repository from `C:\`.
