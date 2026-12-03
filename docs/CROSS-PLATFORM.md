# Frame compatibility notes

## Build and test targets

| Target | Local entry point | Packaged runtime |
| --- | --- | --- |
| Windows x64 | `scripts/check.ps1` | Pinned Windows libmpv and Qt, portable ZIP and Inno Setup installer |
| Ubuntu 26.04 x86-64 | `scripts/check.sh` | Debian package with the Frame-specific PipeWire fix |
| macOS arm64 | `bash scripts/build-macos.sh` in a graphical session | Self-contained Frame.app in a product installer for /Applications |

The macOS build needs Apple’s command-line developer tools and network access for the pinned toolchain. The script creates a fresh build directory and writes `dist/Frame-<version>-macOS-arm64.pkg`. The app uses an ad-hoc signature and the package is unsigned. Intel macOS, universal binaries and native Metal rendering are outside the current build matrix. Check the executable’s deployment target with `vtool -show-build` before promising support for an older macOS version. [Build guide](BUILDING.md) · [CI workflow](../.github/workflows/ci.yml)

## Window and playback behavior

- macOS uses the titled Qt window backed by AppKit. The native frame supplies the rounded corners, title, traffic lights, and fullscreen presentation. The QML caption loader and top-edge hover strip stay inactive on macOS. Its zero caption height matters to theater layout and overlay placement. The bottom playback controls and playlist still use QML. Windows and Linux use the custom caption and their existing native window implementations. [Window layout](../qml/main.qml) · [Platform implementations](../src/platform)
- Frame uses libmpv’s OpenGL framebuffer integration. macOS requests an OpenGL 4.1 core profile. Automatic hardware decoding used VideoToolbox in copy mode on the Apple Silicon test Mac. Hardware support varies with codec and hardware. A Metal renderer or direct presentation of decoded frames would require a different rendering integration. Frame schedules video updates from mpv callbacks and defers thumbnail work when playback is busy. Measure sustained playback power and dropped frames before changing the defaults. [Video surface](../src/core/MpvRenderItem.cpp) · [Thumbnail scheduling](../src/core/ThumbnailGenerator.cpp)
- The macOS build compiles the pinned libmpv with the Core Foundation string helpers needed by its Core Audio backend. An earlier binary crashed during audio-device enumeration at startup. When updating mpv, check startup, audio enumeration, actual video presentation and clean exit. Keep the Windows libmpv pin and Ubuntu PipeWire workaround scoped to their own builds. [macOS build](../scripts/build-macos.sh) · [Core Audio patch](../scripts/macos/mpv-coreaudio.patch)
- Frame’s shared menus, shortcuts, queue, resume, subtitle and media-opening logic live above the platform layer. macOS currently lacks a Now Playing backend, playback sleep assertions and a system Reduce Motion implementation. The screenshot folder picker is a stub, and revealing a screenshot opens its folder. Media, shader and subtitle selection use the deferred Qt dialogs on macOS. [System media controls](../src/platform/SystemMediaControls.cpp) · [Mac window implementation](../src/platform/NativeWindowMac.mm)

## Opening files and choosing defaults

Finder sends file-open events on cold launch and to a running app. Buffer early selections, group files from a multi-selection, and open them through the shared external-file path once the render context exists. Opening early can produce audio-only playback. Preserve Windows/Linux command-line and single-instance handoff behavior. [Startup and handoff](../src/main.cpp) · [QML open logic](../qml/main.qml)

The macOS app advertises document types in its Info.plist. The installer offers independent video and audio choices, with video selected initially. Clearing a choice skips changes to that group. The selected helper runs as the console user and asks Launch Services to change the defaults. An OS confirmation can be required. When adding a format, check Frame’s supported-file lists, macOS document declarations and helper groups, Windows association tables, and Linux desktop MIME metadata together. [Mac document types](../installer/Info.plist.in) · [Installer choices](../installer/macos/Distribution.xml) · [Windows integration](WINDOWS-FILE-INTEGRATION.md)

## Regression checks

1. Run the platform build checks for shared QML, player and CMake changes. On macOS, test the extracted package and the installed app with `--selftest assets/test/sample.mkv`. A passing result requires video rendering and playback progression. A virtual CI runner and a physical Mac can report different hardware decoders.
2. Check the installed bundle with `codesign --verify --deep --strict /Applications/Frame.app`. It must carry its Qt/QML plugins, libmpv and transitive dylibs, the SVG image decoder, interface fonts, input configuration and ICNS artwork. A missing SVG decoder previously left clickable buttons blank while video still played. Check the caption on platforms that use it, playback controls, settings categories, menus and playlist artwork. The Finder icon is generated from the project SVG at standard and Retina sizes. [Bundle verification](../scripts/build-macos.sh)
3. Open and quit a video from Finder, reopen Frame with a different video, then open another file and a multi-selection while Frame is running. Check the file and first rendered frame in the log. Test the native green button, Frame’s fullscreen shortcut, top-edge hover, theater layout and the bottom playback bar. On Windows/Linux check the custom caption, dragging, resizing and fullscreen restore.
4. Inspect Installer’s Installation Type screen. The app is required and each file-association checkbox can be toggled independently. Use a disposable login when exercising default changes. For an unattended app-only install, supply `-applyChoiceChangesXML installer/macos/app-only.plist` to `installer`. Check Finder’s resulting handler as the logged-in user. The packaged video and audio choices should only affect their selected groups. [macOS CI](../.github/workflows/macos.yml)
