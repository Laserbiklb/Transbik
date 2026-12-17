import QtQuick
import Transbik

// Переключатель 36 × 22: включён — синий, ползунок справа; выключен — серый, ползунок слева (макет Controls).
Rectangle {
    id: root
    property bool checked: false
    signal toggled(bool on)
    width: 36; height: 22; radius: 11
    color: checked ? Theme.btn : Theme.raised
    Behavior on color { ColorAnimation { duration: Theme.motion } }
    Rectangle {
        x: root.checked ? root.width - width - 3 : 3; y: 3
        width: 16; height: 16; radius: 8
        color: root.checked ? "#ffffff" : Theme.dim
        Behavior on x { NumberAnimation { duration: Theme.motion } }
    }
    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.toggled(!root.checked) }
}
