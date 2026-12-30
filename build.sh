#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#   ./build.sh            o que dá para compilar aqui: no Termux, o .apk; num PC, tudo
#   ./build.sh apk        dist/ShareScreen.apk, com o vapk
#   ./build.sh linux      dist/sharescreen-linux-x86_64
#   ./build.sh windows    dist/ShareScreen.exe, com o MinGW
# Baixa sozinho o que falta (SDK, NDK, vapk, FFmpeg) para ~/.cache/sharescreen. Para usar os
# seus: ANDROID_HOME e ANDROID_NDK_HOME.
set -euo pipefail
cd "$(dirname "$0")"

CACHE=${XDG_CACHE_HOME:-$HOME/.cache}/sharescreen
VAPK_COMMIT=5be899a2ba82ce0d3193fe594650b287a2f95454
FFMPEG=n6.1.2
NDK=r27c
TERMUX_NDK=r29
TERMUX_NDK_SHA256=9c42546e3ad2c65ba7e3cac8d9a952944534242e176bbf037703e83a2ac8c18d
BUILD_TOOLS=35
PLATFORM=34
mkdir -p "$CACHE" dist

on_termux() { [ -n "${TERMUX_VERSION:-}" ]; }
has() { command -v "$1" >/dev/null; }

need() { # need PACOTES... -- COMANDOS...
    local packages=()
    while [ "$1" != -- ]; do packages+=("$1"); shift; done
    shift
    for c in "$@"; do
        has "$c" && continue
        if on_termux; then
            pkg install -y "${packages[@]}"
            return
        fi
        echo "Falta $c. No Ubuntu: sudo apt install ${packages[*]}" >&2
        exit 1
    done
}

fetch() { # fetch URL ARQUIVO: só fica com o nome final se chegou inteiro
    [ -f "$2" ] && return
    echo "-- Baixando $1"
    curl -fL --retry 3 -o "$2.part" "$1"
    mv "$2.part" "$2"
}

