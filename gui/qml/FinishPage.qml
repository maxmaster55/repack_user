import QtQuick
import QtQuick.Layouts

Item {
    id: root
    property var game
    property string folder

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width, 460)
        spacing: Theme.gap

        Txt {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("%1 is ready for Steam").arg(root.game?.name ?? "")
            wrapMode: Text.Wrap
            font.pixelSize: 24
            font.weight: Font.DemiBold
        }
        Txt {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("Click Install in Steam. It checks these files and downloads only what's missing or different.")
            wrapMode: Text.Wrap
            color: Theme.muted
            lineHeight: 1.3
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 12
            spacing: Theme.gap
            Btn {
                text: qsTr("Open in Steam")
                primary: true
                onClicked: Qt.openUrlExternally("steam://nav/games/details/" + root.game.appid)
            }
            Btn {
                text: qsTr("Show folder")
                onClicked: Qt.openUrlExternally(Paths.toUrl(root.folder))
            }
        }
    }
}
