import QtQuick
import QtQuick.Controls.Basic

Button {
    id: root
    property bool primary: false

    implicitHeight: 38
    leftPadding: 18
    rightPadding: 18
    font.pixelSize: 14
    font.weight: primary ? Font.DemiBold : Font.Normal
    opacity: enabled ? 1 : 0.45
    scale: down ? 0.98 : 1
    Behavior on scale { NumberAnimation { duration: 90; easing.type: Easing.OutCubic } }

    contentItem: Text {
        text: root.text
        font: root.font
        color: root.primary ? Theme.onAccent : Theme.text
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        radius: Theme.radius
        color: root.primary ? (root.hovered ? Qt.lighter(Theme.accent, 1.08) : Theme.accent)
                            : (root.hovered ? Theme.hover : Theme.surface)
        border.width: root.visualFocus ? 2 : (root.primary ? 0 : 1)
        border.color: root.visualFocus ? Theme.text : Theme.line
    }
}
