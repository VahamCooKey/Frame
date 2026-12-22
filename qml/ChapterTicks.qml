import QtQuick

// Instantiated only for media that actually contains chapters. Keeping the
// Repeater out of the base OSD avoids loading QtQml.Models at app startup.
Item {
    Repeater {
        model: Player.chapterList

        delegate: Item {
            id: tick

            required property var modelData

            // mpv's chapter-list entries are {title, time}: position was
            // never a key, so the old binding produced NaN and no ticks.
            readonly property real time: modelData.time !== undefined ? modelData.time : 0
            readonly property real markX: Player.duration > 0 ? time / Player.duration * parent.width : 0

            // Centred on the chapter's time, like the playhead. The start of
            // the file needs no mark.
            x: markX - width / 2
            visible: time > 0.5
            width: 10                       // hit target; the visual is 2px
            height: parent.height

            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 2
                height: parent.height
                radius: 1
                // Dark on the played part, bright on the rest, so the marks
                // read as one series over any picture.
                color: tick.time <= Player.position ? "#707070" : "#F3F3F3"
            }

            MouseArea {
                id: tickArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: if (Player.duration > 0)
                               Player.seek(tick.modelData.time !== undefined ? tick.modelData.time : 0)
            }
        }
    }
}
