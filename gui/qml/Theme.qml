pragma Singleton
import QtQuick

QtObject {
    readonly property bool dark: Application.styleHints.colorScheme !== Qt.Light

    readonly property color window: dark ? "#16181d" : "#f5f6f8"
    readonly property color surface: dark ? "#1f2228" : "#ffffff"
    readonly property color hover: dark ? "#292d35" : "#eceef2"
    readonly property color line: dark ? "#333842" : "#d9dce3"
    readonly property color text: dark ? "#eceef2" : "#1b1e24"
    readonly property color muted: dark ? "#9aa1ae" : "#5c6370"
    readonly property color accent: dark ? "#e8a15c" : "#a9571a"
    readonly property color onAccent: dark ? "#1d140b" : "#ffffff"
    readonly property color good: dark ? "#7cc58c" : "#2b7a3f"
    readonly property color bad: dark ? "#ef8078" : "#b3322a"

    readonly property int radius: 8
    readonly property int gap: 12
    readonly property int margin: 28

    function size(bytes) {
        if (bytes >= 1e9) return (bytes / 1e9).toFixed(1) + " GB"
        if (bytes >= 1e6) return Math.round(bytes / 1e6) + " MB"
        return Math.max(1, Math.round(bytes / 1e3)) + " KB"
    }
}
