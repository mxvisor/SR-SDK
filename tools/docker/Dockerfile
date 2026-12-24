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

FROM ubuntu:26.04@sha256:a8417def3fc37c2d8cf513fe69ef871d415a45a27847779fae461c5047710edd

ARG SDL2_MINGW_VERSION=2.32.10
ARG SDL2_MINGW_SHA256=83a5d74012311edc3c0d40ea6faecbe57ad692aa033fa5dc273cc937e3938ff2
ARG SDL3_MINGW_VERSION=3.4.22
ARG SDL3_MINGW_SHA256=ae41d22d9ce52214e9d691415caaa1205d9e3eedd0a903a87b0202dba73975c0
ARG SDL2_MIXER_MINGW_VERSION=2.8.2
ARG SDL2_MIXER_MINGW_SHA256=6872029bcca09b12985750d38de8865c66fbef5567715f0e4d89533ccaf3a0f2
ARG ANDROID_CMDLINE_TOOLS_VERSION=11076708
ARG ANDROID_CMDLINE_TOOLS_SHA256=2d2d50857e4eb553af5a6dc3ad507a17adf43d115264b1afc116f95c92e5e258
ARG SDL2_ANDROID_VERSION=2.30.11
ARG SDL2_ANDROID_SHA256=8b8d4aef2038533da814965220f88f77d60dfa0f32685f80ead65e501337da7f
ARG SDL2_MIXER_ANDROID_VERSION=2.8.1
ARG SDL2_MIXER_ANDROID_SHA256=cb760211b056bfe44f4a1e180cc7cb201137e4d1572f2002cc1be728efd22660
ARG ANDROID_NDK_VERSION=28.2.13676358

ENV DEBIAN_FRONTEND=noninteractive \
    ANDROID_HOME=/opt/android-sdk \
    ANDROID_NDK_HOME=/opt/android-sdk/ndk/28.2.13676358 \
    JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64 \
    GRADLE_USER_HOME=/opt/gradle-home

SHELL ["/bin/bash", "-o", "pipefail", "-c"]

