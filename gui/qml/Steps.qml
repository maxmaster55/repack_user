import QtQuick
import QtQuick.Layouts

RowLayout {
    id: root
    property int current: 0
    property bool complete: false
    spacing: Theme.gap

    Repeater {
        model: [qsTr("Choose"), qsTr("Unpack"), qsTr("Finish in Steam")]

        RowLayout {
            id: step
            required property int index
            required property string modelData
            readonly property bool done: index < root.current || root.complete
            readonly property bool active: index === root.current
            spacing: 8
            Layout.fillWidth: index > 0

            Rectangle {
                visible: step.index > 0
                Layout.fillWidth: true
                Layout.rightMargin: 4
                implicitHeight: 1
                color: Theme.line
            }
            Rectangle {
                implicitWidth: 22
                implicitHeight: 22
                radius: 11
                color: step.active && !step.done ? Theme.accent : "transparent"
                border.color: step.done ? Theme.good : step.active ? Theme.accent : Theme.line
                Txt {
                    anchors.centerIn: parent
                    text: step.done ? "✓" : step.index + 1
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    color: step.done ? Theme.good : step.active ? Theme.onAccent : Theme.muted
                }
            }
            Txt {
                text: step.modelData
                color: step.active ? Theme.text : Theme.muted
                font.weight: step.active ? Font.DemiBold : Font.Normal
            }
        }
    }
}
