#!/bin/bash
# Run on a native Apple Silicon Mac with Xcode command-line tools and a GUI
# session for the playback self-test. Everything else is installed locally.
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
support="$repo/scripts/macos"
[[ $(uname -s) == Darwin && $(uname -m) == arm64 ]] || { echo "Requires Apple Silicon macOS" >&2; exit 1; }
xcrun --find clang >/dev/null
work=$(mktemp -d /private/tmp/frame-build.XXXXXXXX)
echo "Building in $work (retained on failure)"
cd "$work"
prefix="$work/toolchain"
# Name the exact build: the version-only URL moves to each conda-forge rebuild.
curl --fail --location --retry 3 https://conda.anaconda.org/conda-forge/osx-arm64/micromamba-2.10.0-0.tar.bz2 -o mamba.tar.bz2
echo 'acef4eaab19ec2174ad5a449e5aad981ca326270db819502ff096a92fc31caa6  mamba.tar.bz2' | shasum -a 256 -c -
tar -xjf mamba.tar.bz2 bin/micromamba
bin/micromamba --no-rc create -y -r "$work/mamba" -p "$prefix" -f "$support/osx-arm64.lock"
export PATH="$prefix/bin:/usr/bin:/bin:/usr/sbin:/sbin"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
jobs=$(sysctl -n hw.ncpu)

# The packaged libmpv omits the CFString helpers used by Core Audio.
git clone --quiet --depth 1 --branch v0.42.0 https://github.com/mpv-player/mpv.git mpv
[[ $(git -C mpv rev-parse HEAD) == b0841e8c4d156b8403dc1876c4cbd9011eb583f3 ]]
git -C mpv apply "$support/mpv-coreaudio.patch"
CFLAGS="-I$prefix/include" LDFLAGS="-L$prefix/lib -Wl,-rpath,$prefix/lib $prefix/lib/libiconv.dylib -framework Foundation" \
    meson setup mpv-build mpv --buildtype=release -Dlibmpv=true -Dcplayer=false \
        -Dswift-build=disabled -Dcocoa=disabled -Dplain-gl=enabled -Dgpl=true
ninja -C mpv-build -j "$jobs" libmpv.2.dylib
# Replace the environment's hard link without modifying the package cache.
cp mpv-build/libmpv.2.dylib "$prefix/lib/frame-libmpv.tmp"
mv -f "$prefix/lib/frame-libmpv.tmp" "$prefix/lib/libmpv.2.dylib"

cmake -S "$repo" -B frame-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_PREFIX_PATH="$prefix"
cmake --build frame-build --target frame test_releasechecker test_updatehandoff test_singleinstance --parallel "$jobs"
ctest --test-dir frame-build --output-on-failure -R '^test_(releasechecker|updatehandoff|singleinstance)$'
mkdir stage
app="$work/stage/Frame.app"
ditto frame-build/Frame.app "$app"
macdeployqt6 "$app" -qmldir="$repo/qml" -libpath="$prefix/lib" -no-codesign -no-strip
# QML Image loads SVGs at runtime, so macdeployqt can miss this plugin.
cp "$prefix/lib/qt6/plugins/imageformats/libqsvg.dylib" "$app/Contents/PlugIns/imageformats/"
python3 "$support/finish-bundle.py" "$app" "$prefix"
mkdir -p "$app/Contents/Helpers"
xcrun swiftc -O "$repo/installer/macos/frame-defaults.swift" -o "$app/Contents/Helpers/frame-defaults"
codesign --force --deep --sign - "$app"
codesign --verify --strict --deep "$app"

plist="$app/Contents/Info.plist"
version=$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$plist")
icon=$(/usr/libexec/PlistBuddy -c 'Print CFBundleIconFile' "$plist")
[[ "$icon" == Frame.icns ]]
iconutil -c iconset "$app/Contents/Resources/$icon" -o verified.iconset
for size in 16 32 128 256 512; do
    for scale in 1 2; do
        suffix=""
        if [[ $scale == 2 ]]; then suffix="@2x"; fi
        file="verified.iconset/icon_${size}x${size}${suffix}.png"
        sips -g pixelWidth -g pixelHeight "$file" | awk -v n="$((size * scale))" \
            '/pixelWidth:|pixelHeight:/ { if ($2 == n) count++ } END { exit count != 2 }'
    done
done

pkg="Frame-$version-macOS-arm64.pkg"
pkgbuild --analyze --root stage component.plist
/usr/libexec/PlistBuddy -c 'Set :0:BundleIsRelocatable false' component.plist
pkgbuild --root stage --install-location /Applications --component-plist component.plist \
    --ownership recommended --identifier com.vahamcookey.frame.pkg --version "$version" Frame-app.pkg
build_choice_package() {
    local name="$1" identifier="$2" command="$3"
    mkdir "$name-scripts"
    sed "s|@COMMAND@|$command|" "$repo/installer/macos/postinstall.in" > "$name-scripts/postinstall"
    chmod 755 "$name-scripts/postinstall"
    pkgbuild --nopayload --scripts "$name-scripts" --identifier "com.vahamcookey.frame.$identifier" \
        --version "$version" "Frame-$name.pkg"
}
for group in video audio; do
    build_choice_package "$group" "defaults.$group" "Helpers/frame-defaults $group"
done
for mode in automatic notify offline; do
    build_choice_package "updates-$mode" "updates.$mode" "MacOS/Frame --installer-updates $mode keep"
done
for frequency in daily weekly monthly; do
    build_choice_package "updates-$frequency" "updates.$frequency" "MacOS/Frame --installer-updates keep $frequency"
done
productbuild --distribution "$repo/installer/macos/Distribution.xml" --package-path . "$pkg"
pkgutil --expand-full "$pkg" expanded
[[ $(xmllint --xpath 'string(/pkg-info/@install-location)' expanded/Frame-app.pkg/PackageInfo) == /Applications ]]
payload="$work/expanded/Frame-app.pkg/Payload/Frame.app"
codesign --verify --deep --strict "$payload"
cmp "$payload/Contents/Resources/$icon" "$app/Contents/Resources/$icon"

# Exercise the actual package payload with no toolchain on the search path.
PATH=/usr/bin:/bin:/usr/sbin:/sbin DYLD_PRINT_LIBRARIES=1 \
    "$payload/Contents/MacOS/Frame" --selftest "$repo/assets/test/sample.mkv" 2>playback.log || {
        status=$?
        # Qt sends the self-test result to Frame's file logger in test mode.
        find "$HOME/.qttest" -type f -name frame.log -exec tail -n 120 {} \; >&2
        grep -v '^dyld\[' playback.log | tail -50 >&2 || true
        exit "$status"
    }
if ! grep -F "$payload/Contents/PlugIns/imageformats/libqsvg.dylib" playback.log >/dev/null; then
    echo "Playback did not load the bundled SVG image decoder" >&2
    exit 1
fi
if grep -F "$prefix/" playback.log; then
    echo "Playback loaded a dependency outside Frame.app" >&2
    exit 1
fi
mkdir -p "$repo/dist"
mv "$pkg" "$repo/dist/$pkg"
echo "Verified installer: $repo/dist/$pkg"
cd "$repo"
rm -rf "$work"