get_sdk() {
    if [ -z "${ANDROID_HOME:-}" ] || [ ! -f "$ANDROID_HOME/platforms/android-$PLATFORM/android.jar" ]; then
        export ANDROID_HOME=$CACHE/sdk
        local jar=$ANDROID_HOME/platforms/android-$PLATFORM
        if [ ! -f "$jar/android.jar" ]; then
            fetch https://dl.google.com/android/repository/platform-34-ext7_r03.zip "$CACHE/platform.zip"
            mkdir -p "$jar"
            unzip -qoj "$CACHE/platform.zip" '*/android.jar' -d "$jar"
        fi
    fi
    export ANDROID_SDK=$ANDROID_HOME
    on_termux && return # aapt2, d8, zipalign e apksigner vêm do pkg
    local tools
    tools=$(ls -d "$ANDROID_HOME"/build-tools/* 2>/dev/null | sort -V | tail -1 || true)
    if [ -z "$tools" ]; then
        fetch https://dl.google.com/android/repository/build-tools_r${BUILD_TOOLS}_linux.zip "$CACHE/build-tools.zip"
        mkdir -p "$ANDROID_HOME/build-tools"
        unzip -qo "$CACHE/build-tools.zip" -d "$ANDROID_HOME/build-tools"
        tools=$(ls -d "$ANDROID_HOME"/build-tools/* | tail -1)
    fi
    export PATH=$tools:$PATH
}

get_ndk() {
    [ -n "${ANDROID_NDK_HOME:-}" ] && return
    if on_termux; then
        # o NDK do Google não roda em celulares; este é o mesmo, compilado para eles por terceiros
        [ "$(uname -m)" = aarch64 ] || { echo "No Termux é preciso um aparelho de 64 bits" >&2; exit 1; }
        export ANDROID_NDK_HOME=$CACHE/android-ndk-$TERMUX_NDK
        [ -d "$ANDROID_NDK_HOME" ] && return
        fetch "https://github.com/HomuHomu833/android-ndk-custom/releases/download/$TERMUX_NDK/android-ndk-$TERMUX_NDK-aarch64-linux-android.tar.xz" "$CACHE/ndk.tar.xz"
        echo "$TERMUX_NDK_SHA256  $CACHE/ndk.tar.xz" | sha256sum -c - || { rm "$CACHE/ndk.tar.xz"; exit 1; }
        rm -rf "$CACHE/ndk.new" && mkdir "$CACHE/ndk.new"
        tar xJf "$CACHE/ndk.tar.xz" -C "$CACHE/ndk.new"
        mv "$CACHE"/ndk.new/* "$ANDROID_NDK_HOME"
        rm "$CACHE/ndk.tar.xz"
    else
        export ANDROID_NDK_HOME=$CACHE/android-ndk-$NDK
        [ -d "$ANDROID_NDK_HOME" ] && return
        fetch "https://dl.google.com/android/repository/android-ndk-$NDK-linux.zip" "$CACHE/ndk.zip"
        rm -rf "$CACHE/ndk.new"
        unzip -q "$CACHE/ndk.zip" -d "$CACHE/ndk.new"
        mv "$CACHE"/ndk.new/* "$ANDROID_NDK_HOME"
        rm "$CACHE/ndk.zip"
    fi
}

get_vapk() {
    local dir=$CACHE/vapk-$VAPK_COMMIT flags=
    if [ ! -x "$dir/build/vapk" ]; then
        fetch "https://github.com/trindadedev13/vapk/archive/$VAPK_COMMIT.tar.gz" "$dir.tar.gz"
        mkdir -p "$dir"
        tar xzf "$dir.tar.gz" -C "$dir" --strip-components=1
        # o vapk é escrito para a libc do Android; na glibc, struct DIR tem outro nome
        on_termux || flags="-D__dirstream=DIR -include fcntl.h"
        cmake -S "$dir" -B "$dir/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="$flags" >/dev/null
        cmake --build "$dir/build" >/dev/null
    fi
    export PATH=$dir/build:$PATH
}

# chamado pelo vapk, uma vez para cada ABI
build_native() {
    # shellcheck disable=SC2086
    cmake -S . -B ".build/$1" ${GENERATOR:-} -DANDROID_ABI="$1" -DANDROID_PLATFORM=android-26 \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
        -DCMAKE_BUILD_TYPE=Release
    cmake --build ".build/$1" --parallel
}

build_apk() {
    need openjdk-21 aapt2 d8 apksigner aapt cmake make clang zip unzip curl tar xz-utils -- \
        java javac jar keytool cmake make zip unzip curl tar xz
    get_sdk
    get_ndk
    get_vapk
    on_termux && need aapt2 d8 apksigner aapt -- aapt2 d8 apksigner zipalign
    # Guarde este arquivo: o Android só atualiza um app assinado com a mesma chave.
    [ -f sharescreen.keystore ] || keytool -genkeypair -keystore sharescreen.keystore -alias sharescreen \
        -storepass sharescreen -keypass sharescreen -dname CN=ShareScreen -keyalg RSA -keysize 2048 -validity 9999
    rm -f .build/*.apk
    vapk run .
    [ -f .build/signed.apk ] || { echo "O vapk não gerou o .apk" >&2; exit 1; }
    cp .build/signed.apk dist/ShareScreen.apk
    echo "-- dist/ShareScreen.apk"
}

get_ffmpeg() { # get_ffmpeg SISTEMA OPÇÕES...: só o decodificador de H.264
    local system=$1 dir=$CACHE/ffmpeg-$FFMPEG
    shift
    FFMPEG_DIR=$dir/$system
    [ -f "$FFMPEG_DIR/lib/libavcodec.a" ] && return
    fetch "https://github.com/FFmpeg/FFmpeg/archive/refs/tags/$FFMPEG.tar.gz" "$dir.tar.gz"
    [ -d "$dir/src" ] || { mkdir -p "$dir/src" && tar xzf "$dir.tar.gz" -C "$dir/src" --strip-components=1; }
    mkdir -p "$dir/build-$system"
    (cd "$dir/build-$system"
        ../src/configure --prefix="$FFMPEG_DIR" --disable-everything --disable-programs --disable-doc \
            --disable-network --disable-autodetect --disable-avdevice --disable-avformat --disable-avfilter \
            --disable-swscale --disable-swresample --disable-postproc --disable-debug --enable-pic \
            --enable-decoder=h264 --enable-parser=h264 "$@"
        make -j"$(nproc)" install)
}

build_linux() {
    need build-essential cmake nasm curl xorg-dev libwayland-dev libxkbcommon-dev -- cc cmake nasm curl make
    get_ffmpeg linux
    cmake -S . -B .build/linux -DFFMPEG_DIR="$FFMPEG_DIR"
    cmake --build .build/linux --parallel
    (cd .build/linux && ctest --output-on-failure)
    cp .build/linux/sharescreen "dist/sharescreen-linux-$(uname -m)"
}

build_windows() {
    need build-essential mingw-w64 cmake nasm curl -- x86_64-w64-mingw32-gcc cmake nasm curl make
    get_ffmpeg windows --arch=x86_64 --target-os=mingw32 --cross-prefix=x86_64-w64-mingw32- \
        --enable-cross-compile --disable-w32threads --enable-pthreads
    cmake -S . -B .build/windows -DFFMPEG_DIR="$FFMPEG_DIR" -DCMAKE_SYSTEM_NAME=Windows \
        -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres \
        -DCMAKE_FIND_ROOT_PATH=/usr/x86_64-w64-mingw32 -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER
    cmake --build .build/windows --parallel
    cp .build/windows/sharescreen.exe dist/ShareScreen.exe
}

case ${1:-all} in
    native) build_native "$2" ;;
    apk) build_apk ;;
    linux) build_linux ;;
    windows) build_windows ;;
    all)
        build_apk
        on_termux || { build_linux; build_windows; }
        ;;
    *) sed -n '3,8s/^# *//p' "$0"; exit 1 ;;
esac
