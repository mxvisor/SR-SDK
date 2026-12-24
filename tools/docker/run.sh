#!/usr/bin/env bash
#
# Copyright (C) 2026 mxvisor
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

set -euo pipefail

image=${SRDK_DOCKER_IMAGE:-srdk-build}
root=$(pwd -P)

if ! command -v docker >/dev/null 2>&1; then
    echo "SR-SDK: Docker is required; install Docker or use SRDK_DOCKER=0" >&2
    exit 1
fi
if ! docker image inspect "$image" >/dev/null 2>&1; then
    echo "SR-SDK: Docker image '$image' is missing; run 'make docker-image'" >&2
    exit 1
fi
if [ ! -f game/game.cfg ] || [ ! -d SR-SDK ]; then
    echo "SR-SDK: run this from a game repository" >&2
    exit 1
fi

docker_args=(
    run --rm
    --user "$(id -u):$(id -g)"
    --env HOME=/tmp/srdk-home
    --env TMPDIR=/tmp/srdk-tmp
    --env SRDK_IN_CONTAINER=1
    --mount "type=bind,source=$root,target=/work"
)

if [ -n "${BUILD_DIR:-}" ]; then
    docker_args+=(--env "BUILD_DIR=$BUILD_DIR")
fi

if [ -n "${SRDK_MOUNT:-}" ]; then
    mount_source=$(realpath "$SRDK_MOUNT")
    if [ ! -d "$mount_source" ]; then
        echo "SR-SDK: SRDK_MOUNT is not a directory: $mount_source" >&2
        exit 1
    fi
    mount_relative=$(realpath --relative-to="$root" "$mount_source")
    mount_target=$(realpath -m "/work/$mount_relative")
    if [[ "$mount_target" == / || "$mount_target" == /work || "$mount_target" == /work/* ]]; then
        echo "SR-SDK: SRDK_MOUNT must be outside the game repository: $SRDK_MOUNT" >&2
        exit 1
    fi
    docker_args+=(--mount "type=bind,source=$mount_source,target=$mount_target,readonly")
fi

prepare_apk=0
for argument in "$@"; do
    if [ "$argument" = apk ]; then
        prepare_apk=1
        break
    fi
done
docker_args+=(--env "SRDK_PREPARE_APK=$prepare_apk")

inside_script='
set -eu
mkdir -p "$HOME" "$TMPDIR"
if [ "$SRDK_PREPARE_APK" = 1 ]; then
    mkdir -p "$GRADLE_USER_HOME"
    cp -R "$SRDK_GRADLE_CACHE/." "$GRADLE_USER_HOME/"
fi
exec make "$@"
'

exec docker "${docker_args[@]}" \
    --workdir /work \
    "$image" bash -lc "$inside_script" srdk-container "$@"
