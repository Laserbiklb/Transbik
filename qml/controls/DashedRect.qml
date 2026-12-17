import QtQuick
import QtQuick.Shapes
import Transbik

// Пунктирная рамка — место, куда перетаскивают папку (active — над ней держат папку); поле без перевода.
Item {
    id: root
    property real radius: Theme.radiusLg
    property real lineWidth: 1.5
    property bool active: false
    property var dash: [4, 3]          // штрих и промежуток в толщинах линии
    property color color: active ? Theme.acc : Theme.line
    Rectangle { anchors.fill: parent; radius: root.radius; color: root.active ? "#1f4d94ff" : "transparent" }
    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: root.color
            strokeWidth: root.lineWidth
            strokeStyle: ShapePath.DashLine
            dashPattern: root.dash
            fillColor: "transparent"
            PathRectangle {
                x: root.lineWidth / 2; y: root.lineWidth / 2
                width: root.width - root.lineWidth; height: root.height - root.lineWidth
                radius: root.radius
            }
        }
    }
}
