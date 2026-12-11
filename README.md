# Frame

**A modern video player for Windows, Linux, and Apple Silicon Macs. Every important feature is one key away.**

Frame opens your film and gets out of the way. The controls fade when you stop moving the mouse, and the keyboard reaches everything else: subtitles, chapters, speed, the playlist, screenshots. You never dig through a menu bar to find them.

![Frame playing a film, with the title bar and controls showing](docs/images/hero.jpg)

## Download

Windows and Ubuntu packages are available from **[Releases](../../releases/latest)**.

| Your computer | Download | How to install |
|---|---|---|
| Windows 10 or 11 (64-bit) | `Frame-Setup-0.8.1.exe` | Run it and follow the steps. |
| Windows, without installing | `Frame-0.8.1-win-x64.zip` | Unzip it anywhere and open `frame.exe`. |
| Ubuntu 26.04 (64-bit) | `frame_0.8.1_amd64.deb` | Open it in App Center, or run `sudo apt install ./frame_0.8.1_amd64.deb`. |

**Apple Silicon Mac (preview).** Open `Frame-0.8.1-macOS-arm64.pkg` and follow the installer to add Frame to Applications. On the Installation Type screen, video associations are selected by default. Select audio as well to use Frame for both, or clear both to keep your current players. This preview installer is unsigned. The [macOS pull request](https://github.com/VahamCooKey/Frame/pull/1) links to the build checks. Successful macOS jobs provide the installer in the `Frame-macOS-arm64` artifact.

Setup on Windows has one box to tick if you want Frame to open your video files. Music files are a separate choice. You can also right-click any video and pick **Open with → Frame**.

The 0.9.0 preview adds update settings to the installer. On Ubuntu, use the interactive terminal install to see both questions. Package frontends that run unattended use the defaults. You can change the choices later in Frame.

## One key for each thing

Frame binds every action to a key. Most take a single press:

| Key | What it does |
|---|---|
| Space or K | Play or pause |
| Left / Right | Back or forward 5 seconds |
| Shift + Left / Right | Back or forward 30 seconds |
| , / . | One frame back or forward |
| J / L | Slower or faster; Backspace resets the speed |
| Up / Down | Volume |
| M | Mute |
| F | Fullscreen |
| T | Theater layout |
| P | Playlist |
| PgUp / PgDn | Previous or next video |
| C / V | Next subtitle track, subtitles on or off |
| A | Next audio track |
| Z / X | Move subtitles earlier or later |
| B / Shift + B | Set the start and end of a loop |
| S | Save a screenshot; Ctrl + S copies the frame instead |
| O | Open a video |
| Ctrl + H | Chapters |
| Ctrl + I | What you're playing: codecs, size, frame rate |
| Ctrl + , | Settings |
| F1 | The shortcut guide |

You can change any of them in Settings, and put them all back with one button. Your media keys work too.

![The keyboard shortcuts guide](docs/images/shortcuts.jpg)

## A quick tour

### The picture comes first

Move the mouse and the controls come back. Leave it still and they fade, leaving only the film.

![The same film with every control hidden](docs/images/clean.jpg)

### Subtitles

Frame finds subtitles inside the video, or a subtitle file with the same name sitting next to it. Press **Alt + C** for the track list, which also lets you load another file. Pick a language once and Frame uses it for the next videos too.

![A caption shown over the film](docs/images/subtitles.jpg)

![The subtitle menu, with the English track selected](docs/images/subtitle-menu.jpg)

### Chapters

Chapters show as small marks on the progress bar. **Ctrl + H** lists them by name so you can jump to one.

![The chapter list](docs/images/chapters.jpg)

### Playlist with previews

Open one video and Frame queues up the rest of the folder. Press **P** to see what's next. Drag to reorder, search a long list, or drop more files on the window.

Opening a file from Explorer, Finder or your Linux file manager reuses an empty Frame window. If your player already has a video open, even paused, the next video opens in its own window. Selecting several files together opens one playlist. To send files to the current player, enable **Open videos in this window** in **Settings → General**. Open and drag-and-drop inside a player use that window.

![The playlist showing the queued videos with previews](docs/images/playlist.jpg)

### Theater layout

**T** moves the playlist beside the picture.

![Theater layout with the playlist down the right side](docs/images/theater.jpg)

### Quick settings

**Alt + O**, or the gear, gives you speed, picture shape, looping and always-on-top in one small panel.

![The quick settings menu](docs/images/quick-settings.jpg)

### Right-click

Right-click the picture for the full menu. **Recent Files** brings back what you watched last.

![The right-click menu](docs/images/context-menu.jpg)

### Settings

**Ctrl + ,** opens Settings. Changes save as you make them, and each setting has its own reset button. You can make subtitles bigger, recolor them, thicken the outline or move them up the screen.

![Settings](docs/images/settings.jpg)

![Subtitle settings](docs/images/settings-subtitles.jpg)

The Shortcuts page lists every action, and you can rebind any of them there.

![Shortcut settings](docs/images/settings-shortcuts.jpg)

### Know your file

**Ctrl + I** shows the video and audio format, picture size, frame rate, and whether your graphics card is decoding.

![Playback info for the film](docs/images/playback-info.jpg)

### Music

Frame plays music files too. You get the cover, title, artist and album over a waveform of the whole track.

![A music track with its cover and waveform](docs/images/audio.jpg)

### File icons on Windows

Files that open in Frame get their own icons. Videos are blue, teal or violet with a play button, and music is amber, coral or yellow with a waveform, so you can tell them apart at a glance. The format name sits on a dark strip at the bottom, readable even in the smallest list view.

![File icons for MP4, MKV, WebM, MPEG, video, MP3, FLAC, Opus and audio](docs/images/file-icons.png)

## Small things Frame handles for you

- Close a film halfway and it reopens at the same spot. Frame saves your place as you watch, so a crash won't lose it.
- When a video ends, the next one in the playlist starts.
- Open a video from Explorer, Finder or your Linux file manager while another video is playing or paused. It opens in a separate window. A selection of files opens together as one playlist. To reuse the current player, enable **Open videos in this window** in Settings.
- Your screen stays awake while a video plays.
- Paste a video's web address and Frame streams it.
- The window comes back at the size and position you left it.

## Updates

Choose an update mode and a check frequency during installation. A fresh install starts with **Automatic** and **Daily**. You can change either choice later under **Settings → General → Updates**. The Windows portable ZIP starts with the same defaults.

| Mode | What Frame does |
|---|---|
| **Automatic updates** (default) | Downloads a compatible installer in the background and verifies its SHA-256 digest. At the next startup, before you play a video, choose **Install now** or **Remind me later**. |
| **Notify me** | Checks for releases and asks before downloading. Choose **Download now**, **Remind me in 1 day**, or **Stay silent for this version**. If you leave the notice alone, your video starts and Frame waits at least a day before asking again. |
| **Fully offline** | Disables online checks, downloads, external links and streaming. You can still play files stored on your device. |

Daily, weekly and monthly checks use GitHub Releases. In either online mode, **Check now** in Settings runs a manual check. Frame keeps notices out of active playback, including when another player window is paused.

## Contact and help

Open an issue from the **Issues** tab. Include your Windows or Linux version, what you were doing, and any message you saw. Leave out copyrighted videos and private stream links. For licensing or anything else, email [ganeshdg6@proton.me](mailto:ganeshdg6@proton.me). The [user guide](docs/USER-GUIDE.md) covers every feature in more detail.

## License

Frame has two licenses.

**Free under the [GNU GPL v3](LICENSE).** Watch videos with it at home or at work, use it in personal, school and non-profit projects, and build it into free and open-source software that publishes its source under the GPL.

**Paid commercial license.** If you want to put Frame's code into a product you sell or ship without publishing your source, you need a commercial license. Email [ganeshdg6@proton.me](mailto:ganeshdg6@proton.me), or read [COMMERCIAL-LICENSE.md](COMMERCIAL-LICENSE.md) first.

Frame runs on [Qt](https://www.qt.io/) and [mpv](https://mpv.io/), which keep their own licenses. See [NOTICE](NOTICE) and [Licensing](docs/LICENSING.md).

## About the screenshots

The film, shown as *Earth from Orbit*, is *Earth in 4K: Space Station Expedition 67-68 Edition* by NASA Johnson Space Center, in the public domain. The chapter names and captions were added for these pictures. The other playlist clips, *Aerial view of Grignetta in Italy* and *Drone Footage of People Climbing Ice Formation*, come from Wikimedia Commons under CC0. The music track is a test recording made for Frame.

## Building from source

[Building Frame](docs/BUILDING.md) covers the build. Read [Contributing](CONTRIBUTING.md) before sending a change.

Copyright (C) 2026 VahamCooKey.
