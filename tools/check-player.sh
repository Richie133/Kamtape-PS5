#!/usr/bin/env bash
# Local media only. Generate two 15-second test patterns with a mono tone.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/player
ffmpeg -nostdin -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=24 \
    -f lavfi -i sine=frequency=450:sample_rate=44100 -t 15 -c:v libx264 -preset ultrafast \
    -c:a aac build/player/clip.mp4
ffmpeg -nostdin -loglevel error -y -i build/player/clip.mp4 -c:v libvpx -b:v 1M \
    -deadline realtime -cpu-used 8 -c:a libopus build/player/clip.webm
for file in build/player/clip.{mp4,webm}; do
    echo "Checking $file"
    KT_TEST_MEDIA="$PWD/$file" KT_CHECK_PLAYER=1 bash tools/host-snapshots.sh
done
