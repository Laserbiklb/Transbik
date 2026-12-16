pragma Singleton
import QtQuick

// Стиль «Графит» из макета: нейтральный серый, синий акцент; Inter; строка 32 px, текст 13 px;
// скругления 8–12 px; движение 120 мс. Светлой темы нет.
QtObject {
    readonly property color bg: "#1e1e1e"
    readonly property color panel: "#262626"
    readonly property color raised: "#2e2e2e"
    readonly property color hover: "#333333"
    readonly property color deep: "#151515"
    readonly property color line: "#333333"
    readonly property color text: "#ececec"
    readonly property color dim: "#a3a3a3"
    readonly property color faint: "#8a8a8a"
    readonly property color acc: "#4d94ff"
    readonly property color btn: "#2b6fe8"
    readonly property color warn: "#f0b429"
    readonly property color err: "#f2555a"
    readonly property color ok: "#3ecf8e"
    readonly property color danger: "#d9485b"
    readonly property color paper: "#ebe8e1"   // место под картинку страницы, пока она читается

    readonly property string font: "Inter"
    readonly property int motion: 120
    readonly property int radius: 8
    readonly property int radiusLg: 12
    readonly property int titleBar: 44
    readonly property int statusBar: 30

    // Наведение — светлее на ступень, нажатие — темнее.
    function lighter(c) { return Qt.lighter(c, 1.15) }
    function darker(c) { return Qt.darker(c, 1.15) }
}
