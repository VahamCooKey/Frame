import QtQuick

FocusScope {
    id: picker
    required property string purpose
    property string startDirectory: ""
    signal picked(var paths)
    signal dismissed()
    property string directory: ""
    property string parentDirectory: ""
    property string message: ""
    property var selection: []
    property bool busy: false
    readonly property bool foldersOnly: purpose === "folder"
    readonly property bool multi: purpose === "media"
    readonly property string heading: foldersOnly ? "Choose a local folder" : purpose === "shader"
                                      ? "Open a local shader" : purpose === "subtitle"
                                      ? "Open local subtitles" : "Open local media"
    function browse(path) {
        busy = true
        message = ""
        selection = []
        LocalFiles.browse(path)
    }
    function select(entry, modifiers) {
        if (entry.folder) {
            browse(entry.path)
        } else if (multi && (modifiers & (Qt.ControlModifier | Qt.MetaModifier))) {
            const i = selection.indexOf(entry.path)
            selection = i < 0 ? selection.concat([entry.path]) : selection.filter(p => p !== entry.path)
        } else {
            selection = [entry.path]
        }
    }
    Component.onCompleted: {
        picker.forceActiveFocus()
        browse(startDirectory)
    }
    Component.onDestruction: LocalFiles.cancel()
    Keys.onEscapePressed: dismissed()
    Connections {
        target: LocalFiles
        function onResult(listing) {
            picker.busy = false
            if (listing.error) {
                picker.message = listing.error
            } else if (listing.file) {
                if (picker.foldersOnly) picker.message = "Choose a folder."
                else picker.picked([listing.file])
            } else {
                picker.directory = listing.directory
                picker.parentDirectory = listing.parent
                address.text = listing.directory
                files.model = listing.entries
                files.currentIndex = -1
                files.positionViewAtBeginning()
            }
        }
    }
    Accessible.role: Accessible.Dialog
    Accessible.name: heading
    Rectangle { anchors.fill: parent; color: Colors.scrim }
    MouseArea { anchors.fill: parent; onClicked: picker.dismissed() }
    Rectangle {
        anchors.centerIn: parent
        width: Math.min(560, parent.width - 24)
        height: Math.min(412, parent.height - 24)
        radius: 12; color: Colors.panel; border.color: Colors.border
        MouseArea { anchors.fill: parent }
        Text {
            x: 16; y: 14; text: picker.heading
            font.family: Fonts.ui; font.pixelSize: 16; font.weight: Font.DemiBold; color: Colors.text
        }
        Row {
            x: 16; y: 46; width: parent.width - 32; spacing: 6
            FlatButton {
                id: up
                label: "Up"; enabled: !picker.busy && picker.parentDirectory !== picker.directory
                onActivated: picker.browse(picker.parentDirectory)
            }
            Rectangle {
                width: parent.width - up.width - go.width - 12; height: 28
                color: Colors.field; radius: 5
                border.color: address.activeFocus ? Colors.accent : Colors.fieldBorder
                TextInput {
                    id: address
                    anchors.fill: parent; anchors.margins: 5; clip: true
                    font.family: Fonts.ui; font.pixelSize: 13; color: Colors.text
                    Accessible.name: "Local file or folder path"
                    selectByMouse: true; activeFocusOnTab: true
                    Keys.onReturnPressed: picker.browse(text)
                    Keys.onEnterPressed: picker.browse(text)
                }
            }
            FlatButton { id: go; label: "Go"; onActivated: picker.browse(address.text) }
        }
        ListView {
            id: files
            x: 16; y: 84; width: parent.width - 32; height: Math.max(0, parent.height - 163)
            clip: true; enabled: !picker.busy; activeFocusOnTab: true
            boundsBehavior: Flickable.StopAtBounds
            Keys.onReturnPressed: if (currentItem) {
                const entry = currentItem.modelData
                if (entry.folder) picker.browse(entry.path)
                else if (!picker.foldersOnly) picker.picked(picker.selection.length ? picker.selection : [entry.path])
            }
            delegate: Rectangle {
                id: entryRow
                required property var modelData
                required property int index
                width: files.width; height: 28; radius: 4
                enabled: modelData.folder || !picker.foldersOnly
                color: picker.selection.indexOf(modelData.path) >= 0 ? Colors.controlSelected
                       : hover.containsMouse || (files.activeFocus && ListView.isCurrentItem) ? Colors.field : "transparent"
                opacity: enabled ? 1 : 0.5
                Accessible.role: Accessible.ListItem
                Accessible.name: modelData.name
                Accessible.onPressAction: picker.select(modelData, Qt.NoModifier)
                Text {
                    anchors.fill: parent; anchors.leftMargin: 6; verticalAlignment: Text.AlignVCenter
                    text: entryRow.modelData.name + (entryRow.modelData.folder ? "/" : "")
                    textFormat: Text.PlainText; elide: Text.ElideMiddle
                    font.family: Fonts.ui; font.pixelSize: 13; color: Colors.text
                }
                MouseArea {
                    id: hover
                    anchors.fill: parent; hoverEnabled: true
                    onClicked: mouse => { files.currentIndex = entryRow.index; picker.select(entryRow.modelData, mouse.modifiers) }
                    onDoubleClicked: if (!entryRow.modelData.folder) picker.picked([entryRow.modelData.path])
                }
            }
        }
        Text {
            x: 16; y: parent.height - 71; width: parent.width - 32
            text: picker.message || (picker.busy ? "Reading folder…" : picker.foldersOnly ? picker.directory
                     : picker.selection.length ? picker.selection.length + " selected" : "Choose a file or enter its local path.")
            textFormat: Text.PlainText; elide: Text.ElideMiddle; color: Colors.textDim
            font.family: Fonts.ui; font.pixelSize: 12
        }
        Row {
            anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: 16; spacing: 8
            FlatButton { label: "Cancel"; onActivated: picker.dismissed() }
            FlatButton {
                label: picker.foldersOnly ? "Choose folder" : "Open"; primary: true
                enabled: !picker.busy && (picker.foldersOnly ? picker.directory !== "" : picker.selection.length > 0)
                onActivated: picker.picked(picker.foldersOnly ? [picker.directory] : picker.selection)
            }
        }
    }
}
