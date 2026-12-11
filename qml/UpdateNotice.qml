import QtQuick

FocusScope {
    id: root
    objectName: "updateNotice"
    required property string kind
    required property string version
    required property bool notifyOnly
    signal chosen(string action)
    property bool finished: false
    readonly property bool preparing: kind === "preparing"
    onKindChanged: finished = false
    function choose(action) {
        if (finished) return
        finished = true
        timeout.stop()
        chosen(action)
    }
    Accessible.role: Accessible.Dialog
    Accessible.name: heading.text
    Keys.onEscapePressed: choose("later")
    Component.onCompleted: (preparing ? primaryAction : later).forceActiveFocus()
    Rectangle { anchors.fill: parent; color: Colors.scrim }
    MouseArea { anchors.fill: parent; onClicked: root.choose("later") }
    Rectangle {
        anchors.centerIn: parent
        width: Math.min(536, root.width - 32)
        height: content.implicitHeight + 40
        radius: 12
        color: Colors.panel
        border.color: Colors.border
        MouseArea { anchors.fill: parent }
        Column {
            id: content
            x: 20; y: 20; width: parent.width - 40; spacing: 12
            Text {
                id: heading
                text: root.preparing ? "Preparing the installer" :
                      "Frame " + root.version + (root.kind === "install" ? " is ready to install" : " is available")
                width: parent.width
                wrapMode: Text.WordWrap
                color: Colors.text
                font.family: Fonts.ui; font.pixelSize: 16; font.weight: Font.DemiBold
            }
            Text {
                width: parent.width; wrapMode: Text.WordWrap
                text: root.preparing ? ReleaseChecker.status : "Your video will start shortly."
                color: Colors.textDim
                font.family: Fonts.ui; font.pixelSize: 13
            }
            Flow {
                width: parent.width; spacing: 8
                FlatButton {
                    id: primaryAction
                    primary: true
                    label: root.preparing ? "Play video" : root.kind === "install" ? "Install now" : "Download now"
                    KeyNavigation.tab: root.preparing ? primaryAction : later
                    KeyNavigation.backtab: root.preparing ? primaryAction : silence.visible ? silence : later
                    onActivated: root.choose(root.kind)
                }
                FlatButton {
                    id: later
                    visible: !root.preparing
                    KeyNavigation.tab: silence.visible ? silence : primaryAction
                    KeyNavigation.backtab: primaryAction
                    label: root.notifyOnly ? "Remind me in 1 day" : "Remind me later"
                    onActivated: root.choose("later")
                }
                FlatButton {
                    id: silence
                    visible: root.notifyOnly && !root.preparing
                    KeyNavigation.tab: primaryAction
                    KeyNavigation.backtab: later
                    label: "Stay silent for this version"
                    onActivated: root.choose("silence")
                }
            }
        }
    }
    Timer { id: timeout; interval: 8000; running: !root.preparing; onTriggered: root.choose("dismiss") }
}
