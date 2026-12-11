# Using Frame

## Open a video

Press **O**, choose a video, or drop a file on the player. When folder auto-enqueue is on in Settings, opening one file also queues video files next to it in natural filename order and starts the file you chose. Opening a stream URL has no folder queue.

Drag files onto the player to choose what happens. **Play now** queues just the files you dropped and starts the first. **Add to playlist** queues just those files and leaves playback where it is. Drops never scan the containing folder.

Opening a video from your file manager reuses an empty Frame window. If a video is playing or paused and all windows are occupied, Frame opens a new window. Select several files together to open them as one playlist. The **O** shortcut and drag-and-drop act on the player you’re using. To send external files to an occupied player, enable **Settings → General → Open videos in this window**.

## Playlist and viewing modes

Press **P** or select the playlist control. Cards show video previews when available. In theater mode, the playlist sits beside the video and scrolls vertically. Normal window mode and fullscreen use the horizontal shelf.

Double-click or press **F** to enter fullscreen. Press **Escape** to leave. Theater mode is available from the player controls.

## Subtitles, audio, and picture

Use the captions control to pick a subtitle track or load a subtitle file. The audio menu selects the sound track. Settings contains subtitle appearance and synchronization, sound controls, playback speed, and video adjustments. You can also change speed with `[` and `]`; press Backspace to return to normal speed.

## Continue watching

Frame remembers recent videos and playback position on this computer. Bookmarks and preferences are stored locally. Open Settings to manage appearance, playback, shortcuts, and saved history.

## Check for updates

The installer lets you set both the update mode and the check frequency. Fresh installations default to **Automatic** and **Daily**. Open **Settings → General → Updates** at any time to change either setting. The first-run screen shows the keyboard shortcuts.

- **Automatic** checks GitHub Releases and downloads the matching package in the background. After Frame verifies it, you’ll see **Install now** or **Remind me later** before your first video on a later startup. A check that finds an update during playback stays silent.
- **Notify me** checks GitHub and asks before downloading. Choose **Download now**, **Remind me in 1 day**, or **Stay silent for this version**. Leave the notice alone and playback starts after eight seconds. Frame waits at least a day before offering the update again.
- **Fully offline** plays media stored on your device. Frame disables network playback, update checks, downloads and external links. Your selected frequency takes effect when you switch back to an online mode.

Choose **Daily**, **Weekly** or **Monthly**. In either online mode, **Check now** runs a manual check from Settings or **About Frame** (F12).

Windows Setup presents both choices. On macOS, use the **Installation Type** screen. Leaving a group unchecked keeps its current setting. On Ubuntu, an interactive terminal install presents the choices. Unattended installs use the package defaults or the administrator’s preselected answers. Run `sudo dpkg-reconfigure frame` to change system defaults. Each Ubuntu user can override them in Settings. Windows portable ZIP users can use Settings after extracting the player.
