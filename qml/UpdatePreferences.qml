import QtQuick
import QtQuick.Window

SettingGroup {
    id: root
    title: "Updates"

    SettingRow {
        label: "Automatic updates"
        description: "Download new versions from GitHub in the background. Choose when to install."
        SettingToggle {
            objectName: "automaticUpdatesToggle"
            managed: true
            checked: ReleaseChecker.mode === "automatic"
            onToggled: on => ReleaseChecker.configure(on ? "automatic" : ReleaseChecker.lastOffMode, "keep")
        }
    }
    SettingRow {
        visible: ReleaseChecker.mode !== "automatic"
        label: "When automatic updates are off"
        description: ReleaseChecker.mode === "offline"
                     ? "Play files on this device. Network streams and online checks are disabled."
                     : "Check for new versions and ask before downloading."
        SettingChoice {
            objectName: "updateOffMode"
            value: ReleaseChecker.mode
            options: [{label: "Notify me", value: "notify"}, {label: "Fully offline", value: "offline"}]
            onActivated: mode => ReleaseChecker.configure(mode, "keep")
        }
    }
    SettingRow {
        label: "Check frequency"
        description: ReleaseChecker.mode === "offline" ? "Applies when you next enable update checks." : ""
        SettingChoice {
            objectName: "updateFrequency"
            value: ReleaseChecker.frequency
            options: [{label: "Daily", value: "daily"}, {label: "Weekly", value: "weekly"},
                      {label: "Monthly", value: "monthly"}]
            onActivated: frequency => ReleaseChecker.configure("keep", frequency)
        }
    }
    SettingRow {
        visible: ReleaseChecker.mode !== "offline"
        label: "Check for updates"
        description: ReleaseChecker.status
        FlatButton {
            label: ReleaseChecker.checking ? "Checking…" : "Check now"
            enabled: !ReleaseChecker.checking && !ReleaseChecker.downloading && !ReleaseChecker.installing
            onActivated: ReleaseChecker.check()
        }
    }
    SettingRow {
        visible: updateAction.relevant
        label: updateAction.heading
        description: updateAction.detail
        UpdateAction { id: updateAction }
    }
}
