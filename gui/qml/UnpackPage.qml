import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Shows the backend's progress. Events:
//   {"event": "steps", "steps": [{"id", "title", "detail"}], "target": path}
//   {"event": "progress", "id", "value": 0..1, "total": 0..1}
Item {
    id: root
    property string gameName
    property string target
    property real total: 0
    property string error
    property var arguments: []
    property double startedAt: 0
    property int elapsed: 0

    signal done()
    signal back()

    function begin(args) {
        root.arguments = args
        steps.clear()
        logText.clear()
        total = 0
        error = ""
        startedAt = Date.now()
        elapsed = 0
        backend.start(args)
    }
    function clock(s) {
        const two = n => String(n).padStart(2, "0")
        return (s >= 3600 ? Math.floor(s / 3600) + ":" : "") + two(Math.floor(s / 60) % 60) + ":" + two(s % 60)
    }

    ListModel { id: steps }
    Timer {
        running: backend.running
        interval: 1000
        repeat: true
        onTriggered: root.elapsed = Math.round((Date.now() - root.startedAt) / 1000)
    }
    Backend {
        id: backend
        onEvent: data => {
            if (data.event === "steps") {
                root.target = data.target
                for (const s of data.steps)
                    steps.append({ stepId: s.id, title: s.title, detail: s.detail ?? "", value: -1 })
            } else if (data.event === "progress") {
                root.total = data.total
                for (let i = 0; i < steps.count; i++)
                    if (steps.get(i).stepId === data.id) steps.setProperty(i, "value", data.value)
            }
        }
        onLog: line => logText.append(line)
        onFinished: root.done()
        onFailed: message => root.error = message
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 16

        RowLayout {
            Layout.fillWidth: true
            Txt {
                Layout.fillWidth: true
                text: root.error ? qsTr("Unpacking stopped") : qsTr("Unpacking %1").arg(root.gameName)
                font.pixelSize: 22
                font.weight: Font.DemiBold
            }
            Txt {
                text: Math.round(root.total * 100) + "%"
                font.pixelSize: 22
                color: Theme.muted
            }
        }
        Bar {
            Layout.fillWidth: true
            implicitHeight: 8
            value: root.total
            fill: root.error ? Theme.bad : Theme.accent
        }
        Txt {
            Layout.fillWidth: true
            text: root.error || qsTr("Elapsed %1").arg(root.clock(root.elapsed))
            color: root.error ? Theme.bad : Theme.muted
            wrapMode: Text.Wrap
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: 12
            color: Theme.surface

            ListView {
                anchors.fill: parent
                anchors.margins: 8
                visible: !logToggle.checked
                clip: true
                model: steps
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}

                delegate: RowLayout {
                    id: row
                    required property string title
                    required property string detail
                    required property real value
                    readonly property bool active: value >= 0 && value < 1
                    readonly property bool stopped: active && root.error !== ""
                    width: ListView.view.width
                    height: 44
                    spacing: Theme.gap

                    Txt {
                        Layout.leftMargin: 10
                        Layout.preferredWidth: 16
                        horizontalAlignment: Text.AlignHCenter
                        text: row.stopped ? "✕" : row.value >= 1 ? "✓" : row.active ? "●" : "○"
                        color: row.stopped ? Theme.bad : row.value >= 1 ? Theme.good : row.active ? Theme.accent : Theme.muted
                    }
                    Txt {
                        text: row.title
                        color: row.value < 0 ? Theme.muted : Theme.text
                        font.weight: row.active ? Font.DemiBold : Font.Normal
                    }
                    Txt {
                        Layout.fillWidth: true
                        text: row.detail
                        color: Theme.muted
                        font.pixelSize: 12
                    }
                    Bar {
                        Layout.preferredWidth: 140
                        visible: row.active
                        value: row.value
                        fill: row.stopped ? Theme.bad : Theme.accent
                    }
                    Txt {
                        Layout.preferredWidth: 42
                        Layout.rightMargin: 10
                        horizontalAlignment: Text.AlignRight
                        text: row.active ? Math.round(row.value * 100) + "%" : ""
                        color: Theme.muted
                    }
                }
            }
            ScrollView {
                anchors.fill: parent
                anchors.margins: 8
                visible: logToggle.checked
                TextArea {
                    id: logText
                    readOnly: true
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    color: Theme.text
                    font.family: "monospace"
                    font.pixelSize: 12
                    background: null
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.gap
            Btn {
                id: logToggle
                checkable: true
                text: checked ? qsTr("Hide log") : qsTr("Show log")
            }
            Item { Layout.fillWidth: true }
            Btn {
                visible: backend.running
                text: qsTr("Cancel")
                onClicked: backend.cancel()
            }
            Btn {
                visible: !backend.running && root.error !== ""
                text: qsTr("Back")
                onClicked: root.back()
            }
            Btn {
                visible: !backend.running && root.error !== ""
                text: qsTr("Retry")
                primary: true
                onClicked: root.begin(root.arguments)
            }
        }
    }
}
