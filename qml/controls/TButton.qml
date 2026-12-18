import QtQuick
import QtQuick.Effects
import Transbik

// Кнопка: основная (синяя, 34), обычная (32), опасная (красная, 34). Фокус с клавиатуры — синее кольцо.
Item {
    id: root
    property string text
    property string icon
    property string kind: "normal"   // primary | normal | danger
    property bool on: true            // false — недоступна
    property color textColor: "transparent"   // свой цвет надписи обычной кнопки (красное «Удалить»)
    property real h: kind === "normal" ? 32 : 34
    property real iconSize: strong ? 16 : 14
    property real iconStroke: strong ? 1.8 : 1.6
    signal clicked()
    readonly property bool strong: kind !== "normal"
    readonly property color base: kind === "primary" ? Theme.btn : kind === "danger" ? Theme.danger : Theme.raised
    implicitHeight: h
    implicitWidth: row.implicitWidth + (strong ? (icon.length > 0 ? 28 : 32) : 24)
    opacity: on ? 1 : 0.6
    activeFocusOnTab: on
    Keys.onReturnPressed: if (on) clicked()
    Keys.onSpacePressed: if (on) clicked()
    Accessible.role: Accessible.Button
    Accessible.name: text

    // Основная кнопка «парит»: мягкая тень, как в макете
    RectangularShadow {
        visible: root.kind === "primary"
        anchors.fill: parent
        offset.y: 8
        blur: 24
        radius: Theme.radius
        color: "#59000000"
    }
    Rectangle {
        anchors.fill: parent
        radius: Theme.radius
        color: !root.on ? root.base : area.pressed ? Theme.darker(root.base) : area.containsMouse ? Theme.lighter(root.base) : root.base
        Behavior on color { ColorAnimation { duration: Theme.motion } }
    }
    Rectangle {
        anchors.fill: parent; anchors.margins: -3
        radius: Theme.radius + 3
        color: "transparent"
        border.width: 1.5; border.color: Theme.acc
        visible: root.activeFocus
    }
    Row {
        id: row
        x: root.strong ? (root.icon.length > 0 ? 12 : 16) : 12
        anchors.verticalCenter: parent.verticalCenter
        spacing: root.strong ? 8 : 6
        Icon {
            visible: root.icon.length > 0
            anchors.verticalCenter: parent.verticalCenter
            path: root.icon
            size: root.iconSize
            stroke: root.iconStroke
            color: root.strong ? "#ffffff" : Theme.dim
        }
        TText {
            anchors.verticalCenter: parent.verticalCenter
            text: root.text
            w: root.strong ? 700 : 600
            color: root.strong ? "#ffffff" : !root.on ? Theme.faint : root.textColor.a > 0 ? root.textColor : Theme.text
        }
    }
    MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: if (root.on) root.clicked() }
}
