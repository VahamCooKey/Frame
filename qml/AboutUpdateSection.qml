import QtQuick

// The update part of the About panel (main.qml aboutBox), reached from
// right-click → Check for updates. A manual check must lead somewhere: the
// result is scrolled into view, and an available update gets the same
// progressive download/install action as Settings → Updates (UpdateAction).
// Kept in its own file so tests load exactly what the panel shows.
Column {
    id: root
    objectName: "aboutUpdateSection"
    // Player.offline in the app; passed in so tests need no player.
    property bool offline: false
    // The panel scrolls; it reveals what this section asks for.
    signal revealRequested(Item item)
    spacing: 7

    // Scrolls the outcome of a check (the action, else the status) into view.
    function revealUpdate() {
        if (!visible) return
        root.revealRequested(actionRow.visible ? actionRow : status.visible ? status : checkRow)
    }
    // Reveal on each new outcome, not on every download-progress tick.
    readonly property string phase: updateAction.relevant ? updateAction.action : ReleaseChecker.status
    onPhaseChanged: if (visible && phase !== "") Qt.callLater(root.revealUpdate)

    Row {
        id: checkRow
        width: parent.width; height: 34; spacing: 8
        FlatButton {
            objectName: "aboutUpdateButton"
            enabled: !root.offline && !ReleaseChecker.checking && !ReleaseChecker.downloading && !ReleaseChecker.installing
            width: Math.max(implicitWidth, (parent.width - 8) / 2)
            label: ReleaseChecker.checking ? "Checking…" : "Check for updates"
            // One primary per panel: the update action takes it once there
            // is something to download or install.
            primary: !updateAction.relevant
            onActiveFocusChanged: if (activeFocus) root.revealRequested(this)
            onActivated: ReleaseChecker.check()
        }
        FlatButton {
            objectName: "aboutReleasesButton"
            enabled: !root.offline
            width: (parent.width - 8) / 2
            label: "Open releases"
            // The way forward when the release has no package this
            // installation can open; the action row stays hidden then.
            primary: updateAction.action === "releases"
            onActiveFocusChanged: if (activeFocus) root.revealRequested(this)
            onActivated: ReleaseChecker.openReleases()
        }
    }
    Text {
        id: status
        objectName: "aboutUpdateStatus"
        width: parent.width
        visible: ReleaseChecker.status !== ""
        text: ReleaseChecker.status
        wrapMode: Text.WordWrap
        color: ReleaseChecker.updateAvailable || ReleaseChecker.packageUnavailable ? "#BFE4CD" : "#A5A5A5"
        font.family: Fonts.ui; font.pixelSize: 12
    }
    Item {
        id: actionRow
        objectName: "aboutUpdateActionRow"
        // "Open releases" above already does what "Open download page"
        // would; never show two buttons for one action.
        visible: updateAction.relevant && updateAction.action !== "releases"
        width: parent.width
        // Narrow panels (mini player) stack the text above a full-width button.
        readonly property bool stacked: width < 300
        height: stacked ? actionText.implicitHeight + 8 + updateAction.height : Math.max(updateAction.height, actionText.implicitHeight)
        Column {
            id: actionText
            x: 0
            y: actionRow.stacked ? 0 : (actionRow.height - implicitHeight) / 2
            width: actionRow.stacked ? actionRow.width : Math.max(0, actionRow.width - updateAction.width - 10)
            spacing: 2
            Text { objectName: "aboutUpdateHeading"; width: parent.width; text: updateAction.heading; elide: Text.ElideRight; color: "#EAEAEA"; font.family: Fonts.ui; font.pixelSize: 12; font.weight: Font.Medium }
            Text { objectName: "aboutUpdateDetail"; width: parent.width; text: updateAction.detail; elide: Text.ElideRight; color: "#A5A5A5"; font.family: Fonts.ui; font.pixelSize: 12 }
        }
        UpdateAction {
            id: updateAction
            objectName: "aboutUpdateActionButton"
            height: 34
            width: actionRow.stacked ? actionRow.width
                 : Math.min(actionRow.width, Math.max(implicitWidth, (actionRow.width - 8) / 2))
            x: actionRow.width - width
            y: actionRow.stacked ? actionText.implicitHeight + 8 : (actionRow.height - height) / 2
            primary: true
            onActiveFocusChanged: if (activeFocus) root.revealRequested(this)
        }
    }
}
