import QtQuick
import Transbik

// Кнопка-иконка; название — в подсказке при наведении.
Item {
    id: root
    property string icon
    property string tip
    property real size: 30
    property real iconSize: 16
    property real stroke: 1.6
    property color iconColor: Theme.dim
    signal clicked()
    implicitWidth: size
    implicitHeight: size
    activeFocusOnTab: true
    Keys.onReturnPressed: clicked()
    Keys.onSpacePressed: clicked()
    Accessible.role: Accessible.Button
    Accessible.name: tip

    Rectangle {
        anchors.fill: parent
        radius: 7
        color: area.pressed ? Theme.hover : area.containsMouse ? Theme.raised : "transparent"
        border.width: root.activeFocus ? 1.5 : 0
        border.color: Theme.acc
        Behavior on color { ColorAnimation { duration: Theme.motion } }
    }
    Icon { anchors.centerIn: parent; path: root.icon; size: root.iconSize; stroke: root.stroke; color: area.containsMouse ? Theme.text : root.iconColor }
    MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: root.clicked() }
    TToolTip { visible: area.containsMouse && root.tip.length > 0; text: root.tip }
}
