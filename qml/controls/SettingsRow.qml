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
    height: stacked ? 28 + row.height : Math.max(32, row.height)
    TText { width: root.stacked ? root.width : 96; height: root.stacked ? 24 : parent.height; verticalAlignment: Text.AlignVCenter; text: root.label; color: Theme.dim }
    Row { id: row; x: root.stacked ? 0 : 108; y: root.stacked ? 28 : (root.height - height) / 2; spacing: 8 }
}
