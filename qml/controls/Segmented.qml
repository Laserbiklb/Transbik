import QtQuick
import Transbik

// Переключатель из нескольких вариантов в одной плашке.
Rectangle {
    id: root
    property var items: []       // [{ text, value }]
    property var value
    signal picked(var value)
    implicitHeight: 32
    implicitWidth: row.implicitWidth + 4
    radius: 8
    color: Theme.deep
    Row {
        id: row
        x: 2; y: 2
        spacing: 2
        Repeater {
            model: root.items
            Rectangle {
                id: seg
                required property var modelData
                readonly property bool on: modelData.value === root.value
                height: 28
                width: label.implicitWidth + 20
                radius: 6
                color: on ? Theme.raised : (area.containsMouse ? "#262626" : "transparent")
                Behavior on color { ColorAnimation { duration: Theme.motion } }
                activeFocusOnTab: true
                Keys.onReturnPressed: root.picked(modelData.value)
                Keys.onSpacePressed: root.picked(modelData.value)
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData.text
                Accessible.checked: on
                Rectangle { anchors.fill: parent; anchors.margins: -2; radius: 8; color: "transparent"; border.width: 2; border.color: Theme.acc; visible: seg.activeFocus }
                TText { id: label; anchors.centerIn: parent; text: seg.modelData.text; size: 12; w: seg.on ? 600 : 500; color: seg.on ? Theme.text : Theme.dim }
                MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: root.picked(seg.modelData.value) }
            }
        }
    }
}
