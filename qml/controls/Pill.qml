import QtQuick
import QtQuick.Effects
import Transbik

// Плашка с кнопками поверх страницы («парит» над ней).
Rectangle {
    default property alias content: row.data
    height: 34
    width: row.implicitWidth + 6
    radius: 10
    color: Theme.panel
    RectangularShadow { anchors.fill: parent; z: -1; offset.y: 8; blur: 24; radius: parent.radius; color: "#59000000" }
    Row { id: row; x: 3; y: 3; spacing: 2 }
}