RUN apt-get update && \
    apt-get install -y --no-install-recommends \
        binutils \
        binutils-mingw-w64-x86-64 \
        build-essential \
        ca-certificates \
        cmake \
        curl \
        ffmpeg \
        fluid-soundfont-gm \
        g++-mingw-w64-x86-64-posix \
        gcc-mingw-w64-x86-64-posix \
        genisoimage \
        git \
        libarchive-tools \
        libsdl2-dev \
        libsdl2-mixer-dev \
        llvm-22 \
        make \
        mingw-w64-x86-64-dev \
        ninja-build \
        openjdk-21-jdk-headless \
        p7zip-full \
        python3 \
        python3-pil \
        python3-pip \
        python3-venv \
        scons \
        unrar-free \
        unzip \
        xorriso \
        zip && \
    update-alternatives --set x86_64-w64-mingw32-gcc \
        /usr/bin/x86_64-w64-mingw32-gcc-posix && \
    update-alternatives --set x86_64-w64-mingw32-g++ \
        /usr/bin/x86_64-w64-mingw32-g++-posix && \
    ln -s /usr/lib/llvm-22/bin/opt /usr/local/bin/opt && \
    ln -s /usr/lib/llvm-22/bin/llc /usr/local/bin/llc && \
    rm -rf /var/lib/apt/lists/* /var/cache/apt/archives/*.deb

RUN set -eux; \
    prefix=/usr/x86_64-w64-mingw32/sys-root/mingw; \
    mkdir -p "$prefix" /opt/srdk-downloads; \
    curl -fsSL \
        "https://github.com/libsdl-org/SDL/releases/download/release-${SDL2_MINGW_VERSION}/SDL2-devel-${SDL2_MINGW_VERSION}-mingw.tar.gz" \
        -o /opt/srdk-downloads/sdl2.tar.gz; \
    echo "${SDL2_MINGW_SHA256}  /opt/srdk-downloads/sdl2.tar.gz" | sha256sum -c -; \
    curl -fsSL \
        "https://github.com/libsdl-org/SDL/releases/download/release-${SDL3_MINGW_VERSION}/SDL3-devel-${SDL3_MINGW_VERSION}-mingw.tar.gz" \
        -o /opt/srdk-downloads/sdl3.tar.gz; \
    echo "${SDL3_MINGW_SHA256}  /opt/srdk-downloads/sdl3.tar.gz" | sha256sum -c -; \
    curl -fsSL \
        "https://github.com/libsdl-org/SDL_mixer/releases/download/release-${SDL2_MIXER_MINGW_VERSION}/SDL2_mixer-devel-${SDL2_MIXER_MINGW_VERSION}-mingw.tar.gz" \
        -o /opt/srdk-downloads/sdl2-mixer.tar.gz; \
    echo "${SDL2_MIXER_MINGW_SHA256}  /opt/srdk-downloads/sdl2-mixer.tar.gz" | sha256sum -c -; \
    for archive in /opt/srdk-downloads/*.tar.gz; do \
        tar -xzf "$archive" -C "$prefix" --strip-components=2 \
            --wildcards '*/x86_64-w64-mingw32/*'; \
    done; \
    test -f "$prefix/bin/SDL2.dll"; \
    test -f "$prefix/bin/SDL3.dll"; \
    test -f "$prefix/bin/SDL2_mixer.dll"; \
    test -f "$prefix/lib/libSDL2.dll.a"; \
    test -f "$prefix/lib/libSDL2main.a"; \
    test -f "$prefix/lib/libSDL3.dll.a"; \
    test -f "$prefix/lib/libSDL2_mixer.dll.a"; \
    test -f "$prefix/include/SDL2/SDL.h"; \
    test -f "$prefix/include/SDL2/SDL_mixer.h"; \
    test -f "$prefix/include/SDL3/SDL.h"; \
    test -f /usr/x86_64-w64-mingw32/lib/libwinpthread.a; \
    rm -rf /opt/srdk-downloads

RUN set -eux; \
    mkdir -p "$ANDROID_HOME/cmdline-tools/latest" /opt/srdk-downloads \
        /opt/srdk-sources; \
    curl -fsSL \
        "https://dl.google.com/android/repository/commandlinetools-linux-${ANDROID_CMDLINE_TOOLS_VERSION}_latest.zip" \
        -o /opt/srdk-downloads/android-command-line-tools.zip; \
    echo "${ANDROID_CMDLINE_TOOLS_SHA256}  /opt/srdk-downloads/android-command-line-tools.zip" | sha256sum -c -; \
    unzip -q /opt/srdk-downloads/android-command-line-tools.zip \
        -d /opt/srdk-downloads/android-command-line-tools; \
    cp -a /opt/srdk-downloads/android-command-line-tools/cmdline-tools/. \
        "$ANDROID_HOME/cmdline-tools/latest/"; \
    set +o pipefail; \
    yes | "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$ANDROID_HOME" --licenses >/dev/null; \
    license_status=${PIPESTATUS[1]}; \
    set -o pipefail; \
    test "$license_status" -eq 0; \
    "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$ANDROID_HOME" \
        "platforms;android-34" \
        "build-tools;34.0.0" \
        "ndk;${ANDROID_NDK_VERSION}"; \
    curl -fsSL \
        "https://github.com/libsdl-org/SDL/releases/download/release-${SDL2_ANDROID_VERSION}/SDL2-${SDL2_ANDROID_VERSION}.tar.gz" \
        -o "/opt/srdk-sources/SDL2-${SDL2_ANDROID_VERSION}.tar.gz"; \
    echo "${SDL2_ANDROID_SHA256}  /opt/srdk-sources/SDL2-${SDL2_ANDROID_VERSION}.tar.gz" | sha256sum -c -; \
    curl -fsSL \
        "https://github.com/libsdl-org/SDL_mixer/releases/download/release-${SDL2_MIXER_ANDROID_VERSION}/SDL2_mixer-${SDL2_MIXER_ANDROID_VERSION}.tar.gz" \
        -o "/opt/srdk-sources/SDL2_mixer-${SDL2_MIXER_ANDROID_VERSION}.tar.gz"; \
    echo "${SDL2_MIXER_ANDROID_SHA256}  /opt/srdk-sources/SDL2_mixer-${SDL2_MIXER_ANDROID_VERSION}.tar.gz" | sha256sum -c -; \
    test -f "$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake"; \
    rm -rf /opt/srdk-downloads

COPY android/app.gradle /opt/srdk-app.gradle

RUN set -eux; \
    project=/opt/srdk-gradle; \
    tar -xzf "/opt/srdk-sources/SDL2-${SDL2_ANDROID_VERSION}.tar.gz" -C /opt; \
    cp -a "/opt/SDL2-${SDL2_ANDROID_VERSION}/android-project/." "$project/"; \
    cp /opt/srdk-app.gradle "$project/app/build.gradle"; \
    sed -i 's/gradle-8\.1\.1-bin/gradle-8.5-bin/' \
        "$project/gradle/wrapper/gradle-wrapper.properties"; \
    cd "$project"; \
    ./gradlew assembleDebug --no-daemon -PgameApplicationId=io.github.mxvisor.srdk.warmup; \
    rm -rf "/opt/SDL2-${SDL2_ANDROID_VERSION}" "$project" /opt/srdk-app.gradle; \
    mv "$GRADLE_USER_HOME" /opt/gradle-home-cache; \
    chmod -R a+rX /opt/gradle-home-cache

ENV GRADLE_USER_HOME=/tmp/srdk-gradle-home \
    SRDK_GRADLE_CACHE=/opt/gradle-home-cache \
    SRDK_SDL_SOURCES=/opt/srdk-sources

RUN set -eux; \
    { \
        echo 'SR-SDK Docker build toolchain'; \
        echo; \
        echo "Ubuntu: $(sed -n 's/^VERSION=//p' /etc/os-release | tr -d '\"')"; \
        echo "SDL2 MinGW: ${SDL2_MINGW_VERSION} sha256:${SDL2_MINGW_SHA256}"; \
        echo "SDL3 MinGW: ${SDL3_MINGW_VERSION} sha256:${SDL3_MINGW_SHA256}"; \
        echo "SDL2_mixer MinGW: ${SDL2_MIXER_MINGW_VERSION} sha256:${SDL2_MIXER_MINGW_SHA256}"; \
        echo "Android command-line tools: ${ANDROID_CMDLINE_TOOLS_VERSION} sha256:${ANDROID_CMDLINE_TOOLS_SHA256}"; \
        echo "Android NDK: ${ANDROID_NDK_VERSION}"; \
        echo "SDL2 Android: ${SDL2_ANDROID_VERSION} sha256:${SDL2_ANDROID_SHA256}"; \
        echo "SDL2_mixer Android: ${SDL2_MIXER_ANDROID_VERSION} sha256:${SDL2_MIXER_ANDROID_SHA256}"; \
        echo; \
        "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" --list_installed; \
        echo; \
        dpkg-query -W -f='${Package} ${Version}\n' \
            build-essential gcc-mingw-w64-x86-64-posix g++-mingw-w64-x86-64-posix \
            llvm-22 openjdk-21-jdk-headless scons libsdl2-dev libsdl2-mixer-dev; \
    } > /opt/srdk-toolchain.txt

LABEL org.opencontainers.image.title="SR-SDK build toolchain" \
      org.opencontainers.image.description="Build environment for SR-SDK DOS and Windows game ports" \
      org.opencontainers.image.base.name="ubuntu:26.04"

WORKDIR /work
