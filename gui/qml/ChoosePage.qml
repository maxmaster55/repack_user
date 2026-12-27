import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Effects
import QtQuick.Layouts

Item {
    id: root
    property var scan
    property var game
    property string error
    property bool busy

    signal folderChosen(string folder)
    signal gameChosen(int appid)
    signal unpackRequested()

    readonly property var files: scan?.files ?? []
    readonly property real total: files.reduce((sum, file) => sum + (file.optional ? 0 : file.size), 0)
    // First reason the repack can't be unpacked, or "" when everything is ready.
    readonly property string blocker: {
        if (!scan) return ""
        if (!files.length) return qsTr("There are no repack files in this folder.")
        const broken = files.find(file => !file.size)
        if (broken) return qsTr("%1 can't be read: %2").arg(broken.name).arg(broken.kind)
        if (!game) return qsTr("Choose where to unpack this.")
        if (game.problem) return game.problem
        if (game.free < total * 2)      // same rule as repack_user.py
            return qsTr("Not enough disk space: about %1 needed while unpacking.").arg(Theme.size(total * 2))
        if (scan.missing.length)
            return qsTr("This repack uses compression that isn't supported: %1").arg(scan.missing.join(", "))
        return ""
    }

    FolderDialog {
        id: dialog
        title: qsTr("Choose the repack folder")
        onAccepted: root.folderChosen(Paths.fromUrl(selectedFolder))
    }

    DropArea {
        id: drop
        anchors.fill: parent
        onDropped: event => {
            if (event.hasUrls) root.folderChosen(Paths.fromUrl(event.urls[0]))
        }
    }

    // Before a folder is chosen
    Rectangle {
        anchors.fill: parent
        visible: !root.scan
        radius: 12
        color: drop.containsDrag ? Theme.hover : Theme.surface
        border.color: drop.containsDrag ? Theme.accent : Theme.line

        ColumnLayout {
            anchors.centerIn: parent
            width: parent.width - 80
            spacing: Theme.gap

            Txt {
                Layout.alignment: Qt.AlignHCenter
                text: root.busy ? qsTr("Reading files…") : qsTr("Drop a repack folder here")
                font.pixelSize: 22
                font.weight: Font.DemiBold
            }
            Txt {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: root.error || qsTr("Its files are detected automatically and never changed.")
                color: root.error ? Theme.bad : Theme.muted
            }
            Btn {
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: 8
                text: qsTr("Browse…")
                primary: true
                enabled: !root.busy
                onClicked: dialog.open()
            }
        }
    }

    // After
    ColumnLayout {
        anchors.fill: parent
        visible: !!root.scan
        spacing: 18

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 150
            radius: 12
            color: Theme.surface

            Image {
                id: hero
                anchors.fill: parent
                source: root.game?.hero ? Paths.toUrl(root.game.hero) : ""
                fillMode: Image.PreserveAspectCrop
                sourceSize.width: 1400
                asynchronous: true
                visible: false
            }
            Rectangle {
                id: mask
                anchors.fill: parent
                radius: 12
                layer.enabled: true
                visible: false
            }
            MultiEffect {
                anchors.fill: parent
                source: hero
                maskEnabled: true
                maskSource: mask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1
                visible: hero.status === Image.Ready
            }
            Rectangle {     // keeps the text readable on any artwork
                anchors.fill: parent
                radius: 12
                gradient: Gradient {
                    GradientStop { position: 0.2; color: "transparent" }
                    GradientStop { position: 1; color: "#d9101216" }
                }
            }
            RowLayout {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 16 }
                spacing: Theme.gap

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Txt {
                        Layout.fillWidth: true
                        text: root.game?.name ?? qsTr("Which game is this?")
                        font.pixelSize: 24
                        font.weight: Font.DemiBold
                        color: "#ffffff"
                    }
                    Txt {
                        visible: !!root.game
                        text: root.game?.appid ? qsTr("Goes into your Steam library") : qsTr("Goes into a plain folder, without Steam")
                        color: "#b9e4c3"
                    }
                }
                ComboBox {
                    id: picker
                    Layout.preferredWidth: 200
                    implicitHeight: 38
                    // The style draws the popup with these
                    palette.window: Theme.surface
                    palette.windowText: Theme.line
                    model: root.scan?.games ?? []
                    textRole: "name"
                    valueRole: "appid"
                    currentIndex: model.findIndex(g => g.appid === root.game?.appid)
                    displayText: root.game ? qsTr("Change game") : qsTr("Choose a game")
                    onActivated: root.gameChosen(currentValue)

                    contentItem: Txt {
                        leftPadding: 14
                        text: picker.displayText
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: Theme.radius
                        color: picker.hovered ? Theme.hover : Theme.surface
                        border.color: picker.visualFocus ? Theme.accent : Theme.line
                    }
                    delegate: ItemDelegate {
                        id: option
                        required property int index
                        required property var modelData
                        width: ListView.view.width
                        highlighted: picker.highlightedIndex === index
                        contentItem: Txt { text: option.modelData.appid ? option.modelData.name : qsTr("Plain folder") }
                        background: Rectangle {
                            color: option.highlighted ? Theme.hover : "transparent"
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.gap
            Txt {
                Layout.fillWidth: true
                text: root.scan?.folder ?? ""
                elide: Text.ElideMiddle
                color: Theme.muted
            }
            Btn {
                text: qsTr("Change folder")
                enabled: !root.busy
                onClicked: dialog.open()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: 12
            color: Theme.surface

            ListView {
                id: list
                anchors.fill: parent
                anchors.margins: 6
                clip: true
                model: root.files
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}

                header: RowLayout {
                    width: ListView.view.width
                    height: 34
                    spacing: Theme.gap
                    Txt { Layout.fillWidth: true; Layout.leftMargin: 12; text: qsTr("Detected files"); color: Theme.muted; font.pixelSize: 13 }
                    Txt { Layout.preferredWidth: 80; horizontalAlignment: Text.AlignRight; text: qsTr("Packed"); color: Theme.muted; font.pixelSize: 13 }
                    Txt { Layout.preferredWidth: 80; Layout.rightMargin: 12; horizontalAlignment: Text.AlignRight; text: qsTr("Unpacked"); color: Theme.muted; font.pixelSize: 13 }
                }
                delegate: RowLayout {
                    id: row
                    required property var modelData
                    width: ListView.view.width
                    height: 52
                    opacity: modelData.optional ? 0.6 : 1
                    spacing: Theme.gap

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        spacing: 2
                        Txt {
                            Layout.fillWidth: true
                            text: row.modelData.name
                            elide: Text.ElideMiddle
                        }
                        Txt {
                            Layout.fillWidth: true
                            text: row.modelData.optional ? qsTr("Optional extra, skipped")
                                : row.modelData.size ? row.modelData.decoders.join(", ") : row.modelData.kind
                            color: row.modelData.size ? Theme.muted : Theme.bad
                            font.pixelSize: 12
                        }
                    }
                    Txt { Layout.preferredWidth: 80; horizontalAlignment: Text.AlignRight; text: Theme.size(row.modelData.packed) }
                    Txt { Layout.preferredWidth: 80; Layout.rightMargin: 12; horizontalAlignment: Text.AlignRight; text: row.modelData.size ? Theme.size(row.modelData.size) : "–" }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 20

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                Txt {
                    Layout.fillWidth: true
                    visible: root.total > 0
                    text: qsTr("%1 unpacked, %2 free in %3").arg(Theme.size(root.total)).arg(Theme.size(root.game?.free ?? 0)).arg(root.game?.library ?? "")
                }
                Txt {
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: root.error || root.blocker
                    wrapMode: Text.Wrap
                    color: root.error ? Theme.bad : Theme.accent
                    font.pixelSize: 13
                }
            }
            Btn {
                text: qsTr("Unpack")
                primary: true
                enabled: !!root.scan && !root.busy && root.blocker === ""
                onClicked: root.unpackRequested()
            }
        }
    }
}
