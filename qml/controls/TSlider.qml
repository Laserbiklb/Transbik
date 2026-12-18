import QtQuick
import Transbik

// Ползунок (макет ResultBrushes): дорожка 4, заполненная часть синяя, белый кружок 16 с тенью.
// position — 0…1; тянуть и щёлкать по дорожке; стрелки ← → — на 2%.
Item {
    id: root
    property real position: 0.5
    signal moved(real position)
    implicitHeight: 16
    implicitWidth: 100
    activeFocusOnTab: true
    Accessible.role: Accessible.Slider
    Keys.onLeftPressed: root.moved(Math.max(0, root.position - 0.02))
    Keys.onRightPressed: root.moved(Math.min(1, root.position + 0.02))

    Rectangle {
        id: track
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width; height: 4; radius: 2
        color: Theme.raised
        Rectangle { width: Math.max(0, Math.min(1, root.position)) * parent.width; height: 4; radius: 2; color: Theme.acc }
    }
    Rectangle {
        x: Math.max(0, Math.min(1, root.position)) * root.width - 8
        anchors.verticalCenter: parent.verticalCenter
        width: 16; height: 16; radius: 8
        color: "#ffffff"
        border.width: root.activeFocus ? 2 : 0
        border.color: Theme.acc
        Rectangle { z: -1; x: 0; y: 1; width: 16; height: 16; radius: 8; color: "#80000000" }
    }
    MouseArea {
        anchors.fill: parent
        anchors.margins: -6
        cursorShape: Qt.PointingHandCursor
        function at(mx) { return Math.max(0, Math.min(1, (mx - 6) / root.width)) }
        onPressed: (m) => root.moved(at(m.x))
        onPositionChanged: (m) => { if (pressed) root.moved(at(m.x)) }
    }
}
