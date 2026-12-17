import QtQuick
import Transbik

// Строка настройки: подпись слева (96), справа — то, чем настройка меняется.
// Если справа не помещается, оно переходит на строку ниже подписи.
Item {
    id: root
    property string label
    default property alias content: row.data
    readonly property bool stacked: row.implicitWidth > width - 108
    width: parent ? parent.width : 0
    height: stacked ? 28 + row.height : Math.max(32, row.height, lbl.implicitHeight)
    // длинная подпись переносится на вторую строку (как в макете: «Часть для ChatGPT»)
    TText { id: lbl; width: root.stacked ? root.width : 96; height: root.stacked ? 24 : parent.height; verticalAlignment: Text.AlignVCenter; text: root.label; color: Theme.dim
        wrapMode: Text.WordWrap; lineHeight: 16; lineHeightMode: Text.FixedHeight }
    Row { id: row; x: root.stacked ? 0 : 108; y: root.stacked ? 28 : (root.height - height) / 2; spacing: 8 }
}
