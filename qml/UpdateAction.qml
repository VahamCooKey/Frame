import QtQuick
import QtQuick.Window

// The one update action shared by Settings → Updates and the About panel
// (right-click → Check for updates), so the two can never diverge:
// "Download now" → "Cancel download" (with progress) → "Install now" →
// "Preparing…". A newer release without a verified package for this
// installation, or a package the system installer would not open, offers its
// download page instead. Nothing here consults the pre-playback reminder: a
// manual action is never held by its snooze.
FlatButton {
    id: root
    objectName: "updateActionButton"
    readonly property bool relevant: ReleaseChecker.mode !== "offline"
        && (ReleaseChecker.downloading || ReleaseChecker.readyToInstall || ReleaseChecker.updateAvailable
            || ReleaseChecker.packageUnavailable)
    // What a press does now: "", "preparing", "cancel", "waiting", "install",
    // "download" or "releases".
    readonly property string action: !relevant ? ""
        : ReleaseChecker.installing ? "preparing"
        : ReleaseChecker.downloading ? "cancel"
        : ReleaseChecker.downloadQueued ? "waiting"
        : ReleaseChecker.readyToInstall ? (ReleaseChecker.installLaunchFailed ? "releases" : "install")
        : ReleaseChecker.updateAvailable ? "download"
        : "releases"
    readonly property string heading: ReleaseChecker.readyToInstall ? "Ready to install"
        : ReleaseChecker.packageUnavailable && !ReleaseChecker.updateAvailable ? "Update available"
        : "Update download"
    readonly property string detail: ReleaseChecker.downloading && ReleaseChecker.downloadProgress >= 0
        ? Math.floor(ReleaseChecker.downloadProgress * 100) + "% downloaded"
        : "Frame " + ReleaseChecker.latestVersion
    visible: relevant
    enabled: relevant && action !== "preparing" && action !== "waiting"
    label: action === "preparing" ? "Preparing…"
         : action === "cancel" ? "Cancel download"
         : action === "waiting" ? "Waiting…"
         : action === "install" ? "Install now"
         : action === "download" ? "Download now"
         : "Open download page"
    onActivated: {
        if (action === "cancel") {
            ReleaseChecker.cancelDownload()
        } else if (action === "install") {
            // Through the window's UpdateHandoff path, exactly as the offer
            // does: it applies the other-window and offline guards, reports
            // any refusal in the update status, and reopens the current video
            // afterwards. The package shown is the package installed.
            const window = root.Window.window
            if (window && typeof window.installFrameUpdate === "function")
                window.installFrameUpdate([], ReleaseChecker.packageKey)
        } else if (action === "download") {
            ReleaseChecker.downloadNow(ReleaseChecker.packageKey)
        } else if (action === "releases") {
            ReleaseChecker.openReleases()
        }
    }
}
