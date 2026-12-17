import QtQuick
import Transbik

// Кнопка в плашке: текст 12, иконка слева. active — выбрана; on: false — недоступна.
Item {
    id: root
    property string text
    property string icon
    property real iconSize: 14
    property bool active: false
    property bool on: true
    property string tip
    signal clicked()
    implicitHeight: 28
    implicitWidth: row.implicitWidth + 20
    opacity: on ? 1 : 0.55
    Accessible.role: Accessible.Button
    Accessible.name: text
    Rectangle {
        anchors.fill: parent
        radius: 7
        color: root.active ? Theme.raised : (root.on && area.containsMouse ? Theme.raised : "transparent")
        Behavior on color { ColorAnimation { duration: Theme.motion } }
    }
    Row {
        id: row
        anchors.centerIn: parent
        spacing: 6
        Icon { visible: root.icon.length > 0; anchors.verticalCenter: parent.verticalCenter; path: root.icon; size: root.iconSize; color: !root.on ? Theme.faint : root.active ? Theme.text : Theme.dim }
        TText { anchors.verticalCenter: parent.verticalCenter; text: root.text; size: 12; w: root.active ? 600 : 500; color: !root.on ? Theme.faint : root.active ? Theme.text : Theme.dim }
    }
    MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: if (root.on) root.clicked() }
    TToolTip { visible: area.containsMouse && root.tip.length > 0; text: root.tip }
}
