import QtQuick
import Transbik

// Строка состояния внизу окна: слева — последнее сообщение.
Rectangle {
    property string text
    property bool bright: false
    height: Theme.statusBar
    color: Theme.deep
    TText { x: 12; anchors.verticalCenter: parent.verticalCenter; text: parent.text; size: 12; color: parent.bright ? Theme.text : Theme.dim }
}
