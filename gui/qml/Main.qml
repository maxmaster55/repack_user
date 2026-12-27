import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: window
    property string initialFolder

    property int step: 0
    property var scan: null          // last "scan" event from the backend
    property int appid: 0
    property string error
    readonly property var game: scan ? scan.games.find(g => g.appid === appid) ?? null : null

    function open(folder) {
        error = ""
        scanner.start([folder, "--detect", "--json"])
    }
    function unpack() {
        step = 1
        unpackPage.begin([scan.folder, "--json"].concat(appid ? ["--appid", String(appid)] : []))
    }

    width: 780
    height: 760
    minimumWidth: 600
    minimumHeight: 560
    visible: true
    title: "repack_user"
    color: Theme.window

    Component.onCompleted: if (initialFolder) open(initialFolder)

    Backend {
        id: scanner
        onEvent: data => {
            if (data.event !== "scan") return
            window.scan = data
            window.appid = data.suggested
        }
        onFailed: message => window.error = message
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.margin
        spacing: 24

        Steps {
            Layout.fillWidth: true
            current: window.step
            complete: window.step === 2
        }
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: window.step

            ChoosePage {
                scan: window.scan
                game: window.game
                error: window.error
                busy: scanner.running
                onFolderChosen: folder => window.open(folder)
                onGameChosen: appid => window.appid = appid
                onUnpackRequested: window.unpack()
            }
            UnpackPage {
                id: unpackPage
                gameName: window.game?.name ?? ""
                onDone: window.step = 2
                onBack: window.step = 0
            }
            FinishPage {
                game: window.game
                folder: unpackPage.target
            }
        }
    }
}
