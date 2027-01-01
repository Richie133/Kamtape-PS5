#!/usr/bin/env bash
# KamTape PS5 - run the app on the PC (Mesa surfaceless EGL) and save PNGs.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# usage: tools/host-snapshots.sh [output dir]
#
# Builds everything under src/ except the console platform layer for the PC
# and runs host/snapshot_main.cpp's tour.

set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source "$root/tools/ninja-build.sh"
cxx=$(command -v "${HOST_CXX:-clang++}")
cc=$(command -v "${HOST_CC:-clang}")
build="$root/build/host-snapshots${SANITIZE:+-sanitize-$SANITIZE}"
# SANITIZE=1: AddressSanitizer and UndefinedBehaviorSanitizer; SANITIZE=thread: ThreadSanitizer
sanitize=()
if [[ ${SANITIZE:-} == thread ]]; then
    sanitize=(-fsanitize=thread -g)
elif [[ -n ${SANITIZE:-} ]]; then
    sanitize=(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
fi
ninja_begin "$build/build.ninja"

sources=("$root/host/snapshot_main.cpp" "$root/host/platform_host.cpp" "$root/host/services_host.cpp"
         "$root/host/audio_host.cpp" "$root/host/http_host.cpp" "$root/host/hid_host.cpp"
         "$root/host/self_update_host.cpp")
while IFS= read -r -d '' source; do
    sources+=("$source")
done < <(find "$root/src" -type f \( -name '*.cpp' -o -name '*.c' \) \
    ! -path "$root/src/platform/*" ! -path "$root/src/runtime/*" ! -name main.cpp -print0 | sort -z)

objects=()
for source in "${sources[@]}"; do
    relative=${source#"$root/"}
    object="$build/obj/${relative//\//_}.o"
    if [[ $source == *.c ]]; then
        ninja_inputs=("$source" "$cc")
        ninja_edge CC "$object" "${compiler_cache[@]}" "$cc" -std=c11 -O2 -w "${sanitize[@]}" -I"$root/src" -DUPDATE_CHECK_NO_NETWORK \
            -MD -MF "$object.d" -c "$source" -o "$object"
    else
        ninja_inputs=("$source" "$cxx")
        ninja_edge CXX "$object" "${compiler_cache[@]}" "$cxx" -std=c++20 -O2 -Wall -Wextra "${sanitize[@]}" \
            -DGL_GLEXT_PROTOTYPES=1 -I"$root/src" -I"$root/host" -Wno-missing-field-initializers -MD -MF "$object.d" -c "$source" -o "$object"
    fi
    objects+=("$object")
done
ninja_inputs=("${objects[@]}")
ninja_edge LINK "$build/kt_snapshots" "$cxx" "${sanitize[@]}" "${objects[@]}" -lEGL -lGL -lavformat -lavcodec -lswscale -lswresample -lavutil -lm -lpthread -o "$build/kt_snapshots"
if ! ninja_run >"$build/build.log" 2>&1; then
    grep -E 'error|FAILED' -A6 "$build/build.log" | head -100 >&2
    exit 1
fi
grep -E 'warning' -A4 "$build/build.log" | head -60 >&2 || true

output=${1:-"$root/build/snapshots"}
mkdir -p "$output"
[[ ${SNAPSHOTS_BUILD_ONLY:-0} == 1 ]] && exit 0
KT_FIXTURES="$root/host/fixtures" EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe \
    "$build/kt_snapshots" "$root/assets" "$output"
