import QtQuick
import Transbik

// Строка настройки: подпись слева (96), справа — то, чем настройка меняется.
Item {
    property string label
    default property alias content: row.data
    width: parent ? parent.width : 0
    height: Math.max(32, row.height)
    TText { width: 96; height: parent.height; verticalAlignment: Text.AlignVCenter; text: parent.label; color: Theme.dim }
    Row { id: row; x: 108; anchors.verticalCenter: parent.verticalCenter; spacing: 8 }
}
