#!/bin/bash
set -euo pipefail
artwork=$1
output=$2
iconset="${output%.icns}.iconset"
mkdir -p "$iconset"
for points in 16 32 128 256 512; do
    for scale in 1 2; do
        suffix=""
        if [[ $scale == 2 ]]; then suffix="@2x"; fi
        pixels=$((points * scale))
        rsvg-convert -w "$pixels" -h "$pixels" "$artwork" \
            -o "$iconset/icon_${points}x${points}${suffix}.png"
    done
done
iconutil -c icns "$iconset" -o "$output"
